#include "client_state.hpp"

#include "chess_util.hpp"

namespace ncc {

const char *role_name(Role r) {
    switch (r) {
        case Role::WHITE: return "white";
        case Role::BLACK: return "black";
        case Role::SPECTATOR: return "spectator";
        default: return "none";
    }
}

static std::optional<std::uint64_t> opt_u64(const json &m, const char *key) {
    if (!m.contains(key) || !m.at(key).is_number_integer()) return std::nullopt;
    return m.at(key).get<std::uint64_t>();
}

std::optional<chess::Board> board_at(const std::string &start_fen,
                                     const std::vector<std::string> &moves, std::size_t ply) {
    chess::Board b;
    if (!b.setFen(start_fen)) return std::nullopt;
    for (std::size_t i = 0; i < ply && i < moves.size(); ++i) {
        if (!apply_uci(b, moves[i])) return std::nullopt;
    }
    return b;
}

Role ClientState::my_role() const {
    if (!game || !pid) return Role::NONE;
    if (game->white && *game->white == *pid) return Role::WHITE;
    if (game->black && *game->black == *pid) return Role::BLACK;
    return Role::SPECTATOR;
}

bool ClientState::my_turn() const {
    if (!game || game->finished()) return false;
    Role r = my_role();
    return (r == Role::WHITE && game->white_turn()) || (r == Role::BLACK && !game->white_turn());
}

long long ClientState::remaining_ms(bool white, Clock::time_point now) const {
    if (!game) return 0;
    long long base = white ? game->white_ms : game->black_ms;
    // The server sends clocks only with game_state / move_made (already reduced by the
    // elapsed time at send time), so the running side is counted down locally.
    if (!game->finished() && game->minutes > 0 && game->white_turn() == white) {
        auto el = std::chrono::duration_cast<std::chrono::milliseconds>(now - game->stamp).count();
        base -= el;
    }
    return base < 0 ? 0 : base;
}

std::optional<json> ClientState::make_move_request(const std::string &uci, std::string &why) const {
    if (!game) { why = "no game"; return std::nullopt; }
    if (game->finished()) { why = "game finished"; return std::nullopt; }
    Role r = my_role();
    if (r != Role::WHITE && r != Role::BLACK) { why = "you are not a player"; return std::nullopt; }
    if (!my_turn()) { why = "not your turn"; return std::nullopt; }
    if (pending_move) { why = "previous move still waiting for the server"; return std::nullopt; }
    if (!find_legal(game->board, uci)) { why = "illegal move"; return std::nullopt; }
    return json{{"type", "make_move"}, {"gid", game->gid}, {"revision", game->revision}, {"uci", uci}};
}

bool ClientState::set_premove(const std::string &uci, std::string &why) {
    if (!game || game->finished()) { why = "no running game"; return false; }
    Role r = my_role();
    if (r != Role::WHITE && r != Role::BLACK) { why = "you are not a player"; return false; }
    chess::Color c = r == Role::WHITE ? chess::Color::WHITE : chess::Color::BLACK;
    if (!premove_plausible(game->board, c, uci)) { why = "premove not possible from this position"; return false; }
    premove = uci;
    return true;
}

void ClientState::reset_session() {
    pid.reset();
    rid.reset();
    room = nullptr;
    in_matchmaking = false;
    premove.reset();
    pending_move.reset();
    if (game) {
        last_finished = game;
        last_finished_gid = game->gid;
    }
    game.reset();
}

void ClientState::try_premove(Update &u) {
    if (!premove || !my_turn() || pending_move) return;
    std::string why;
    std::string uci = *premove;
    premove.reset();
    auto req = make_move_request(uci, why);
    if (!req) {
        u.premove_dropped = uci;
        u.notes.push_back("premove " + uci + " cancelled (" + why + ")");
        return;
    }
    pending_move = uci;
    u.requests.push_back(*req);
    u.premove_sent = uci;
    u.notes.push_back("premove " + uci + " sent");
}

void ClientState::on_game_state(const json &m, Clock::time_point now, Update &u, bool finished_event) {
    auto gid = opt_u64(m, "gid");
    if (!gid) return;
    std::string fen = m.value("fen", std::string());

    bool fresh = !game || game->gid != *gid;
    if (fresh && last_finished && last_finished->gid == *gid && !last_finished->finished()) {
        // A game cut off by a disconnect, sent again after the session was resumed.
        game = *last_finished;
        last_finished.reset();
        last_finished_gid.reset();
        fresh = false;
        u.notes.push_back("game " + std::to_string(*gid) + " restored");
    }
    if (fresh) {
        // A game we already saw finish can be re-sent (game_finished then nothing); keep it.
        if (last_finished && last_finished->gid == *gid && !finished_event) return;
        GameView g;
        g.gid = *gid;
        g.start_fen = START_FEN;
        game = g;
        premove.reset();
        pending_move.reset();
        u.game_started = true;
    }
    GameView &g = *game;
    g.rid = opt_u64(m, "rid");
    g.white = opt_u64(m, "white");
    g.black = opt_u64(m, "black");
    if (m.contains("settings") && m["settings"].is_object()) {
        g.minutes = m["settings"].value("minutes", 0);
        g.rated = m["settings"].value("rated", false);
    }
    g.white_ms = m.value("white_time", 0LL);
    g.black_ms = m.value("black_time", 0LL);
    g.stamp = now;
    g.revision = m.value("revision", std::uint64_t{0});
    g.result = m.contains("result") ? m["result"] : json(nullptr);
    g.draw_offer = m.contains("draw_offer") ? m["draw_offer"] : json(nullptr);
    g.training = m.contains("training") ? m["training"] : json(nullptr);

    if (fresh) g.moves_complete = (fen == START_FEN);

    chess::Board server_board;
    if (!server_board.setFen(fen)) {
        u.notes.push_back("bad fen from server: " + fen);
        return;
    }
    if (g.board.getFen() != server_board.getFen()) {
        // Our move list no longer explains the position (we missed a move, undo, ...).
        if (g.moves_complete && !fresh) {
            auto expected = board_at(g.start_fen, g.moves, g.moves.size());
            if (!expected || expected->getFen() != server_board.getFen()) {
                g.moves_complete = false;
                u.requests.push_back({{"type", "get_game_history"}, {"gid", g.gid}});
            }
        } else if (!g.moves_complete) {
            u.requests.push_back({{"type", "get_game_history"}, {"gid", g.gid}});
        }
        g.board = server_board;
        u.board_changed = true;
    }

    if (pending_move) {
        // A game_state after our move: the server either accepted it (it is no longer
        // our turn) or we will get an error reply; either way the board is authoritative.
        if (!my_turn()) pending_move.reset();
    }

    if (g.finished()) {
        premove.reset();
        pending_move.reset();
        u.game_over = true;
        last_finished = g;
        last_finished_gid = g.gid;
        u.notes.push_back("game " + std::to_string(g.gid) + " over: " +
                          g.result.value("outcome", std::string("?")) + " (" +
                          g.result.value("reason", std::string("?")) + ")");
    } else {
        try_premove(u);
    }
}

void ClientState::on_move_made(const json &m, Clock::time_point now, Update &u) {
    auto gid = opt_u64(m, "gid");
    if (!gid || !game || game->gid != *gid) {
        if (gid) u.requests.push_back({{"type", "get_game_state"}, {"gid", *gid}});
        return;
    }
    GameView &g = *game;
    std::uint64_t rev = m.value("revision", std::uint64_t{0});
    std::string uci = m.value("uci", std::string());
    if (rev <= g.revision) return;  // duplicate or old event
    g.white_ms = m.value("white_time", g.white_ms);
    g.black_ms = m.value("black_time", g.black_ms);
    g.stamp = now;

    std::string san = to_san(g.board, uci);
    if (rev == g.revision + 1 && apply_uci(g.board, uci)) {
        g.revision = rev;
        if (g.moves_complete) g.moves.push_back(uci);
        g.last_move = uci;
        u.board_changed = true;
        u.notes.push_back("move " + san + " (" + uci + ")");
    } else {
        // Gap or move we cannot apply: ask for the authoritative state.
        g.revision = rev;
        g.moves_complete = false;
        u.requests.push_back({{"type", "get_game_state"}, {"gid", g.gid}});
        u.notes.push_back("out of sync, resyncing");
    }
    if (pending_move && *pending_move == uci) pending_move.reset();
    // The following game_state (or game_finished) confirms; premove fires on it, but we
    // can already try here to save a round trip.
    try_premove(u);
}

void ClientState::on_history(const json &m, Update &u) {
    auto gid = opt_u64(m, "gid");
    if (!gid || !m.contains("history") || !m["history"].is_array()) return;
    std::vector<std::string> moves;
    for (const auto &h : m["history"]) moves.push_back(h.value("uci", std::string()));
    auto apply_to = [&](GameView &g) {
        auto b = board_at(START_FEN, moves, moves.size());
        if (!b) {
            u.notes.push_back("history does not replay from the start position");
            return;
        }
        g.start_fen = START_FEN;
        g.moves = moves;
        g.moves_complete = b->getFen() == g.board.getFen() || g.finished();
        g.last_move = moves.empty() ? std::string() : moves.back();
    };
    if (game && game->gid == *gid) apply_to(*game);
    if (last_finished && last_finished->gid == *gid) apply_to(*last_finished);
    u.notes.push_back("history: " + std::to_string(moves.size()) + " plies");
}

Update ClientState::apply(const json &msg, Clock::time_point now) {
    Update u;
    if (!msg.is_object()) return u;
    std::string type = msg.value("type", std::string());
    bool has_success = msg.contains("success");
    bool ok = msg.value("success", true);

    if (has_success && !ok) {
        std::string err = msg.value("error", std::string("unknown"));
        u.notes.push_back(type + " failed: " + err);
        if (type == "make_move") {
            pending_move.reset();
            if (err == "stale_position" || err == "not_your_turn") {
                if (game) u.requests.push_back({{"type", "get_game_state"}, {"gid", game->gid}});
            }
        }
        return u;
    }

    if (type == "guest_login") {
        pid = opt_u64(msg, "pid");
        u.notes.push_back("logged in, pid=" + (pid ? std::to_string(*pid) : std::string("?")));
    } else if (type == "resume") {
        pid = opt_u64(msg, "pid");
        username = msg.value("username", username);
        u.notes.push_back("session resumed, pid=" + (pid ? std::to_string(*pid) : std::string("?")));
    } else if (type == "list_players") {
        players = msg.value("players", json::array());
    } else if (type == "logout") {
        reset_session();
    } else if (type == "list_rooms") {
        rooms = msg.value("rooms", json::array());
    } else if (type == "create_room" || type == "join_room") {
        if (auto r = opt_u64(msg, "rid")) rid = r;  // room_state is broadcast by the server
    } else if (type == "spectate_player") {
        if (msg.value("pending", false)) u.notes.push_back("the room is private: join request sent to its owner");
        else if (auto r = opt_u64(msg, "rid")) rid = r;
    } else if (type == "leave_room") {
        rid.reset();
        room = nullptr;
    } else if (type == "room_state" || type == "get_room_state") {
        room = msg;
        rid = opt_u64(msg, "rid");
        // Joining a room with a running game (spectating): load that game.
        if (auto cg = opt_u64(msg, "current_game")) {
            if (!game || game->gid != *cg) u.requests.push_back({{"type", "get_game_state"}, {"gid", *cg}});
        }
    } else if (type == "join_matchmaking") {
        in_matchmaking = true;
    } else if (type == "leave_matchmaking" || type == "matchmaking_failed") {
        in_matchmaking = false;
        if (type == "matchmaking_failed") u.notes.push_back("matchmaking failed");
    } else if (type == "game_started") {
        in_matchmaking = false;
        if (auto g = opt_u64(msg, "gid")) {
            u.notes.push_back("game started, gid=" + std::to_string(*g));
            if (!game || game->gid != *g) u.requests.push_back({{"type", "get_game_state"}, {"gid", *g}});
        }
    } else if (type == "game_state" || type == "get_game_state") {
        on_game_state(msg, now, u, false);
    } else if (type == "game_finished") {
        on_game_state(msg, now, u, true);
        on_history(msg, u);
        if (msg.contains("rating") && msg["rating"].is_object()) {
            const auto &r = msg["rating"];
            u.notes.push_back("rating white " + r["white"].value("old_rating", json()).dump() + " -> " +
                              r["white"].value("new_rating", json()).dump() + ", black " +
                              r["black"].value("old_rating", json()).dump() + " -> " +
                              r["black"].value("new_rating", json()).dump());
        }
    } else if (type == "move_made") {
        on_move_made(msg, now, u);
    } else if (type == "get_game_history") {
        on_history(msg, u);
    } else if (type == "make_move") {
        // accepted; move_made carries the actual update
    } else if (type == "chat_message") {
        u.notes.push_back("[chat] " + msg.value("username", std::string("?")) + ": " +
                          msg.value("message", std::string()));
    }
    return u;
}

}  // namespace ncc
