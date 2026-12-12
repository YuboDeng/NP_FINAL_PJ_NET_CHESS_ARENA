// Client state tests: feed server messages by hand, no network.
#include "check.hpp"
#include "chess_util.hpp"
#include "client_state.hpp"

using namespace ncc;

static json game_state(std::uint64_t gid, const std::string &fen, std::uint64_t rev, long long wt = 300000,
                       long long bt = 300000, json result = nullptr) {
    return {{"type", "game_state"}, {"gid", gid}, {"rid", 1}, {"settings", {{"minutes", 5}, {"rated", false}}},
            {"white", 10}, {"black", 11}, {"fen", fen}, {"white_turn", fen.find(" w ") != std::string::npos},
            {"white_time", wt}, {"black_time", bt}, {"revision", rev}, {"training", nullptr},
            {"draw_offer", nullptr}, {"result", result}};
}

static json move_made(std::uint64_t gid, const std::string &uci, std::uint64_t rev) {
    return {{"type", "move_made"}, {"gid", gid}, {"pid", 0}, {"uci", uci}, {"revision", rev},
            {"white_time", 299000}, {"black_time", 300000}};
}

static bool has_request(const Update &u, const std::string &type) {
    for (const auto &r : u.requests) if (r.value("type", "") == type) return true;
    return false;
}

int main() {
    auto t0 = Clock::now();

    // login and role
    ClientState s;
    s.apply({{"type", "guest_login"}, {"success", true}, {"pid", 11}});
    CHECK(s.pid && *s.pid == 11);

    Update u = s.apply(game_state(5, START_FEN, 0), t0);
    CHECK(u.game_started);
    CHECK(s.my_role() == Role::BLACK);
    CHECK(!s.my_turn());
    CHECK(s.game->moves_complete);

    // our move is rejected locally when it is not our turn
    std::string why;
    CHECK(!s.make_move_request("e7e5", why));

    // premove while white thinks
    CHECK(s.set_premove("e7e5", why));
    CHECK(!s.set_premove("e7e4", why));  // pawn cannot jump three
    CHECK(s.premove && *s.premove == "e7e5");

    // white plays; premove is sent immediately with the new revision
    u = s.apply(move_made(5, "e2e4", 1), t0);
    CHECK(u.board_changed);
    CHECK(u.premove_sent && *u.premove_sent == "e7e5");
    CHECK(u.requests.size() == 1 && u.requests[0]["revision"] == 1 && u.requests[0]["uci"] == "e7e5");
    CHECK(s.pending_move && *s.pending_move == "e7e5");
    CHECK(s.game->moves.size() == 1);

    // duplicate / old event is ignored
    u = s.apply(move_made(5, "e2e4", 1), t0);
    CHECK(!u.board_changed);

    // server confirms with game_state (same position) then our move_made
    s.apply(game_state(5, "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1", 1), t0);
    u = s.apply(move_made(5, "e7e5", 2), t0);
    CHECK(u.board_changed);
    CHECK(!s.pending_move);
    CHECK(s.game->moves.size() == 2);

    // e5e4 is blocked by the white pawn, so it cannot be queued
    CHECK(!s.set_premove("e5e4", why));
    // d8h4 is queued and still legal after white's g3, so it is sent
    CHECK(s.set_premove("d8h4", why));
    u = s.apply(move_made(5, "g2g3", 3), t0);
    CHECK(u.premove_sent && *u.premove_sent == "d8h4");

    // stale move error asks for a resync
    u = s.apply({{"type", "make_move"}, {"success", false}, {"error", "stale_position"}});
    CHECK(has_request(u, "get_game_state"));
    CHECK(!s.pending_move);

    // gap in revisions: resync requested, local move list marked incomplete
    u = s.apply(move_made(5, "g1f3", 7), t0);
    CHECK(has_request(u, "get_game_state"));
    CHECK(!s.game->moves_complete);

    // authoritative state wins and asks for history because the move list is broken
    u = s.apply(game_state(5, "rnb1kbnr/pppp1ppp/8/4p3/4P2q/6P1/PPPP1P1P/RNBQKBNR w KQkq - 1 3", 7), t0);
    CHECK(has_request(u, "get_game_history"));
    CHECK(u.board_changed);

    // history restores the move list (used by replay / analysis)
    json hist = {{"type", "get_game_history"}, {"success", true}, {"gid", 5}, {"revision", 7}, {"ply", 4},
                 {"history", {{{"uci", "e2e4"}}, {{"uci", "e7e5"}}, {{"uci", "g2g3"}}, {{"uci", "d8h4"}}}}};
    s.apply(hist);
    CHECK(s.game->moves.size() == 4);
    CHECK(s.game->moves_complete);
    auto b2 = board_at(START_FEN, s.game->moves, 2);
    CHECK(b2 && b2->getFen() == "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2");

    // local clock: side to move counts down, the other side is frozen
    ClientState c;
    c.apply({{"type", "guest_login"}, {"success", true}, {"pid", 10}});
    c.apply(game_state(9, START_FEN, 0, 60000, 60000), t0);
    auto later = t0 + std::chrono::milliseconds(1500);
    CHECK(c.remaining_ms(true, later) <= 58500 && c.remaining_ms(true, later) >= 58400);
    CHECK(c.remaining_ms(false, later) == 60000);
    CHECK(c.my_turn());
    auto req = c.make_move_request("e2e4", why);
    CHECK(req && (*req)["gid"] == 9 && (*req)["revision"] == 0);
    CHECK(!c.make_move_request("e2e5", why));

    // game over clears premove and remembers the game for replay
    json fin = game_state(9, START_FEN, 0, 60000, 60000, {{"outcome", "black_win"}, {"reason", "resign"}});
    fin["type"] = "game_finished";
    fin["history"] = json::array();
    fin["ply"] = 0;
    u = c.apply(fin, t0);
    CHECK(u.game_over);
    CHECK(c.last_finished_gid && *c.last_finished_gid == 9);
    CHECK(!c.my_turn());

    // spectator joining a room with a running game loads it
    ClientState sp;
    sp.apply({{"type", "guest_login"}, {"success", true}, {"pid", 99}});
    u = sp.apply({{"type", "room_state"}, {"rid", 1}, {"current_game", 5}, {"players", json::array()}});
    CHECK(has_request(u, "get_game_state"));
    sp.apply(game_state(5, "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1", 1), t0);
    CHECK(sp.my_role() == Role::SPECTATOR);
    CHECK(!sp.make_move_request("e7e5", why));
    CHECK(!sp.game->moves_complete);

    // utilities
    chess::Board b;
    CHECK(to_san(b, "g1f3") == "Nf3");
    CHECK(legal_ucis(b).size() == 20);
    CHECK(format_ms(65000) == "1:05");
    CHECK(format_ms(9500) == "9.5");

    TEST_DONE("test_state");
}
