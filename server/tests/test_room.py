#!/usr/bin/env python3
"""Compile and run isolated Room Manager tests; no server or network required."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

CPP = r'''
#include "room.hpp"
#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string("line ") + std::to_string(__LINE__) + ": " + #expr); } while (false)

using mode = room_mode;

roomid create(room_manager &m, playerid owner, mode type, bool priv = false) {
    return m.create_room(owner, "Test room", priv, type).value();
}
room_snapshot state(room_manager &m, roomid rid) {
    return m.get_room_snapshot(rid).value();
}
void start(room_manager &m, roomid rid, playerid a, playerid b, gameid gid) {
    CHECK(m.set_ready(a, true));
    CHECK(m.set_ready(b, true));
    auto info = m.get_start_info(rid).value();
    CHECK(info.p1 != info.p2);
    CHECK((info.p1 == a || info.p1 == b));
    CHECK((info.p2 == a || info.p2 == b));
    CHECK(m.bind_game(rid, gid));
}
void all_unready(const room_snapshot &s) {
    for (const auto &p : s.players) CHECK(!p.second);
}
std::set<playerid> members(const room_snapshot &s) {
    return {s.members.begin(), s.members.end()};
}

void lifecycle() {
    room_manager m;
    CHECK(m.list_rooms().empty());
    CHECK(!m.create_room(1, "", false, mode::CASUAL));
    CHECK(!m.create_room(1, "bad", false, mode::CASUAL, {2, false}));
    auto r = create(m, 1, mode::CASUAL);
    CHECK(m.is_owner(1, r));
    CHECK(!m.is_owner(2, r));
    CHECK(!m.create_room(1, "duplicate", false, mode::MANUAL));
    auto other = create(m, 4, mode::MANUAL);
    CHECK(other != r);
    CHECK(!m.join_room(1, other));
    CHECK(!m.join_room(2, 99999));
    CHECK(m.join_room(2, r));
    CHECK(!m.join_room(2, r));
    CHECK(m.join_room(3, r));
    CHECK(m.find_room_by_pid(2)->rid == r);
    CHECK(!m.find_room_by_pid(99));
    CHECK(m.list_rooms().size() == 2);
    CHECK(!m.transfer_owner(r, 99));
    CHECK(!m.transfer_owner(r, 1));
    CHECK(m.transfer_owner(r, 2));
    CHECK(m.is_owner(2, r));
    CHECK(m.leave_room(2) == r);
    auto s = state(m, r);
    CHECK(s.info.owner == 1 || s.info.owner == 3);
    CHECK(s.info.member_count == 2);
    CHECK(m.leave_room(1) == r);
    CHECK(m.is_owner(3, r));
    CHECK(m.leave_room(3) == r);
    CHECK(!m.get_room_snapshot(r));
    CHECK(!m.leave_room(3));
    CHECK(m.list_rooms().size() == 1);
    CHECK(create(m, 3, mode::CASUAL) != r);
}
void private_rooms() {
    room_manager m;
    auto a = create(m, 1, mode::CASUAL, true);
    auto b = create(m, 2, mode::MANUAL, true);
    auto c = create(m, 3, mode::CASUAL);
    CHECK(m.list_rooms().size() == 3);
    CHECK(state(m, a).info.is_private);
    CHECK(!m.join_room(4, a));
    CHECK(!m.request_join_room(4, c));
    CHECK(!m.request_join_room(4, 99999));
    CHECK(!m.request_join_room(1, b));
    CHECK(!m.approve_join_request(a, 4));
    CHECK(m.request_join_room(4, a));
    CHECK(!m.request_join_room(4, a));
    CHECK(m.request_join_room(4, b));
    CHECK(m.get_pending_requests(a).value().size() == 1);
    CHECK(m.approve_join_request(a, 4));
    CHECK(m.get_pending_requests(a).value().empty());
    CHECK(m.get_pending_requests(b).value().empty());
    CHECK(!m.approve_join_request(b, 4));
    CHECK(state(m, a).info.member_count == 2);
    CHECK(!m.get_pending_requests(c));
    CHECK(!m.get_pending_requests(99999));
    CHECK(m.request_join_room(5, a));
    CHECK(m.remove_join_request(a, 5));
    CHECK(!m.remove_join_request(a, 5));
    CHECK(m.request_join_room(5, a));
    CHECK(m.request_join_room(5, b));
    m.clear_join_requests(5);
    CHECK(m.get_pending_requests(a).value().empty());
    CHECK(m.get_pending_requests(b).value().empty());
    CHECK(m.request_join_room(6, a));
    CHECK(m.join_room(6, c));
    CHECK(m.get_pending_requests(a).value().empty());
    CHECK(m.request_join_room(7, b));
    create(m, 7, mode::CASUAL);
    CHECK(m.get_pending_requests(b).value().empty());
}
void casual_seats() {
    room_manager m;
    auto r = create(m, 1, mode::CASUAL);
    CHECK(!m.take_seat(99));
    CHECK(!m.set_ready(99, true));
    CHECK(m.join_room(2, r));
    CHECK(m.join_room(3, r));
    CHECK(!m.set_ready(1, true));
    CHECK(m.take_seat(1));
    CHECK(!m.take_seat(1));
    CHECK(m.take_seat(2));
    CHECK(!m.take_seat(3));
    CHECK(!m.join_queue(3));
    CHECK(!m.assign_players(r, 1, 3));
    CHECK(!m.get_start_info(r));
    CHECK(m.set_ready(1, true));
    CHECK(!m.get_start_info(r));
    CHECK(m.set_ready(2, true));
    CHECK(m.get_start_info(r));
    CHECK(m.set_ready(2, false));
    CHECK(!m.get_start_info(r));
    CHECK(m.leave_seat(2));
    CHECK(!m.leave_seat(2));
    CHECK(m.take_seat(3));
    CHECK(state(m, r).players.at(3) == false);
    CHECK(m.leave_room(3) == r);
    CHECK(state(m, r).players.size() == 1);
}
void manual_seats() {
    room_manager m;
    auto r = create(m, 1, mode::MANUAL);
    CHECK(m.join_room(2, r));
    CHECK(m.join_room(3, r));
    CHECK(!m.take_seat(1));
    CHECK(!m.join_queue(2));
    CHECK(!m.assign_players(r, 2, 2));
    CHECK(!m.assign_players(r, 2, 99));
    CHECK(!m.assign_players(99999, 2, 3));
    CHECK(m.assign_players(r, 2, 3));
    CHECK(m.set_ready(2, true));
    CHECK(m.assign_players(r, 1, 2));
    auto s = state(m, r);
    CHECK(s.players.size() == 2 && s.players.count(1) && s.players.count(2));
    all_unready(s);
    start(m, r, 1, 2, 11);
    CHECK(!m.assign_players(r, 2, 3));
    CHECK(m.transfer_owner(r, 3));
    CHECK(m.finish_game(r, 11, 1));
    CHECK(state(m, r).players.size() == 2);
    all_unready(state(m, r));
}
void settings() {
    room_manager m;
    auto r = create(m, 1, mode::CASUAL);
    CHECK(state(m, r).settings.minutes == 10);
    CHECK(!state(m, r).settings.rated);
    CHECK(m.join_room(2, r));
    CHECK(m.take_seat(1));
    CHECK(m.take_seat(2));
    CHECK(m.set_ready(1, true));
    CHECK(m.set_ready(2, true));
    CHECK(!m.change_game_settings(r, {10, false}));
    CHECK(!m.change_game_settings(r, {0, true}));
    CHECK(m.get_start_info(r));
    CHECK(m.change_game_settings(r, {3, true}));
    all_unready(state(m, r));
    CHECK(!m.get_start_info(r));
    start(m, r, 1, 2, 12);
    CHECK(!m.change_game_settings(r, {5, false}));
    CHECK(m.finish_game(r, 12, std::nullopt));
    CHECK(m.change_game_settings(r, {1, false}));
    CHECK(m.change_game_settings(r, {5, true}));
    auto a = create(m, 3, mode::ARENA);
    CHECK(!m.change_game_settings(a, {5, true}));
    CHECK(!m.change_game_settings(99999, {5, true}));
}
void game_lifecycle() {
    room_manager m;
    auto r = create(m, 1, mode::CASUAL);
    CHECK(m.join_room(2, r));
    CHECK(m.take_seat(1));
    CHECK(m.take_seat(2));
    CHECK(!m.bind_game(r, 20));
    start(m, r, 1, 2, 20);
    CHECK(state(m, r).current_game == 20);
    CHECK(!m.get_start_info(r));
    CHECK(!m.bind_game(r, 21));
    CHECK(!m.leave_room(1));
    CHECK(!m.leave_seat(2));
    CHECK(!m.set_ready(1, false));
    CHECK(m.join_room(3, r));
    CHECK(!m.take_seat(3));
    CHECK(m.leave_room(3) == r);
    CHECK(!m.finish_game(r, 21, 1));
    CHECK(!m.finish_game(r, 20, 99));
    CHECK(!m.finish_game(r, 20, 1, true));
    CHECK(state(m, r).current_game == 20);
    CHECK(m.finish_game(r, 20, 1));
    CHECK(!state(m, r).current_game);
    CHECK(state(m, r).players.size() == 2);
    all_unready(state(m, r));
    CHECK(!m.finish_game(r, 20, 1));
    start(m, r, 1, 2, 21);
    CHECK(m.finish_game(r, 21, std::nullopt, true));
    CHECK(state(m, r).players.size() == 2);
    all_unready(state(m, r));
}
void queue_fifo() {
    room_manager m;
    auto r = create(m, 1, mode::ARENA);
    for (playerid p : {2, 3, 4, 5}) CHECK(m.join_room(p, r));
    CHECK(!m.take_seat(1));
    CHECK(!m.join_queue(99));
    for (playerid p : {3, 1, 4, 2}) CHECK(m.join_queue(p));
    CHECK(!m.join_queue(1));
    CHECK(state(m, r).players.empty());
    CHECK(m.leave_queue(4));
    CHECK(!m.leave_queue(4));
    CHECK(m.join_queue(4));
    CHECK((state(m, r).waiting_queue == std::vector<playerid>{3, 1, 2, 4}));
    m.fill_seats(r);
    auto s = state(m, r);
    CHECK(s.players.size() == 2 && s.players.count(3) && s.players.count(1));
    CHECK((s.waiting_queue == std::vector<playerid>{2, 4}));
    CHECK(!m.join_queue(1));
    CHECK(m.leave_room(2) == r);
    CHECK((state(m, r).waiting_queue == std::vector<playerid>{4}));
    CHECK(m.leave_seat(3));
    CHECK(state(m, r).players.size() == 1);
    m.fill_seats(r);
    CHECK(state(m, r).players.count(4));
    CHECK(state(m, r).waiting_queue.empty());
    m.fill_seats(99999);
}
void arena() {
    room_manager m;
    auto r = create(m, 1, mode::ARENA);
    for (playerid p : {2, 3, 4}) CHECK(m.join_room(p, r));
    for (playerid p : {1, 2, 3, 4}) CHECK(m.join_queue(p));
    m.fill_seats(r);
    start(m, r, 1, 2, 30);
    CHECK(m.finish_game(r, 30, 1));
    auto s = state(m, r);
    CHECK(s.players.size() == 1 && s.players.count(1));
    CHECK((s.waiting_queue == std::vector<playerid>{3, 4}));
    CHECK(members(s).count(2)); // loser stays as spectator, not auto-requeued
    CHECK(s.arena->champion == 1 && s.arena->win_streak == 1);
    CHECK(s.arena->total_defenses == 0);
    all_unready(s);
    CHECK(m.join_queue(2));
    m.fill_seats(r);
    start(m, r, 1, 3, 31);
    CHECK(m.finish_game(r, 31, std::nullopt));
    CHECK(state(m, r).players.size() == 2);
    CHECK(m.get_arena_stats(r)->win_streak == 1);
    start(m, r, 1, 3, 32);
    CHECK(m.finish_game(r, 32, std::nullopt, true));
    CHECK(state(m, r).players.size() == 2);
    CHECK(m.get_arena_stats(r)->win_streak == 1);
    start(m, r, 1, 3, 33);
    CHECK(m.finish_game(r, 33, 1));
    auto a = m.get_arena_stats(r).value();
    CHECK(a.win_streak == 2 && a.total_defenses == 1);
    CHECK(a.highest_win_streak == 2 && a.record_holder == 1);
    CHECK(a.daily_streak == 2 && a.daily_champion == 1);
    m.fill_seats(r);
    start(m, r, 1, 4, 34);
    CHECK(m.finish_game(r, 34, 4));
    a = m.get_arena_stats(r).value();
    CHECK(a.champion == 4 && a.win_streak == 1);
    CHECK(a.daily_champion == 1 && a.daily_highest_streak == 2);
    CHECK(m.leave_seat(4));
    a = m.get_arena_stats(r).value();
    CHECK(!a.champion && a.win_streak == 0 && a.daily_streak == 0);
    CHECK(a.record_holder == 1 && a.highest_win_streak == 2);
}
void daily() {
    room_manager m;
    auto r = create(m, 1, mode::ARENA);
    auto empty = create(m, 9, mode::ARENA);
    auto casual = create(m, 8, mode::CASUAL);
    CHECK(!m.get_arena_stats(casual));
    CHECK(m.daily_arena_settlement().empty());
    CHECK(m.join_room(2, r));
    CHECK(m.join_room(3, r));
    for (playerid p : {1, 2, 3}) CHECK(m.join_queue(p));
    m.fill_seats(r);
    start(m, r, 1, 2, 40);
    CHECK(m.finish_game(r, 40, 1));
    auto result = m.daily_arena_settlement();
    CHECK(result.size() == 1);
    CHECK(result[0].rid == r && result[0].champion == 1 && result[0].highest_streak == 1);
    auto a = m.get_arena_stats(r).value();
    CHECK(a.champion == 1 && a.win_streak == 1);
    CHECK(!a.daily_champion && a.daily_streak == 0 && a.daily_highest_streak == 0);
    CHECK(m.daily_arena_settlement().empty());
    m.fill_seats(r);
    start(m, r, 1, 3, 41);
    CHECK(m.finish_game(r, 41, 1));
    a = m.get_arena_stats(r).value();
    CHECK(a.win_streak == 2 && a.daily_streak == 1);
    CHECK(a.highest_win_streak == 2 && a.daily_highest_streak == 1);
    CHECK(m.join_queue(2));
    m.fill_seats(r);
    start(m, r, 1, 2, 42);
    CHECK(m.finish_game(r, 42, 2));
    a = m.get_arena_stats(r).value();
    CHECK(a.champion == 2 && a.daily_champion == 1); // tie: first holder stays
    CHECK(m.get_arena_stats(empty)->win_streak == 0);
}
void rotation() {
    room_manager m;
    auto r = create(m, 1, mode::ROTATION);
    for (playerid p : {2, 3, 4}) CHECK(m.join_room(p, r));
    for (playerid p : {1, 2, 3, 4}) CHECK(m.join_queue(p));
    m.fill_seats(r);
    start(m, r, 1, 2, 50);
    m.fill_seats(r);
    CHECK(m.finish_game(r, 50, std::nullopt, true));
    CHECK(state(m, r).players.size() == 2);
    CHECK((state(m, r).waiting_queue == std::vector<playerid>{3, 4}));
    start(m, r, 1, 2, 51);
    CHECK(m.finish_game(r, 51, std::nullopt));
    auto s = state(m, r);
    CHECK(s.players.empty());
    CHECK(s.waiting_queue.size() == 4);
    CHECK(s.waiting_queue[0] == 3 && s.waiting_queue[1] == 4);
    CHECK((std::set<playerid>{s.waiting_queue[2], s.waiting_queue[3]} == std::set<playerid>{1, 2}));
    m.fill_seats(r);
    s = state(m, r);
    CHECK(s.players.size() == 2 && s.players.count(3) && s.players.count(4));
    all_unready(s);
    CHECK(!s.arena);
}
void snapshots() {
    room_manager m;
    auto r = create(m, 1, mode::CASUAL);
    CHECK(m.join_room(2, r));
    CHECK(m.take_seat(1));
    auto s = state(m, r);
    CHECK(s.info.rid == r && s.info.owner == 1 && s.info.name == "Test room");
    CHECK(!s.info.is_private && s.info.mode == mode::CASUAL);
    CHECK(s.info.member_count == 2 && s.info.player_count == 1);
    CHECK((members(s) == std::set<playerid>{1, 2}));
    CHECK(s.players.count(1) && !s.players.at(1));
    CHECK(!s.current_game && !s.arena && s.waiting_queue.empty());
    CHECK(m.set_ready(1, true));
    CHECK(!s.players.at(1)); // snapshot is a copy
    CHECK(state(m, r).players.at(1));
    CHECK(!m.get_room_snapshot(99999));
}

int main(int argc, char **argv) {
    const std::pair<const char *, void(*)()> tests[] = {
        {"lifecycle", lifecycle}, {"private_rooms", private_rooms},
        {"casual_seats", casual_seats}, {"manual_seats", manual_seats},
        {"settings", settings}, {"game_lifecycle", game_lifecycle},
        {"queue_fifo", queue_fifo}, {"arena", arena}, {"daily", daily},
        {"rotation", rotation}, {"snapshots", snapshots}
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

CASES = ('lifecycle', 'private_rooms', 'casual_seats', 'manual_seats',
         'settings', 'game_lifecycle', 'queue_fifo', 'arena', 'daily',
         'rotation', 'snapshots')


def find_server(explicit):
    if explicit:
        candidates = [Path(explicit).resolve()]
    else:
        here = Path(__file__).resolve().parent
        candidates = [Path.cwd(), Path.cwd() / 'server', here, here / 'server',
                      here.parent, here.parent / 'server']
    for path in candidates:
        if (path / 'include/room.hpp').is_file() and (path / 'src/room.cpp').is_file():
            return path
    raise SystemExit('Cannot find server/include/room.hpp and server/src/room.cpp. Use --server PATH.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--server', help='Path to server directory')
    parser.add_argument('--case', choices=CASES, help='Run only one test group')
    parser.add_argument('--sanitize', action='store_true', help='Enable address/undefined behavior sanitizers')
    args = parser.parse_args()
    root = find_server(args.server)
    cases = (args.case,) if args.case else CASES
    with tempfile.TemporaryDirectory(prefix='netchess-room-') as tmp:
        source = Path(tmp) / 'test_room.cpp'
        binary = Path(tmp) / 'test_room'
        source.write_text(CPP, encoding='utf-8')
        cmd = ['g++', '-std=c++17', '-Wall', '-Wextra', '-g', '-iquote',
               str(root / 'include'), str(source), str(root / 'src/room.cpp'),
               '-o', str(binary)]
        if args.sanitize:
            cmd[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        print(f'Building Room Manager tests: {root}', flush=True)
        try:
            subprocess.run(cmd, check=True, timeout=120)
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            print(f'[BUILD FAILED] {exc}', file=sys.stderr)
            return 1
        passed = 0
        for case in cases:
            try:
                result = subprocess.run([str(binary), case], capture_output=True,
                                        text=True, timeout=10)
                if result.returncode == 0:
                    print(f'[PASS] {case}')
                    passed += 1
                else:
                    print(f'[FAIL] {case} (exit {result.returncode})')
                    print((result.stderr or result.stdout).strip())
            except subprocess.TimeoutExpired:
                print(f'[FAIL] {case}: timeout')
        print(f'\nResult: {passed}/{len(cases)} test groups passed')
        return int(passed != len(cases))


if __name__ == '__main__':
    sys.exit(main())
