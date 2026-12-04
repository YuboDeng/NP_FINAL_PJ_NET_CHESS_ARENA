#!/usr/bin/env python3
"""Compile and run isolated NetChess Matchmaking Manager tests (C++17)."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

CPP = r'''
#include "matchmaking.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string("line ") + std::to_string(__LINE__) + ": " + #expr); } while (false)

using MT = matchmaking_type;
using namespace std::chrono_literals;
using clock_type = std::chrono::steady_clock;

static void random_join(matchmaking_manager &m, playerid pid, int minutes = 5) {
    CHECK(m.join_queue(pid, MT::RANDOM, minutes));
}
static void rated_join(matchmaking_manager &m, playerid pid, int rating, int minutes = 5) {
    CHECK(m.join_queue(pid, MT::RATED, minutes, rating));
}
static void pair_is(const matchmaking_result &r, playerid a, playerid b,
                    int minutes, bool rated) {
    CHECK(a != b);
    CHECK((r.p1 == a && r.p2 == b) || (r.p1 == b && r.p2 == a));
    CHECK(r.settings.minutes == minutes);
    CHECK(r.settings.rated == rated);
}
static void gone(const matchmaking_manager &m, playerid pid) {
    CHECK(!m.get_request(pid));
}
static void later_than(const matchmaking_manager &m, playerid pid) {
    std::this_thread::sleep_until(m.get_request(pid)->queued_at + 2ms);
}

void lifecycle() {
    matchmaking_manager m;
    CHECK(m.match_players().empty());
    CHECK(!m.leave_queue(99));
    CHECK(!m.get_request(99));
    for (int t : {-1, 0, 2, 4, 15}) {
        CHECK(!m.join_queue(1, MT::RANDOM, t));
        CHECK(!m.join_queue(1, MT::RATED, t, 1500));
    }
    CHECK(!m.join_queue(1, static_cast<MT>(99), 5, 1500));
    CHECK(!m.join_queue(1, MT::RATED, 5));
    CHECK(!m.get_request(1));
    CHECK(m.join_queue(0, MT::RANDOM, 5, 1500)); // zero is a valid PID
    auto r = m.get_request(0).value();
    CHECK(r.pid == 0 && r.type == MT::RANDOM && r.minutes == 5);
    CHECK(!r.rating); // random requests discard rating
    CHECK(!m.join_queue(0, MT::RATED, 3, 1800));
    CHECK(m.get_request(0)->queued_at == r.queued_at);
    CHECK(m.get_request(0)->minutes == 5);
    CHECK(m.match_players().empty());
    CHECK(m.leave_queue(0));
    CHECK(!m.leave_queue(0));
    gone(m, 0);
    rated_join(m, 0, 1800, 3);
    CHECK(m.get_request(0)->rating == 1800);
    CHECK(m.get_request(0)->type == MT::RATED);
    CHECK(m.leave_queue(0));
    for (int t : {1, 3, 5, 10}) {
        random_join(m, 1, t);
        CHECK(m.leave_queue(1));
        rated_join(m, 1, 1500, t);
        CHECK(m.leave_queue(1));
    }
}

void random_filters() {
    matchmaking_manager m;
    random_join(m, 1, 5);
    random_join(m, 2, 3);
    rated_join(m, 3, 1500, 5);
    CHECK(m.match_players().empty());
    CHECK(m.get_request(1) && m.get_request(2) && m.get_request(3));
    random_join(m, 4, 5);
    auto matches = m.match_players();
    CHECK(matches.size() == 1);
    pair_is(matches[0], 1, 4, 5, false);
    gone(m, 1); gone(m, 4);
    CHECK(m.get_request(2) && m.get_request(3));
    CHECK(m.match_players().empty());
}

void random_selection() {
    // Repeated smoke test: not a formal statistical proof of uniformity.
    std::set<playerid> observed;
    matchmaking_manager m;
    for (int i = 0; i < 128; ++i) {
        random_join(m, 90);
        later_than(m, 90);
        for (playerid p : {1, 2, 3}) random_join(m, p);
        auto matches = m.match_players();
        CHECK(matches.size() == 2);
        CHECK(matches[0].p1 == 90);
        CHECK(matches[0].p2 >= 1 && matches[0].p2 <= 3);
        observed.insert(matches[0].p2);
        std::set<playerid> used;
        for (const auto &r : matches) {
            CHECK(used.insert(r.p1).second);
            CHECK(used.insert(r.p2).second);
            CHECK(r.settings.minutes == 5 && !r.settings.rated);
        }
        CHECK(used.size() == 4);
        for (playerid p : used) gone(m, p);
    }
    CHECK(observed.size() == 3); // catches a fixed first-fit implementation
}

void rated_filters() {
    matchmaking_manager m;
    rated_join(m, 1, 1500, 5);
    rated_join(m, 2, 1500, 3);
    random_join(m, 3, 5);
    rated_join(m, 4, 2001, 5);
    CHECK(m.match_players().empty());
    rated_join(m, 5, 1550, 5);
    auto matches = m.match_players();
    CHECK(matches.size() == 1);
    pair_is(matches[0], 1, 5, 5, true);
    gone(m, 1); gone(m, 5);
    CHECK(m.get_request(2) && m.get_request(3) && m.get_request(4));
}

void rating_boundaries() {
    for (int diff : {-101, -100, 0, 100, 101}) {
        matchmaking_manager m;
        rated_join(m, 1, 1500);
        rated_join(m, 2, 1500 + diff);
        auto matches = m.match_players();
        bool allowed = diff >= -100 && diff <= 100;
        CHECK(matches.size() == (allowed ? 1u : 0u));
        if (allowed) {
            pair_is(matches[0], 1, 2, 5, true);
            gone(m, 1); gone(m, 2);
        } else {
            CHECK(m.get_request(1) && m.get_request(2));
        }
    }
    // join_queue currently accepts any int; check subtraction does not overflow.
    matchmaking_manager m;
    rated_join(m, 1, std::numeric_limits<int>::min());
    rated_join(m, 2, std::numeric_limits<int>::max());
    CHECK(m.match_players().empty());
}

void rated_priority() {
    {
        matchmaking_manager m;
        rated_join(m, 90, 1500);
        later_than(m, 90);
        rated_join(m, 1, 1590);
        later_than(m, 1);
        rated_join(m, 2, 1450);
        later_than(m, 2);
        rated_join(m, 3, 1510);
        auto matches = m.match_players();
        CHECK(!matches.empty());
        CHECK(matches[0].p1 == 90 && matches[0].p2 == 3);
        pair_is(matches[0], 90, 3, 5, true);
    }
    {
        matchmaking_manager m;
        rated_join(m, 90, 1500);
        later_than(m, 90);
        rated_join(m, 80, 1450);
        later_than(m, 80);
        rated_join(m, 1, 1550);
        auto matches = m.match_players();
        CHECK(matches.size() == 1);
        CHECK(matches[0].p1 == 90 && matches[0].p2 == 80);
        CHECK(m.get_request(1)); // same difference, oldest candidate wins
    }
}

void oldest_first() {
    matchmaking_manager m;
    random_join(m, 99, 1); // oldest, but no compatible opponent
    later_than(m, 99);
    rated_join(m, 90, 1500, 3);
    later_than(m, 90);
    rated_join(m, 1, 1500, 3);
    later_than(m, 1);
    rated_join(m, 2, 1500, 3);
    auto matches = m.match_players();
    CHECK(matches.size() == 1);
    CHECK(matches[0].p1 == 90 && matches[0].p2 == 1);
    CHECK(m.get_request(99) && m.get_request(2));
    gone(m, 90); gone(m, 1);
    CHECK(m.match_players().empty());
}

void batch_matching() {
    matchmaking_manager m;
    random_join(m, 0, 1); random_join(m, 1, 1);
    random_join(m, 2, 3); random_join(m, 3, 3);
    rated_join(m, 4, 1200, 5); rated_join(m, 5, 1290, 5);
    rated_join(m, 6, 1800, 10); rated_join(m, 7, 1700, 10);
    random_join(m, 8, 10);
    rated_join(m, 9, 1500, 1);
    auto matches = m.match_players();
    CHECK(matches.size() == 4);
    std::set<playerid> used;
    for (const auto &r : matches) {
        CHECK(used.insert(r.p1).second);
        CHECK(used.insert(r.p2).second);
        auto low = std::min(r.p1, r.p2);
        switch (low) {
        case 0: pair_is(r, 0, 1, 1, false); break;
        case 2: pair_is(r, 2, 3, 3, false); break;
        case 4: pair_is(r, 4, 5, 5, true); break;
        case 6: pair_is(r, 6, 7, 10, true); break;
        default: CHECK(false);
        }
    }
    CHECK(used.size() == 8);
    for (playerid p = 0; p < 8; ++p) gone(m, p);
    CHECK(m.get_request(8) && m.get_request(9));
    CHECK(m.match_players().empty());
    random_join(m, 0, 10); // matched players can queue again
    matches = m.match_players();
    CHECK(matches.size() == 1);
    pair_is(matches[0], 8, 0, 10, false);
    gone(m, 8); gone(m, 0);
    CHECK(m.get_request(9));
}

void snapshots() {
    matchmaking_manager m;
    auto before = clock_type::now();
    rated_join(m, 1, 1550, 5);
    auto after = clock_type::now();
    auto s = m.get_request(1).value();
    CHECK(s.queued_at >= before && s.queued_at <= after);
    auto original = s.queued_at;
    s.pid = 99; s.minutes = 10; s.rating.reset();
    s.queued_at = timestamp{};
    auto actual = m.get_request(1).value();
    CHECK(actual.pid == 1 && actual.minutes == 5 && actual.rating == 1550);
    CHECK(actual.queued_at == original);
    CHECK(m.match_players().empty());
    CHECK(m.get_request(1)->queued_at == original);
    CHECK(m.leave_queue(1));
    gone(m, 1);
    CHECK(actual.rating == 1550); // returned copy remains usable
}

void dynamic_window() {
    matchmaking_manager m;
    rated_join(m, 1, 1500, 5);
    rated_join(m, 3, 1500, 3);
    rated_join(m, 4, 1650, 3);
    CHECK(m.match_players().empty()); // initial window +/-100
    std::this_thread::sleep_until(m.get_request(4)->queued_at + 10100ms);
    rated_join(m, 2, 1650, 5); // new player still has +/-100
    auto matches = m.match_players();
    CHECK(matches.size() == 1);
    pair_is(matches[0], 3, 4, 3, true); // both waited 10s: +/-150
    CHECK(m.get_request(1) && m.get_request(2));
    std::this_thread::sleep_until(m.get_request(2)->queued_at + 10100ms);
    matches = m.match_players();
    CHECK(matches.size() == 1);
    pair_is(matches[0], 1, 2, 5, true); // both now accept 150
    gone(m, 1); gone(m, 2);
}

void max_rating_range() {
    matchmaking_manager m;
    rated_join(m, 1, 1500, 5);
    rated_join(m, 2, 2000, 5);
    rated_join(m, 3, 1500, 10);
    rated_join(m, 4, 2001, 10);
    CHECK(m.match_players().empty());
    std::this_thread::sleep_until(m.get_request(4)->queued_at + 90100ms);
    auto matches = m.match_players();
    CHECK(matches.size() == 1);
    pair_is(matches[0], 1, 2, 5, true); // cap includes 500
    CHECK(m.get_request(3) && m.get_request(4)); // 501 must remain rejected
    CHECK(m.match_players().empty());
}

int main(int argc, char **argv) {
    const std::pair<const char *, void(*)()> tests[] = {
        {"lifecycle", lifecycle}, {"random_filters", random_filters},
        {"random_selection", random_selection}, {"rated_filters", rated_filters},
        {"rating_boundaries", rating_boundaries}, {"rated_priority", rated_priority},
        {"oldest_first", oldest_first}, {"batch_matching", batch_matching},
        {"snapshots", snapshots}, {"dynamic_window", dynamic_window},
        {"max_rating_range", max_rating_range}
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

CASES = ('lifecycle', 'random_filters', 'random_selection', 'rated_filters',
         'rating_boundaries', 'rated_priority', 'oldest_first', 'batch_matching',
         'snapshots', 'dynamic_window', 'max_rating_range')
SLOW = {'dynamic_window': (20, 40), 'max_rating_range': (90, 120)}


def find_server(explicit):
    here = Path(__file__).resolve().parent
    candidates = ([Path(explicit).resolve()] if explicit else
                  [Path.cwd(), Path.cwd() / 'server', here, here.parent, here / 'server'])
    for root in candidates:
        if all((root / p).is_file() for p in ('include/matchmaking.hpp', 'src/matchmaking.cpp')):
            return root
    raise SystemExit('Cannot find matchmaking.hpp and matchmaking.cpp. Use --server PATH.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--server', help='Path to server directory')
    parser.add_argument('--case', choices=CASES, help='Run only one test group')
    parser.add_argument('--slow', action='store_true', help='Include real-clock rating-window tests')
    parser.add_argument('--sanitize', action='store_true', help='Enable address/undefined behavior sanitizers')
    args = parser.parse_args()
    root = find_server(args.server)
    cases = (args.case,) if args.case else (CASES if args.slow else CASES[:-2])
    with tempfile.TemporaryDirectory(prefix='netchess-matchmaking-') as tmp:
        source = Path(tmp) / 'test_matchmaking.cpp'
        binary = Path(tmp) / 'test_matchmaking'
        source.write_text(CPP, encoding='utf-8')
        cmd = ['g++', '-std=c++17', '-Wall', '-Wextra', '-g', '-pthread',
               '-I', str(root / 'include'), str(source), str(root / 'src/matchmaking.cpp'),
               '-o', str(binary)]
        if args.sanitize:
            cmd[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        print(f'Building Matchmaking Manager tests: {root}', flush=True)
        try:
            subprocess.run(cmd, check=True, timeout=120)
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            print(f'[BUILD FAILED] {exc}', file=sys.stderr)
            return 1
        passed = 0
        for case in cases:
            if case in SLOW:
                print(f'[RUN] {case} (~{SLOW[case][0]}-second real-clock wait)', flush=True)
            try:
                result = subprocess.run([str(binary), case], capture_output=True, text=True,
                                        timeout=SLOW.get(case, (0, 20))[1])
                if result.returncode == 0:
                    print(f'[PASS] {case}', flush=True)
                    passed += 1
                else:
                    print(f'[FAIL] {case} (exit {result.returncode})', flush=True)
                    print((result.stderr or result.stdout).strip(), flush=True)
            except (OSError, subprocess.TimeoutExpired) as exc:
                print(f'[FAIL] {case}: {exc}', flush=True)
        if not args.case and not args.slow:
            print('[SKIP] dynamic_window, max_rating_range: use --slow or --case NAME')
        print(f'\nResult: {passed}/{len(cases)} test groups passed')
        return int(passed != len(cases))


if __name__ == '__main__':
    sys.exit(main())
