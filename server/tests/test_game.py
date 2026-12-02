#!/usr/bin/env python3
"""Build and run isolated NetChess Game Manager tests (C++17, no network)."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

CPP = r'''
#include "game.hpp"
#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string("line ") + std::to_string(__LINE__) + ": " + #expr); } while (false)

using namespace std::chrono_literals;
using MR = move_result;
using GO = game_outcome;
using ER = game_end_reason;
using TM = training_mode;
using CP = color_preference;
using clock_type = std::chrono::steady_clock;
constexpr gameid missing = 999999;

static game_snapshot state(const game_manager &m, gameid gid) {
    return m.get_game_snapshot(gid).value();
}
static std::vector<move_record> history(const game_manager &m, gameid gid) {
    return m.get_game_history(gid).value();
}
static gameid create(game_manager &m, roomid rid = 10, playerid a = 1,
                     playerid b = 2, int minutes = 10, bool rated = false) {
    return m.create_game(rid, a, b, {minutes, rated}).value();
}
static gameid training(game_manager &m, CP color = CP::WHITE,
                       TM mode = TM::ASSISTED, int minutes = 0, playerid pid = 1) {
    return m.create_training_game(pid, color, minutes, {mode, 1}).value();
}
static std::optional<playerid> turn(const game_snapshot &s) {
    return s.white_turn ? s.white : s.black;
}
static void play(game_manager &m, gameid gid, const std::string &uci) {
    auto s = state(m, gid);
    auto r = m.make_move(gid, turn(s), s.revision, uci);
    if (r != MR::SUCCESS) throw std::runtime_error(
        "move " + uci + " failed at revision " + std::to_string(s.revision) +
        ", result=" + std::to_string(static_cast<int>(r)));
}
static void play_line(game_manager &m, gameid gid,
                      std::initializer_list<const char *> line) {
    for (auto uci : line) play(m, gid, uci);
}
static void result(const game_manager &m, gameid gid, GO outcome, ER reason) {
    auto s = state(m, gid);
    CHECK(s.result.has_value());
    CHECK(s.result->outcome == outcome);
    CHECK(s.result->reason == reason);
    CHECK(!s.draw_offer);
}
static void unchanged(const game_manager &m, gameid gid, const game_snapshot &before,
                      std::size_t plies) {
    auto after = state(m, gid);
    CHECK(after.fen == before.fen);
    CHECK(after.revision == before.revision);
    CHECK(after.white_turn == before.white_turn);
    CHECK(history(m, gid).size() == plies);
    CHECK(after.result.has_value() == before.result.has_value());
}
static void lifecycle() {
    game_manager m;
    CHECK(!m.get_game_snapshot(missing));
    CHECK(!m.get_game_history(missing));
    CHECK(!m.find_game_by_pid(1));
    CHECK(!m.create_game(10, 1, 1, {5, false}));
    for (int minutes : {-1, 0, 2, 6, 60})
        CHECK(!m.create_game(10, 1, 2, {minutes, false}));
    auto gid = create(m, 10, 1, 2, 5, true);
    auto s = state(m, gid);
    CHECK(s.gid == gid && s.rid == 10);
    CHECK(s.settings.minutes == 5 && s.settings.rated);
    CHECK(s.white && s.black && s.white != s.black);
    CHECK((s.white == 1 && s.black == 2) || (s.white == 2 && s.black == 1));
    CHECK(s.white_turn && s.revision == 0);
    CHECK(s.fen == chess::Board{}.getFen());
    CHECK(s.white_time > 0ms && s.white_time <= 300000ms);
    CHECK(s.black_time == 300000ms);
    CHECK(!s.training && !s.result && !s.draw_offer);
    CHECK(history(m, gid).empty());
    CHECK(m.find_game_by_pid(1) == gid && m.find_game_by_pid(2) == gid);
    CHECK(!m.create_game(10, 3, 4, {5, false}));
    CHECK(!m.create_game(11, 1, 3, {5, false}));
    CHECK(!m.create_game(11, 3, 2, {5, false}));
    CHECK(!m.create_training_game(1, CP::WHITE, 0, {TM::ASSISTED, 1}));
    auto other = create(m, 11, 3, 4);
    CHECK(other != gid);
    CHECK(!m.remove_game(gid));
    CHECK(m.abort_game(gid));
    CHECK(!m.find_game_by_pid(1));
    // Finished games retain their slot until Application removes them.
    CHECK(!m.create_game(10, 1, 2, {5, false}));
    CHECK(m.remove_game(gid));
    CHECK(!m.remove_game(gid));
    CHECK(!m.get_game_snapshot(gid));
    CHECK(create(m, 10, 1, 2) != gid);
}
static void moves() {
    game_manager m;
    auto gid = create(m);
    auto s = state(m, gid);
    CHECK(m.make_move(missing, 1, 0, "e2e4") == MR::GAME_NOT_FOUND);
    CHECK(m.make_move(gid, s.white, 1, "e2e4") == MR::STALE_POSITION);
    CHECK(m.make_move(gid, s.black, 0, "e2e4") == MR::NOT_YOUR_TURN);
    CHECK(m.make_move(gid, 99, 0, "e2e4") == MR::NOT_YOUR_TURN);
    CHECK(m.make_move(gid, std::nullopt, 0, "e2e4") == MR::NOT_YOUR_TURN);
    for (auto bad : {"", "e2e5", "e9e4", "e2e4q", "e2e4junk", "E2E4"})
        CHECK(m.make_move(gid, s.white, 0, bad) == MR::ILLEGAL_MOVE);
    unchanged(m, gid, s, 0);
    play(m, gid, "e2e4");
    auto after = state(m, gid);
    CHECK(after.revision == 1 && !after.white_turn && after.fen != s.fen);
    CHECK(m.make_move(gid, s.black, 0, "e7e5") == MR::STALE_POSITION);
    play(m, gid, "e7e5");
    play(m, gid, "g1f3");
    auto h = history(m, gid);
    CHECK(h.size() == 3);
    CHECK(chess::uci::moveToUci(h[0].move) == "e2e4");
    CHECK(chess::uci::moveToUci(h[1].move) == "e7e5");
    CHECK(chess::uci::moveToUci(h[2].move) == "g1f3");
    CHECK(state(m, gid).revision == 3);
}
static void special_moves() {
    // Castling, en passant and promotion using normal public move requests.
    {
        game_manager m; auto gid = training(m);
        play_line(m, gid, {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "e1g1"});
        CHECK(state(m, gid).fen.substr(0, state(m, gid).fen.find(' ')).find("RNBQ1RK1") != std::string::npos);
        CHECK(chess::uci::moveToUci(history(m, gid).back().move) == "e1g1");
    }
    {
        game_manager m; auto gid = training(m);
        play_line(m, gid, {"e2e4", "a7a6", "e4e5", "d7d5"});
        auto before = state(m, gid);
        play(m, gid, "e5d6");
        CHECK(state(m, gid).fen.find("p2P4/8/") != std::string::npos);
        CHECK(m.undo_move(gid, 1, 5));
        CHECK(state(m, gid).fen == before.fen);
        CHECK(state(m, gid).revision == 6);
    }
    {
        game_manager m; auto gid = training(m);
        play_line(m, gid, {"a2a4", "h7h5", "a4a5", "h5h4", "a5a6", "h4h3", "a6b7", "h3g2"});
        auto before = state(m, gid);
        CHECK(m.make_move(gid, 1, before.revision, "b7a8") == MR::ILLEGAL_MOVE);
        play(m, gid, "b7a8q");
        CHECK(state(m, gid).fen.front() == 'Q');
        CHECK(m.undo_move(gid, 1, 9));
        CHECK(state(m, gid).fen == before.fen);
    }
}
static void checkmate() {
    game_manager m; auto gid = create(m);
    auto s = state(m, gid);
    play_line(m, gid, {"f2f3", "e7e5", "g2g4"});
    CHECK(m.offer_draw(gid, *s.black));
    play(m, gid, "d8h4");
    result(m, gid, GO::BLACK_WIN, ER::CHECKMATE);
    auto end = state(m, gid);
    CHECK(end.revision == 4 && history(m, gid).size() == 4);
    CHECK(m.make_move(gid, s.white, end.revision, "g4g5") == MR::GAME_FINISHED);
    CHECK(!m.resign(gid, *s.white));
    CHECK(!m.abort_game(gid));
    CHECK(!m.offer_draw(gid, *s.white));
    CHECK(!m.find_game_by_pid(*s.white));
    CHECK(m.remove_game(gid));
}
static void stalemate() {
    // A known 19-ply stalemate from the standard initial position.
    game_manager m; auto gid = training(m);
    play_line(m, gid, {"e2e3", "a7a5", "d1h5", "a8a6", "h5a5", "h7h5",
        "a5c7", "a6h6", "h2h4", "f7f6", "c7d7", "e8f7", "d7b7", "d8d3",
        "b7b8", "d3h7", "b8c8", "f7g6", "c8e6"});
    result(m, gid, GO::DRAW, ER::STALEMATE);
}
static void insufficient_material() {
    // Legal sequence from the initial board ending with two bare kings.
    game_manager m; auto gid = training(m);
    play_line(m, gid, {
        "g1h3", "g7g5", "h3g5", "f7f5", "g5h7", "h8h7", "f2f4", "h7h2", "h1h2", "f8h6",
        "h2h6", "g8h6", "e2e4", "f5e4", "d1g4", "h6g4", "f1d3", "e4d3", "c2d3", "g4f2",
        "e1f2", "e7e5", "f4e5", "d8f6", "e5f6", "e8f7", "g2g3", "f7f6", "a2a3", "d7d6",
        "g3g4", "c8g4", "b2b3", "g4e2", "f2e2", "b8d7", "e2f1", "d7e5", "f1e2", "e5d3",
        "e2d3", "a8c8", "d3d4", "d6d5", "d4d5", "c7c6", "d5c5", "c8e8", "a3a4", "e8f8",
        "c5c4", "c6c5", "c4c5", "b7b6", "c5b5", "f6f5", "a4a5", "b6a5", "a1a5", "f8f7",
        "a5a7", "f7a7", "c1a3", "a7a3", "b1a3", "f5f4", "b5b6", "f4g4", "b6a7", "g4f4",
        "a3c2", "f4f3", "c2e3", "f3e4", "a7b8", "e4d3", "b8c7", "d3d2", "c7b6", "d2e3",
        "b6a5", "e3e2", "a5b6", "e2d1", "b6a7", "d1d2", "a7a8", "d2c2", "a8b8", "c2b3",
    });
    result(m, gid, GO::DRAW, ER::INSUFFICIENT_MATERIAL);
    CHECK(history(m, gid).size() == 90);
}
static void draw_agreement() {
    game_manager m; auto gid = create(m);
    auto s = state(m, gid);
    auto w = *s.white, b = *s.black;
    CHECK(!m.offer_draw(missing, w));
    CHECK(!m.offer_draw(gid, 99));
    CHECK(!m.respond_draw(gid, b, true));
    CHECK(m.offer_draw(gid, w));
    CHECK(state(m, gid).draw_offer == w);
    CHECK(!m.offer_draw(gid, b));
    CHECK(!m.respond_draw(gid, w, true));
    CHECK(!m.respond_draw(gid, 99, true));
    CHECK(m.respond_draw(gid, b, false));
    CHECK(!state(m, gid).draw_offer && !state(m, gid).result);
    CHECK(m.offer_draw(gid, w));
    play(m, gid, "e2e4"); // offerer's own move does not cancel the offer
    CHECK(state(m, gid).draw_offer == w);
    CHECK(m.make_move(gid, b, 1, "e7e4") == MR::ILLEGAL_MOVE);
    CHECK(state(m, gid).draw_offer == w);
    play(m, gid, "e7e5"); // recipient's legal move declines the offer
    CHECK(!state(m, gid).draw_offer);
    CHECK(m.offer_draw(gid, b));
    CHECK(m.respond_draw(gid, w, true));
    result(m, gid, GO::DRAW, ER::DRAW_AGREEMENT);
    CHECK(!m.respond_draw(gid, w, true));
    CHECK(state(m, gid).revision == 2);
}
static void repetition_cycle(game_manager &m, gameid gid) {
    play_line(m, gid, {"g1f3", "g8f6", "f3g1", "f6g8"});
}
static void repetition() {
    {
        game_manager m; auto gid = training(m);
        CHECK(!m.claim_draw(gid, 1, 0));
        CHECK(!m.claim_draw(gid, 99, 0));
        repetition_cycle(m, gid);
        CHECK(!m.claim_draw(gid, 1, 4));
        repetition_cycle(m, gid);
        CHECK(!state(m, gid).result); // third occurrence requires a claim
        CHECK(!m.claim_draw(gid, 1, 7));
        CHECK(m.claim_draw(gid, 1, 8));
        result(m, gid, GO::DRAW, ER::THREEFOLD_REPETITION);
    }
    {
        game_manager m; auto gid = training(m, CP::BLACK);
        repetition_cycle(m, gid);
        play_line(m, gid, {"g1f3", "g8f6", "f3g1"});
        auto before = state(m, gid);
        CHECK(!m.claim_draw(gid, 1, 7, std::string("f6f8")));
        unchanged(m, gid, before, 7);
        CHECK(m.claim_draw(gid, 1, 7, std::string("f6g8")));
        result(m, gid, GO::DRAW, ER::THREEFOLD_REPETITION);
        CHECK(state(m, gid).fen == before.fen);
        CHECK(history(m, gid).size() == 7 && state(m, gid).revision == 7);
    }
    {
        game_manager m; auto gid = training(m);
        for (int i = 0; i < 3; ++i) repetition_cycle(m, gid);
        CHECK(!state(m, gid).result);
        repetition_cycle(m, gid);
        result(m, gid, GO::DRAW, ER::FIVEFOLD_REPETITION);
        CHECK(history(m, gid).size() == 16);
    }
}
// Fixed legal fixture: four opening pawn moves, then 150 quiet plies.
// No third repetition, checkmate or stalemate in this line.
static std::vector<std::string> quiet_line() {
    return {
        "e2e4", "e7e5", "d2d4", "d7d5", "c1d2", "d8e7", "d2f4", "c8h3", "f4e3", "h3d7",
        "d1f3", "g8f6", "f3h3", "e8d8", "e3f4", "b8c6", "f4g3", "a8c8", "g3f4", "d7e8",
        "b1a3", "e7d6", "e1d2", "c6e7", "a3b1", "d6a6", "h3f3", "a6b6", "f3d1", "e8a4",
        "g1h3", "c8b8", "f1c4", "b6d6", "h1e1", "d6a6", "e1e3", "f6e8", "h3g1", "h8g8",
        "f4h6", "e8f6", "d1c1", "g8h8", "d2d1", "a4d7", "e3e2", "d7f5", "g1f3", "a6e6",
        "f3g1", "e6c6", "h6e3", "e7g8", "e2e1", "f5g6", "e3f4", "f6g4", "c4d3", "c6a4",
        "b1d2", "g6f5", "d3a6", "d8e8", "f4h6", "a4a3", "d2f3", "b8a8", "a6f1", "a8b8",
        "f1c4", "b8d8", "e1f1", "g8f6", "f3e1", "f6h5", "c4e2", "h8g8", "h6f4", "a3c3",
        "g1h3", "e8d7", "e1d3", "f8b4", "c1b1", "g8e8", "f1h1", "d8c8", "f4e3", "e8e7",
        "h1e1", "h5g3", "d3c1", "c8h8", "e1g1", "d7e6", "e3f4", "g4f6", "f4e3", "h8g8",
        "e2f1", "f6g4", "f1b5", "g8f8", "e3d2", "f5g6", "b5d3", "e7e8", "d3a6", "e8d8",
        "a6c4", "g3f5", "d2f4", "d8d6", "c4d3", "c3b3", "c1e2", "b4a5", "f4d2", "f8a8",
        "d2e1", "a5d2", "e2c3", "a8g8", "d3e2", "g8a8", "e2a6", "a8d8", "a6c4", "d2g5",
        "g1f1", "d6b6", "c3e2", "b3b5", "e2c1", "d8f8", "e1d2", "e6e7", "f1g1", "e7e8",
        "c4b3", "b5b4", "d2c3", "g5e3", "b3c4", "b4a5", "d1e1", "a5c5", "c4b3", "g4h6",
        "b3c4", "e3f4", "c1e2", "f4g5",
    };
}
static void move_count_rules() {
    auto line = quiet_line();
    {
        game_manager m; auto gid = training(m, CP::BLACK);
        for (int i = 0; i < 103; ++i) play(m, gid, line[i]);
        auto before = state(m, gid);
        CHECK(!m.claim_draw(gid, 1, 103));
        CHECK(m.claim_draw(gid, 1, 103, line[103]));
        result(m, gid, GO::DRAW, ER::FIFTY_MOVE_RULE);
        CHECK(state(m, gid).fen == before.fen && history(m, gid).size() == 103);
    }
    {
        game_manager m; auto gid = training(m);
        for (int i = 0; i < 104; ++i) play(m, gid, line[i]);
        CHECK(!state(m, gid).result);
        CHECK(m.claim_draw(gid, 1, 104));
        result(m, gid, GO::DRAW, ER::FIFTY_MOVE_RULE);
    }
    {
        game_manager m; auto gid = training(m);
        for (int i = 0; i < 153; ++i) play(m, gid, line[i]);
        CHECK(!state(m, gid).result);
        play(m, gid, line[153]);
        result(m, gid, GO::DRAW, ER::SEVENTY_FIVE_MOVE_RULE);
    }
}
static void clocks() {
    game_manager m; auto gid = create(m, 10, 1, 2, 1);
    auto a = state(m, gid);
    std::this_thread::sleep_for(40ms);
    auto b = state(m, gid);
    CHECK(b.white_time < a.white_time && b.black_time == a.black_time);
    CHECK(b.revision == 0 && m.check_timeout().empty());
    CHECK(m.make_move(gid, b.white, 0, "e2e5") == MR::ILLEGAL_MOVE);
    std::this_thread::sleep_for(25ms);
    auto c = state(m, gid);
    CHECK(c.white_time < b.white_time);
    play(m, gid, "e2e4");
    auto h = history(m, gid);
    CHECK(h[0].white_time <= c.white_time && h[0].black_time == 60000ms);
    std::this_thread::sleep_for(40ms);
    auto d = state(m, gid);
    CHECK(d.white_time == h[0].white_time && d.black_time < h[0].black_time);
    play(m, gid, "e7e5");
    auto h2 = history(m, gid);
    CHECK(h2[1].white_time == h[0].white_time && h2[1].black_time <= d.black_time);
    CHECK(m.resign(gid, *d.black));
    auto end = state(m, gid);
    std::this_thread::sleep_for(25ms);
    auto later = state(m, gid);
    CHECK(end.white_time == later.white_time && end.black_time == later.black_time);
    result(m, gid, GO::WHITE_WIN, ER::RESIGNATION);
    CHECK(m.check_timeout().empty());
}
static void disconnect() {
    game_manager m; auto gid = create(m);
    auto a = state(m, gid);
    auto w = *a.white, b = *a.black;
    CHECK(!m.disconnect_forfeit(w, clock_type::now() + 1h));
    CHECK(!m.disconnect_forfeit(w, clock_type::now() - 1h));
    CHECK(!m.disconnect_forfeit(99, clock_type::now()));
    CHECK(m.offer_draw(gid, w));
    auto deadline = clock_type::now();
    std::this_thread::sleep_for(35ms);
    auto live = state(m, gid);
    CHECK(m.disconnect_forfeit(b, deadline) == gid);
    result(m, gid, GO::WHITE_WIN, ER::DISCONNECT);
    auto end = state(m, gid);
    CHECK(end.white_time > live.white_time); // settle at deadline, not processing time
    CHECK(end.black_time == a.black_time);
    CHECK(!m.disconnect_forfeit(w, clock_type::now()));
}
static void abort_and_resign() {
    game_manager m; auto gid = create(m);
    auto a = state(m, gid);
    CHECK(!m.resign(gid, 99));
    CHECK(!m.resign(missing, 1));
    CHECK(!m.abort_game(missing));
    play(m, gid, "e2e4");
    CHECK(m.offer_draw(gid, *a.white));
    auto before = state(m, gid);
    CHECK(m.abort_game(gid));
    result(m, gid, GO::ABORTED, ER::ABORTED);
    auto end = state(m, gid);
    CHECK(end.fen == before.fen && end.revision == before.revision);
    CHECK(history(m, gid).size() == 1);
    CHECK(!m.abort_game(gid) && !m.resign(gid, *a.white));
    CHECK(m.remove_game(gid));
    auto second = create(m);
    auto b = state(m, second);
    CHECK(m.offer_draw(second, *b.white));
    CHECK(m.resign(second, *b.black));
    result(m, second, GO::WHITE_WIN, ER::RESIGNATION);
}
static void training_modes() {
    game_manager m;
    CHECK(!m.create_training_game(1, CP::WHITE, 2, {TM::ASSISTED, 1}));
    CHECK(!m.create_training_game(1, static_cast<CP>(99), 0, {TM::ASSISTED, 1}));
    auto gid = training(m, CP::WHITE, TM::CHALLENGE);
    auto s = state(m, gid);
    CHECK(!s.rid && !s.settings.rated && s.settings.minutes == 0);
    CHECK(s.training && s.training->mode == TM::CHALLENGE && s.training->difficulty == 1);
    CHECK(s.white == 1 && !s.black);
    CHECK(s.white_time == 0ms && s.black_time == 0ms);
    CHECK(!m.create_training_game(1, CP::BLACK, 0, {TM::ASSISTED, 1}));
    CHECK(!m.create_game(10, 1, 2, {5, false}));
    CHECK(!m.offer_draw(gid, 1));
    CHECK(!m.can_request_assistance(gid, 1, 0));
    CHECK(m.make_move(gid, std::nullopt, 0, "e2e4") == MR::NOT_YOUR_TURN);
    play(m, gid, "e2e4");
    CHECK(m.make_move(gid, 1, 1, "e7e5") == MR::NOT_YOUR_TURN);
    CHECK(m.make_move(gid, std::nullopt, 1, "e7e5") == MR::SUCCESS);
    CHECK(!m.undo_move(gid, 1, 2));
    CHECK(m.check_timeout().empty());
    CHECK(state(m, gid).white_time == 0ms && state(m, gid).black_time == 0ms);
    auto other = training(m, CP::RANDOM, TM::ASSISTED, 3, 2);
    auto t = state(m, other);
    CHECK((t.white == 2 && !t.black) || (t.black == 2 && !t.white));
    CHECK(t.settings.minutes == 3);
    CHECK(m.resign(gid, 1));
    result(m, gid, GO::BLACK_WIN, ER::RESIGNATION);
}
static void assistance() {
    game_manager m; auto gid = training(m);
    CHECK(!m.can_request_assistance(missing, 1, 0));
    CHECK(!m.can_request_assistance(gid, 99, 0));
    CHECK(!m.can_request_assistance(gid, 1, 1));
    CHECK(m.can_request_assistance(gid, 1, 0));
    play(m, gid, "e2e4");
    CHECK(!m.can_request_assistance(gid, 1, 1));
    play(m, gid, "e7e5");
    CHECK(m.can_request_assistance(gid, 1, 2));
    CHECK(m.undo_move(gid, 1, 2));
    CHECK(!m.can_request_assistance(gid, 1, 2));
    CHECK(m.can_request_assistance(gid, 1, 3));
    CHECK(m.abort_game(gid));
    CHECK(!m.can_request_assistance(gid, 1, 3));
    auto other = create(m, 10, 3, 4);
    CHECK(!m.can_request_assistance(other, *state(m, other).white, 0));
    CHECK(!m.undo_move(other, *state(m, other).white, 0));
}
static void undo() {
    {
        game_manager m; auto gid = training(m);
        auto initial = state(m, gid);
        CHECK(!m.undo_move(gid, 1, 0));
        CHECK(!m.undo_move(missing, 1, 0));
        play(m, gid, "e2e4");
        CHECK(!m.undo_move(gid, 99, 1));
        CHECK(!m.undo_move(gid, 1, 0));
        CHECK(m.undo_move(gid, 1, 1));
        auto a = state(m, gid);
        CHECK(a.fen == initial.fen && a.white_turn && a.revision == 2);
        CHECK(history(m, gid).empty());
        CHECK(m.make_move(gid, std::nullopt, 1, "e7e5") == MR::STALE_POSITION);
        play_line(m, gid, {"d2d4", "d7d5"});
        CHECK(m.undo_move(gid, 1, 4));
        CHECK(state(m, gid).fen == initial.fen && state(m, gid).revision == 5);
        CHECK(history(m, gid).empty());
        CHECK(!m.undo_move(gid, 1, 5));
        CHECK(m.abort_game(gid));
        CHECK(!m.undo_move(gid, 1, 5));
    }
    {
        game_manager m; auto gid = training(m, CP::BLACK);
        CHECK(!m.undo_move(gid, 1, 0));
        play(m, gid, "e2e4");
        auto first = state(m, gid);
        CHECK(!m.undo_move(gid, 1, 1));
        play(m, gid, "e7e5");
        CHECK(m.undo_move(gid, 1, 2));
        CHECK(state(m, gid).fen == first.fen && state(m, gid).revision == 3);
        play_line(m, gid, {"c7c5", "g1f3"});
        CHECK(m.undo_move(gid, 1, 5));
        CHECK(state(m, gid).fen == first.fen && state(m, gid).revision == 6);
        CHECK(history(m, gid).size() == 1);
    }
    {
        game_manager m; auto gid = training(m, CP::WHITE, TM::ASSISTED, 1);
        std::this_thread::sleep_for(35ms);
        play(m, gid, "e2e4");
        std::this_thread::sleep_for(35ms);
        play(m, gid, "e7e5");
        auto retained = history(m, gid).back();
        auto base = state(m, gid);
        std::this_thread::sleep_for(35ms);
        play(m, gid, "g1f3");
        std::this_thread::sleep_for(35ms);
        play(m, gid, "b8c6");
        auto before = state(m, gid);
        CHECK(m.undo_move(gid, 1, 4));
        auto after = state(m, gid);
        CHECK(after.fen == base.fen && after.revision == 5);
        CHECK(after.black_time == retained.black_time);
        CHECK(after.white_time <= retained.white_time && after.white_time > before.white_time);
        CHECK(history(m, gid).size() == 2);
        CHECK(m.undo_move(gid, 1, 5));
        auto initial = state(m, gid);
        CHECK(initial.black_time == 60000ms && initial.white_time <= 60000ms);
        CHECK(initial.white_time > after.white_time && history(m, gid).empty());
    }
}
static void snapshots() {
    game_manager m; auto gid = create(m);
    auto a = state(m, gid);
    auto h = history(m, gid);
    a.fen = "modified"; a.settings.minutes = 99;
    CHECK(state(m, gid).fen != a.fen && state(m, gid).settings.minutes != 99);
    play(m, gid, "e2e4");
    CHECK(h.empty());
    auto h2 = history(m, gid);
    h2.clear();
    CHECK(history(m, gid).size() == 1);
    CHECK(!m.get_game_history(missing) && !m.get_game_snapshot(missing));
}
static void timeout() {
    // All timed games start before a single real wait. No test-only private
    // access, clock mutation, fake production source, or 60s wait per case.
    game_manager m;
    auto tick = create(m, 10, 1, 2, 1);
    auto move = create(m, 11, 3, 4, 1);
    auto resign = create(m, 12, 5, 6, 1);
    auto agreement = create(m, 13, 7, 8, 1);
    auto claim = create(m, 14, 9, 10, 1);
    auto early = create(m, 15, 11, 12, 1);
    auto late = create(m, 16, 13, 14, 1);
    auto abort = create(m, 17, 15, 16, 1);
    auto assist = training(m, CP::WHITE, TM::ASSISTED, 1, 17);
    auto unlimited = training(m, CP::WHITE, TM::ASSISTED, 0, 18);
    auto black_tick = create(m, 18, 19, 20, 1);
    play(m, black_tick, "e2e4");
    play_line(m, assist, {"e2e4", "e7e5"});
    CHECK(m.offer_draw(agreement, *state(m, agreement).white));
    auto deadline = clock_type::now();
    std::cout << "Waiting 61 seconds for actual 1-minute clocks..." << std::endl;
    std::this_thread::sleep_for(61s);
    CHECK(state(m, tick).white_time == 0ms && !state(m, tick).result);
    CHECK(m.make_move(move, state(m, move).white, 0, "e2e4") == MR::TIMEOUT);
    result(m, move, GO::BLACK_WIN, ER::TIMEOUT);
    CHECK(m.resign(resign, *state(m, resign).black));
    result(m, resign, GO::BLACK_WIN, ER::TIMEOUT);
    CHECK(m.respond_draw(agreement, *state(m, agreement).black, true));
    result(m, agreement, GO::BLACK_WIN, ER::TIMEOUT);
    CHECK(m.claim_draw(claim, *state(m, claim).white, 0));
    result(m, claim, GO::BLACK_WIN, ER::TIMEOUT);
    CHECK(m.disconnect_forfeit(*state(m, early).black, deadline) == early);
    result(m, early, GO::WHITE_WIN, ER::DISCONNECT);
    CHECK(state(m, early).white_time > 0ms);
    CHECK(m.disconnect_forfeit(*state(m, late).black, clock_type::now()) == late);
    result(m, late, GO::BLACK_WIN, ER::TIMEOUT);
    CHECK(m.abort_game(abort));
    result(m, abort, GO::ABORTED, ER::ABORTED);
    CHECK(!m.can_request_assistance(assist, 17, 2));
    CHECK(!m.undo_move(assist, 17, 2));
    auto ids = m.check_timeout();
    std::sort(ids.begin(), ids.end());
    std::vector<gameid> expected{tick, assist, black_tick};
    std::sort(expected.begin(), expected.end());
    CHECK(ids == expected);
    result(m, tick, GO::BLACK_WIN, ER::TIMEOUT);
    result(m, assist, GO::BLACK_WIN, ER::TIMEOUT);
    result(m, black_tick, GO::WHITE_WIN, ER::TIMEOUT);
    CHECK(state(m, black_tick).black_time == 0ms);
    CHECK(!state(m, unlimited).result && m.can_request_assistance(unlimited, 18, 0));
    CHECK(m.check_timeout().empty());
}

int main(int argc, char **argv) {
    const std::pair<const char *, void(*)()> tests[] = {
        {"lifecycle", lifecycle}, {"moves", moves}, {"special_moves", special_moves},
        {"checkmate", checkmate}, {"stalemate", stalemate}, {"insufficient_material", insufficient_material},
        {"draw_agreement", draw_agreement},
        {"repetition", repetition}, {"move_count_rules", move_count_rules},
        {"clocks", clocks}, {"disconnect", disconnect}, {"abort_and_resign", abort_and_resign},
        {"training_modes", training_modes}, {"assistance", assistance}, {"undo", undo},
        {"snapshots", snapshots}, {"timeout", timeout}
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

CASES = ('lifecycle', 'moves', 'special_moves', 'checkmate', 'stalemate',
         'insufficient_material', 'draw_agreement', 'repetition', 'move_count_rules', 'clocks', 'disconnect',
         'abort_and_resign', 'training_modes', 'assistance', 'undo', 'snapshots', 'timeout')


def find_server(explicit):
    if explicit:
        candidates = [Path(explicit).resolve()]
    else:
        here = Path(__file__).resolve().parent
        candidates = [Path.cwd(), Path.cwd() / 'server', here, here.parent,
                      here.parent / 'server']
    for root in candidates:
        if all((root / p).is_file() for p in ('include/game.hpp', 'src/game.cpp',
                                               'third_party/chess/chess.hpp')):
            return root
    raise SystemExit('Cannot find game.hpp, game.cpp and third_party/chess/chess.hpp. Use --server PATH.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--server', help='Path to server directory')
    parser.add_argument('--case', choices=CASES, help='Run one test group (timeout waits 61 seconds)')
    parser.add_argument('--slow', action='store_true', help='Include the real-clock timeout test')
    parser.add_argument('--sanitize', action='store_true', help='Enable address/undefined behavior sanitizers')
    args = parser.parse_args()
    root = find_server(args.server)
    cases = (args.case,) if args.case else (CASES if args.slow else CASES[:-1])
    with tempfile.TemporaryDirectory(prefix='netchess-game-') as tmp:
        source = Path(tmp) / 'test_game.cpp'
        binary = Path(tmp) / 'test_game'
        source.write_text(CPP, encoding='utf-8')
        cmd = ['g++', '-std=c++17', '-Wall', '-Wextra', '-g', '-pthread',
               '-I', str(root / 'include'), '-I', str(root / 'third_party/chess'),
               str(source), str(root / 'src/game.cpp'), '-o', str(binary)]
        if args.sanitize:
            cmd[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        print(f'Building Game Manager tests: {root}', flush=True)
        try:
            subprocess.run(cmd, check=True, timeout=180)
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
            print(f'[BUILD FAILED] {exc}', file=sys.stderr)
            return 1
        passed = 0
        for case in cases:
            if case == 'timeout':
                print('[RUN] timeout (61-second real-clock wait)', flush=True)
            try:
                result = subprocess.run([str(binary), case], capture_output=True,
                                        text=True, timeout=90 if case == 'timeout' else 20)
                if result.returncode == 0:
                    print(f'[PASS] {case}', flush=True)
                    passed += 1
                else:
                    print(f'[FAIL] {case} (exit {result.returncode})', flush=True)
                    print((result.stderr or result.stdout).strip(), flush=True)
            except (OSError, subprocess.TimeoutExpired) as exc:
                print(f'[FAIL] {case}: {exc}', flush=True)
        if not args.case and not args.slow:
            print('[SKIP] timeout: use --slow or --case timeout')
        print(f'\nResult: {passed}/{len(cases)} test groups passed')
        return int(passed != len(cases))


if __name__ == '__main__':
    sys.exit(main())
