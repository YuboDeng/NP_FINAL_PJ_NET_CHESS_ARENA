#!/usr/bin/env python3
"""Black-box C++17 unit tests for NetChess Arena's Rating Manager."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

CPP = r'''
#include "rating.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#define CHECK(x) do { if (!(x)) throw std::runtime_error(\
    std::string("line ") + std::to_string(__LINE__) + ": " #x); } while (false)
using RC = rating_category;
using GO = game_outcome;

rating_profile profile(userid uid, int rating = 1200, uint64_t games = 0) {
    rating_profile p{uid};
    for (auto &r : p.records) r = {rating, games};
    return p;
}
rating_record record(const rating_manager &m, userid uid, RC c = RC::BLITZ) {
    auto r = m.get_rating(uid, c);
    CHECK(r.has_value());
    return *r;
}
void expect(const rating_manager &m, userid uid, RC c, int rating, uint64_t games) {
    auto r = record(m, uid, c);
    CHECK(r.rating == rating);
    CHECK(r.games_played == games);
}
rating_result settle(rating_manager &m, userid w, userid b, int minutes, GO outcome) {
    auto r = m.settle_rating(w, b, minutes, outcome);
    CHECK(r.has_value());
    CHECK(r->white.uid == w && r->black.uid == b);
    return *r;
}
void lifecycle() {
    rating_manager m;
    CHECK(!m.get_profile(1));
    CHECK(!m.get_rating(1, RC::BULLET));
    CHECK(!m.remove_profile(1));
    rating_profile p{1};
    CHECK(m.load_profile(p));
    for (auto c : {RC::BULLET, RC::BLITZ, RC::RAPID}) expect(m, 1, c, 1200, 0);
    CHECK(!m.load_profile(profile(1, 2000, 35)));
    expect(m, 1, RC::BLITZ, 1200, 0);
    for (std::size_t i = 0; i < 3; ++i) {
        auto bad = profile(2);
        bad.records[i].rating = 99;
        CHECK(!m.load_profile(bad));
        CHECK(!m.get_profile(2));
    }
    CHECK(m.load_profile(profile(2, 100)));
    CHECK(m.remove_profile(1));
    CHECK(!m.remove_profile(1));
    CHECK(!m.get_profile(1));
    CHECK(m.load_profile(profile(1, 1750, 42)));
    expect(m, 1, RC::RAPID, 1750, 42);
}
void categories() {
    const rating_manager m;
    CHECK(m.get_category(1) == RC::BULLET);
    CHECK(m.get_category(3) == RC::BLITZ);
    CHECK(m.get_category(5) == RC::BLITZ);
    CHECK(m.get_category(10) == RC::RAPID);
    for (int n : {-1, 0, 2, 4, 6, 9, 11, 60}) CHECK(!m.get_category(n));
    rating_manager n;
    CHECK(n.load_profile(profile(1)));
    CHECK(!n.get_rating(1, static_cast<RC>(99)));
    CHECK(!n.get_rating(1, static_cast<RC>(-1)));
}
void outcomes() {
    for (auto outcome : {GO::WHITE_WIN, GO::BLACK_WIN, GO::DRAW}) {
        rating_manager m;
        CHECK(m.load_profile(profile(1)) && m.load_profile(profile(2)));
        auto r = settle(m, 1, 2, 5, outcome);
        int d = outcome == GO::WHITE_WIN ? 20 : outcome == GO::BLACK_WIN ? -20 : 0;
        CHECK(r.category == RC::BLITZ);
        CHECK(r.white.old_rating == 1200 && r.white.new_rating == 1200 + d);
        CHECK(r.black.old_rating == 1200 && r.black.new_rating == 1200 - d);
        expect(m, 1, RC::BLITZ, 1200 + d, 1);
        expect(m, 2, RC::BLITZ, 1200 - d, 1);
    }
}
void expected_score() {
    // 200-point gap, K=32: weaker player's expectation is ~0.240253.
    for (auto outcome : {GO::WHITE_WIN, GO::BLACK_WIN, GO::DRAW}) {
        rating_manager m;
        CHECK(m.load_profile(profile(1, 1500, 35)));
        CHECK(m.load_profile(profile(2, 1700, 35)));
        auto r = settle(m, 1, 2, 5, outcome);
        int d = outcome == GO::WHITE_WIN ? 24 : outcome == GO::BLACK_WIN ? -8 : 8;
        CHECK(r.white.old_rating == 1500 && r.white.new_rating == 1500 + d);
        CHECK(r.black.old_rating == 1700 && r.black.new_rating == 1700 - d);
        expect(m, 1, RC::BLITZ, 1500 + d, 36);
        expect(m, 2, RC::BLITZ, 1700 - d, 36);
    }
    // A 400-point gap: expected score 1/11 for the weaker player.
    rating_manager m;
    CHECK(m.load_profile(profile(1, 1200, 30)));
    CHECK(m.load_profile(profile(2, 1600, 30)));
    auto r = settle(m, 1, 2, 1, GO::WHITE_WIN);
    CHECK(r.white.new_rating == 1229 && r.black.new_rating == 1571);
}
void k_factor() {
    auto run = [](int rating, uint64_t games, int delta) {
        rating_manager m;
        CHECK(m.load_profile(profile(1, rating, games)));
        CHECK(m.load_profile(profile(2, rating, games)));
        auto r = settle(m, 1, 2, 5, GO::WHITE_WIN);
        CHECK(r.white.new_rating == rating + delta);
        CHECK(r.black.new_rating == rating - delta);
        expect(m, 1, RC::BLITZ, rating + delta, games + 1);
    };
    run(1500, 29, 20);
    run(1500, 30, 16);
    run(2399, 30, 16);
    run(2400, 30, 8);
    run(2500, 29, 20); // provisional rule takes precedence
    rating_manager m;
    CHECK(m.load_profile(profile(1, 1500, 29)));
    CHECK(m.load_profile(profile(2, 1500, 30)));
    auto r = settle(m, 1, 2, 5, GO::WHITE_WIN);
    CHECK(r.white.new_rating == 1520 && r.black.new_rating == 1484);
    // First game uses pre-game count 29; second uses 30.
    rating_manager n;
    CHECK(n.load_profile(profile(1, 1500, 29)));
    CHECK(n.load_profile(profile(2, 1500, 29)));
    settle(n, 1, 2, 5, GO::DRAW);
    CHECK(settle(n, 1, 2, 5, GO::WHITE_WIN).white.new_rating == 1516);
}
void isolation() {
    rating_manager m;
    CHECK(m.load_profile(profile(1)) && m.load_profile(profile(2)));
    CHECK(settle(m, 1, 2, 1, GO::WHITE_WIN).category == RC::BULLET);
    expect(m, 1, RC::BULLET, 1220, 1);
    expect(m, 1, RC::BLITZ, 1200, 0);
    expect(m, 1, RC::RAPID, 1200, 0);
    CHECK(settle(m, 1, 2, 3, GO::WHITE_WIN).category == RC::BLITZ);
    CHECK(settle(m, 1, 2, 5, GO::BLACK_WIN).category == RC::BLITZ);
    expect(m, 1, RC::BLITZ, 1198, 2);
    expect(m, 2, RC::BLITZ, 1202, 2);
    CHECK(settle(m, 1, 2, 10, GO::DRAW).category == RC::RAPID);
    expect(m, 1, RC::RAPID, 1200, 1);
    expect(m, 2, RC::RAPID, 1200, 1);
    expect(m, 1, RC::BULLET, 1220, 1);
    expect(m, 2, RC::BULLET, 1180, 1);
}
void invalid_settlement() {
    rating_manager m;
    CHECK(m.load_profile(profile(1)) && m.load_profile(profile(2)));
    CHECK(!m.settle_rating(1, 1, 5, GO::WHITE_WIN));
    CHECK(!m.settle_rating(1, 99, 5, GO::WHITE_WIN));
    CHECK(!m.settle_rating(99, 2, 5, GO::WHITE_WIN));
    CHECK(!m.settle_rating(1, 2, 0, GO::WHITE_WIN));
    CHECK(!m.settle_rating(1, 2, 7, GO::WHITE_WIN));
    CHECK(!m.settle_rating(1, 2, 5, GO::ABORTED));
    CHECK(!m.settle_rating(1, 2, 5, static_cast<GO>(99)));
    for (auto uid : {1, 2}) for (auto c : {RC::BULLET, RC::BLITZ, RC::RAPID})
        expect(m, uid, c, 1200, 0);
}
void rating_limits() {
    rating_manager m;
    CHECK(m.load_profile(profile(1, 100)) && m.load_profile(profile(2, 100)));
    auto r = settle(m, 1, 2, 5, GO::BLACK_WIN);
    CHECK(r.white.new_rating == 100 && r.black.new_rating == 120);
    expect(m, 1, RC::BLITZ, 100, 1);
    rating_manager n;
    const int max = std::numeric_limits<int>::max();
    CHECK(n.load_profile(profile(1, max)) && n.load_profile(profile(2, max)));
    r = settle(n, 1, 2, 5, GO::WHITE_WIN);
    CHECK(r.white.new_rating == max && r.black.new_rating == max - 20);
    rating_manager extreme;
    CHECK(extreme.load_profile(profile(1, 100)));
    CHECK(extreme.load_profile(profile(2, max)));
    r = settle(extreme, 1, 2, 5, GO::WHITE_WIN);
    CHECK(r.white.new_rating == 140 && r.black.new_rating == max - 40);
}
void count_limits() {
    auto max = std::numeric_limits<uint64_t>::max();
    for (bool white_full : {false, true}) {
        rating_manager m;
        CHECK(m.load_profile(profile(1, 1200, white_full ? max : 0)));
        CHECK(m.load_profile(profile(2, 1200, white_full ? 0 : max)));
        CHECK(!m.settle_rating(1, 2, 5, GO::WHITE_WIN));
        expect(m, 1, RC::BLITZ, 1200, white_full ? max : 0);
        expect(m, 2, RC::BLITZ, 1200, white_full ? 0 : max);
    }
    rating_manager m;
    CHECK(m.load_profile(profile(1, 1200, max - 1)));
    CHECK(m.load_profile(profile(2, 1200, max - 1)));
    settle(m, 1, 2, 5, GO::DRAW);
    expect(m, 1, RC::BLITZ, 1200, max);
    CHECK(!m.settle_rating(1, 2, 5, GO::DRAW));
}
void snapshots() {
    rating_manager m;
    auto p = profile(1, 1500, 35);
    CHECK(m.load_profile(p));
    p.records[1].rating = 2000;
    auto copy = m.get_profile(1);
    CHECK(copy && copy->uid == 1);
    copy->records[1].rating = 2200;
    auto r = m.get_rating(1, RC::BLITZ);
    CHECK(r);
    r->rating = 2500;
    expect(m, 1, RC::BLITZ, 1500, 35);
    CHECK(m.load_profile(profile(2, 1500, 35)));
    CHECK(settle(m, 1, 2, 5, GO::WHITE_WIN).white.new_rating == 1516);
    CHECK(!m.load_profile(profile(1, 1500, 35)));
    expect(m, 1, RC::BLITZ, 1516, 36);
}
int main(int argc, char **argv) {
    const std::pair<const char *, void(*)()> tests[] = {
        {"lifecycle", lifecycle}, {"categories", categories}, {"outcomes", outcomes},
        {"expected_score", expected_score}, {"k_factor", k_factor}, {"isolation", isolation},
        {"invalid_settlement", invalid_settlement}, {"rating_limits", rating_limits},
        {"count_limits", count_limits}, {"snapshots", snapshots}
    };
    if (argc != 2) return 2;
    for (const auto &test : tests) {
        if (std::string(argv[1]) != test.first) continue;
        try { test.second(); return 0; }
        catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
    }
    return 2;
}
'''

CASES = ('lifecycle', 'categories', 'outcomes', 'expected_score', 'k_factor',
         'isolation', 'invalid_settlement', 'rating_limits', 'count_limits', 'snapshots')


def find_server(explicit):
    here = Path(__file__).resolve().parent
    candidates = [Path(explicit).resolve()] if explicit else [
        Path.cwd(), Path.cwd() / 'server', here, here.parent, here.parent / 'server']
    for root in candidates:
        if all((root / p).is_file() for p in ('include/rating.hpp', 'src/rating.cpp')):
            return root
    raise SystemExit('Cannot find include/rating.hpp and src/rating.cpp. Use --server PATH.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--server', help='Path to server directory')
    parser.add_argument('--case', choices=CASES, help='Run one test group')
    parser.add_argument('--sanitize', action='store_true', help='Enable address/undefined behavior sanitizers')
    args = parser.parse_args()
    root = find_server(args.server)
    cases = (args.case,) if args.case else CASES
    with tempfile.TemporaryDirectory(prefix='netchess-rating-') as tmp:
        source = Path(tmp) / 'test_rating.cpp'
        binary = Path(tmp) / 'test_rating'
        source.write_text(CPP, encoding='utf-8')
        cmd = ['g++', '-std=c++17', '-Wall', '-Wextra', '-g',
               '-I', str(root / 'include'), '-I', str(root / 'third_party/chess'),
               str(source), str(root / 'src/rating.cpp'), '-o', str(binary)]
        if args.sanitize:
            cmd[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        print(f'Building Rating Manager tests: {root}', flush=True)
        try:
            subprocess.run(cmd, check=True, timeout=180)
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            print(f'[BUILD FAILED] {exc}', file=sys.stderr)
            return 1
        passed = 0
        for case in cases:
            try:
                result = subprocess.run([str(binary), case], capture_output=True, text=True, timeout=20)
                if result.returncode == 0:
                    print(f'[PASS] {case}', flush=True)
                    passed += 1
                else:
                    print(f'[FAIL] {case} (exit {result.returncode})', flush=True)
                    print((result.stderr or result.stdout).strip(), flush=True)
            except (OSError, subprocess.TimeoutExpired) as exc:
                print(f'[FAIL] {case}: {exc}', flush=True)
        print(f'\nResult: {passed}/{len(cases)} test groups passed')
        return int(passed != len(cases))


if __name__ == '__main__':
    sys.exit(main())
