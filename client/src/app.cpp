// Client core shared by the text client (main.cpp) and the GUI (gui.cpp).

#include "app.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <sys/select.h>
#include <unistd.h>

namespace ncc {

using std::string;

void App::out(const string &s) {
    if (sink) sink(s, false);
    else std::cout << s << std::endl;
}

void App::note(const string &s) {
    if (sink) sink(s, true);
    else std::cout << "* " << s << std::endl;
}

std::uint64_t App::parse_u64(const string &s, bool &ok) {
    try {
        std::size_t idx = 0;
        unsigned long long v = std::stoull(s, &idx);
        ok = idx == s.size();
        return v;
    } catch (...) {
        ok = false;
        return 0;
    }
}

bool App::engine_ok() {
    if (engine.running()) return true;
    if (!opt.use_engine) { note("engine disabled (--no-engine)"); return false; }
    if (!engine.start(opt.engine_path)) {
        note("cannot start engine: " + engine.error());
        return false;
    }
    note("engine ready: " + engine.name());
    return true;
}

bool App::do_connect() {
    if (!net.connect(opt.host, opt.port)) {
        note("connect " + opt.host + ":" + std::to_string(opt.port) + " failed: " + net.error());
        return false;
    }
    note("connected to " + opt.host + ":" + std::to_string(opt.port));
    want_connected = true;
    reconnect_attempt = 0;
    last_ping = Clock::now();
    resume_tries = 0;
    resume_retry_at = {};
    login_or_resume();
    return true;
}

// After (re)connecting: take the old session back if we have a token, else log in.
void App::login_or_resume() {
    if (!resume_token.empty()) {
        note("resuming session");
        send({{"type", "resume"}, {"resume_token", resume_token}});
    } else if (!st.username.empty()) {
        send({{"type", "guest_login"}, {"username", st.username}});
    }
}

// Server-side Stockfish jobs die with the connection.
void App::clear_server_jobs() {
    srv_hint_job.reset();
    srv_eval_job.reset();
    srv_hint_ack = srv_eval_ack = false;
    if (server_analysis) {
        srv_analysis_job.reset();
        server_analysis = false;
        analyzer.stop();
        note("server analysis interrupted by the disconnect (run analyze again)");
    }
}

void App::on_disconnect(const string &why) {
    if (!net.connected()) return;  // already handled
    note("disconnected: " + why);
    if (st.game && !st.game->finished()) resume_gid = st.game->gid;
    net.close();
    st.reset_session();
    clear_server_jobs();
    if (want_connected && opt.reconnect) {
        reconnect_attempt = 0;
        next_reconnect = Clock::now() + std::chrono::seconds(1);
        note("will reconnect in 1s");
    }
}

void App::send(const json &m) {
    if (!net.connected()) {
        note("not connected (use: connect [host] [port])");
        return;
    }
    if (opt.print_json) out(">> " + m.dump());
    if (!net.send(m)) on_disconnect(net.error());
}

void App::print_game() {
    if (!st.game) { note("no game"); return; }
    const GameView &g = *st.game;
    bool flip = st.my_role() == Role::BLACK;
    auto now = Clock::now();
    std::ostringstream os;
    os << "game " << g.gid << "  you: " << role_name(st.my_role()) << "  rev " << g.revision
       << "  " << (g.white_turn() ? "white" : "black") << " to move\n";
    os << "  black " << (g.black ? std::to_string(*g.black) : "-") << "  " << format_ms(st.remaining_ms(false, now)) << "\n";
    os << render_board(g.board, flip, g.last_move);
    os << "  white " << (g.white ? std::to_string(*g.white) : "-") << "  " << format_ms(st.remaining_ms(true, now));
    if (st.premove) os << "\n  premove: " << *st.premove;
    if (!g.draw_offer.is_null()) os << "\n  draw offered by " << g.draw_offer.dump();
    if (g.finished()) os << "\n  result: " << g.result.dump();
    out(os.str());
}

void App::after_update(const Update &u) {
    for (const auto &n : u.notes) note(n);
    for (const auto &r : u.requests) send(r);
    if (u.board_changed && opt.show_board) print_game();
    if (u.game_started) resume_gid.reset();
    if (st.game && st.game->finished()) {
        bot_req = 0;
        hint_req = 0;
    }
    maybe_bot();
    if (u.board_changed) maybe_eval();
}

void App::handle_server(const json &m) {
    string type = m.value("type", string());
    if (type == "pong") {  // heartbeat ACK, not shown
        if (wait_type == "pong") wait_type.clear();
        return;
    }
    if (opt.print_json) out("<< " + m.dump());
    Update u = st.apply(m);

    if (type == "guest_login" && m.value("success", false)) {
        resume_token = m.value("resume_token", string());
        resume_gid.reset();  // a new pid cannot take over the old game
    }
    if (type == "resume") {
        if (m.value("success", false)) {
            resume_token = m.value("resume_token", string());
            resume_tries = 0;
            // A room game comes back through room_state; direct and training games
            // have to be asked for with the gid we kept.
            if (resume_gid && !st.rid) send({{"type", "get_game_state"}, {"gid", *resume_gid}});
            resume_gid.reset();
        } else if (m.value("error", string()) == "resume_failed") {
            // The server may not have noticed the old connection is gone yet: retry a few
            // times, then give up and log in as a new guest.
            if (++resume_tries < 3) {
                resume_retry_at = Clock::now() + std::chrono::seconds(2 * resume_tries);
                note("will retry resume in " + std::to_string(2 * resume_tries) + "s");
            } else {
                resume_token.clear();
                resume_gid.reset();
                note("cannot resume the old session, logging in again");
                login_or_resume();
            }
        }
    }
    if (type == "logout" && m.value("success", false)) resume_token.clear();
    if (type == "list_players" && m.value("success", false)) {
        for (const auto &p : st.players) {
            std::uint64_t ppid = p.value("pid", std::uint64_t(0));
            string extra;
            if (p.value("spectatable", false)) extra = p.value("requires_approval", false) ? "  watchable (private)" : "  watchable";
            out("  player " + std::to_string(ppid) + "  " + p.value("username", string()) + "  " +
                p.value("status", string()) + extra + (st.pid && *st.pid == ppid ? "  (you)" : ""));
        }
    }
    if (type == "list_rooms" && m.value("success", true)) {
        if (st.rooms.empty()) note("no rooms");
        for (const auto &r : st.rooms) {
            out("  room " + r.value("rid", json()).dump() + "  " + r.value("name", string()) + "  mode=" +
                r.value("mode", string()) + "  members=" + r.value("member_count", json()).dump() +
                "  players=" + r.value("player_count", json()).dump() +
                (r.value("is_private", false) ? "  private" : ""));
        }
    }
    if ((type == "room_state" || type == "get_room_state") && m.value("success", true)) {
        std::ostringstream os;
        os << "room " << m.value("rid", json()).dump() << " '" << m.value("name", string()) << "' owner "
           << m.value("owner", json()).dump() << " mode " << m.value("mode", string()) << " players";
        for (const auto &p : m.value("players", json::array())) {
            os << " " << p.value("pid", json()).dump() << (p.value("ready", false) ? "(ready)" : "");
        }
        os << " members " << m.value("members", json::array()).size();
        note(os.str());
    }
    if (type == "get_pending_requests" || type == "join_request" || type == "player_joined" ||
        type == "player_left" || type == "owner_changed" || type == "rematch_request" ||
        type == "join_request_approved" || type == "join_request_rejected" || type == "daily_arena_result") {
        note(type + " " + m.dump());
    }
    if (type == "get_matchmaking_state") note("matchmaking: " + m.dump());
    handle_server_ai(m, type);

    after_update(u);
    if (on_message) on_message(m);

    if (!wait_type.empty() && type == wait_type) wait_type.clear();
}

void App::move_cmd(const string &uci) {
    if (local.active) { local_move(uci); return; }
    if (!st.game) { note("no game"); return; }
    if (!st.my_turn()) {
        string why;
        if (st.set_premove(uci, why)) note("premove set: " + uci + " (cancel: premove off)");
        else note("cannot premove: " + why);
        return;
    }
    string why;
    auto req = st.make_move_request(uci, why);
    if (!req) { note("move rejected locally: " + why); return; }
    st.pending_move = uci;
    send(*req);
}

// ------------------------------------------------------------ offline AI game

void App::local_engine_turn() {
    if (!local.active) return;
    auto over = local_game_over(local.board);
    if (!over.first.empty()) {
        note("local game over: " + over.first + " (" + over.second + ")");
        local.active = false;
        replay = Replay{START_FEN, local.moves, local.moves.size(), true};
        st.last_finished.reset();
        return;
    }
    bool human_turn = (local.board.sideToMove() == chess::Color::WHITE) == local.human_white;
    if (human_turn) return;
    if (!engine_ok()) return;
    engine.set_level(local.level);
    SearchLimit lim;
    lim.movetime_ms = engine.level_movetime();
    local.req = engine.go(START_FEN, local.moves, lim);
}

void App::local_move(const string &uci) {
    bool human_turn = (local.board.sideToMove() == chess::Color::WHITE) == local.human_white;
    if (!human_turn) { note("wait for the engine"); return; }
    string san = to_san(local.board, uci);
    if (!apply_uci(local.board, uci)) { note("illegal move"); return; }
    local.moves.push_back(uci);
    out("you: " + san);
    if (opt.show_board) out(render_board(local.board, !local.human_white, uci));
    local_engine_turn();
}

// ------------------------------------------------------------ engine while online

void App::maybe_bot() {
    if (bot_level <= 0 || !st.game || !st.my_turn() || st.pending_move || st.premove) return;
    if (bot_req && bot_rev == st.game->revision) return;
    if (!engine_ok()) { bot_level = 0; return; }
    engine.set_level(bot_level);
    SearchLimit lim;
    lim.movetime_ms = engine.level_movetime();
    bot_rev = st.game->revision;
    bot_req = engine.go(st.game->board.getFen(), {}, lim);
}

void App::maybe_eval() {
    if (!live_eval || !st.game || !engine.running()) return;
    if (bot_req || hint_req) return;  // one search at a time; bot has priority
    SearchLimit lim;
    lim.movetime_ms = 300;
    eval_req = engine.go(st.game->board.getFen(), {}, lim);
}

void App::handle_engine(const EngineResult &r) {
    if (analyzer.active() && !server_analysis) {
        if (analyzer.on_result(engine, r)) report_analysis();
        else if (analyzer.active() && analyzer.progress() % 10 == 0)
            note("analyzing " + std::to_string(analyzer.progress()) + "/" + std::to_string(analyzer.total()));
        return;
    }
    if (r.id == local.req && local.active) {
        local.req = 0;
        string san = to_san(local.board, r.bestmove);
        if (!apply_uci(local.board, r.bestmove)) { note("engine move invalid: " + r.bestmove); return; }
        local.moves.push_back(r.bestmove);
        out("engine: " + san + "  (" + score_text(r.info, local.board.sideToMove() != chess::Color::WHITE) + ")");
        if (opt.show_board) out(render_board(local.board, !local.human_white, r.bestmove));
        local_engine_turn();
        return;
    }
    if (r.id == bot_req) {
        bot_req = 0;
        if (!st.game || st.game->revision != bot_rev || !st.my_turn()) { maybe_bot(); return; }  // stale
        note("bot plays " + r.bestmove);
        move_cmd(r.bestmove);
        return;
    }
    if (r.id == hint_req) {
        hint_req = 0;
        auto b = current_board();
        if (!b || b->getFen() != hint_fen) { note("hint is stale (position changed)"); hint_fen.clear(); return; }
        bool wtm = b->sideToMove() == chess::Color::WHITE;
        string pv;
        chess::Board pb = *b;
        for (std::size_t i = 0; i < r.info.pv.size() && i < 6; ++i) {
            pv += to_san(pb, r.info.pv[i]) + " ";
            if (!apply_uci(pb, r.info.pv[i])) break;
        }
        hint_move = r.bestmove;
        note("hint: " + to_san(*b, r.bestmove) + " (" + r.bestmove + ")  eval " + score_text(r.info, wtm) +
             "  depth " + std::to_string(r.info.depth) + "  pv " + pv + " [local engine]");
        return;
    }
    if (r.id == eval_req) {
        eval_req = 0;
        auto b = current_board();
        if (!b) return;
        bool wtm = b->sideToMove() == chess::Color::WHITE;
        eval_text = score_text(r.info, wtm);
        note("eval " + eval_text + " (depth " + std::to_string(r.info.depth) + ") [local engine]");
    }
}

// ------------------------------------------------------------ replay

void App::load_replay() {
    const GameView *g = nullptr;
    if (st.last_finished && st.last_finished->moves_complete) g = &*st.last_finished;
    else if (st.game && st.game->moves_complete) g = &*st.game;
    if (g) {
        replay = Replay{g->start_fen, g->moves, 0, true};
        return;
    }
    if (!local.moves.empty()) {
        replay = Replay{START_FEN, local.moves, 0, true};
        return;
    }
    if (st.game) {
        note("move list incomplete, requesting history");
        send({{"type", "get_game_history"}, {"gid", st.game->gid}});
    } else {
        note("nothing to replay");
    }
}

void App::show_replay() {
    auto b = board_at(replay.start_fen, replay.moves, replay.ply);
    if (!b) { note("replay failed"); return; }
    string last = replay.ply ? replay.moves[replay.ply - 1] : "";
    string san;
    if (replay.ply) {
        auto prev = board_at(replay.start_fen, replay.moves, replay.ply - 1);
        san = to_san(*prev, last);
    }
    out("replay ply " + std::to_string(replay.ply) + "/" + std::to_string(replay.moves.size()) +
        (san.empty() ? "" : "  last " + san));
    out(render_board(*b, false, last));
}

// ------------------------------------------------------------ commands

void App::print_help() {
    out(R"(commands:
  connect [host] [port]      disconnect
  login <name>               logout
  rooms                      create <name> [minutes=5] [casual|manual|arena|rotation] [rated 0|1] [private 0|1]
  join <rid>                 leave           roomstate      seat     unseat    ready [0|1]
  queue / unqueue            request <rid>   approve <pid>  reject <pid>      pending
  quick [minutes]            ranked [minutes]               cancelmm
  watch <rid>                (join a room as spectator and load its game)
  <uci> | move <uci>         e.g. e2e4, e7e8q   (when it is not your turn it becomes a premove)
  premove <uci> | premove off
  resign   draw   accept   decline   claim [uci]   rematch   rematch yes|no
  board    clock   history   chat <text>   raw <json>
  replay [n|next|prev|first|last]
  train [level 1-8] [white|black|random] [assisted|challenge] [minutes 0|1|3|5|10]
                             game against the server's Stockfish
  hint   eval   undo   cancel   (assisted training: done by the server; offline/spectating: local engine)
  analyze [local|stop]       after a game: server analysis for its players, else local Stockfish
  players                    online players (spectate <pid> to watch one)
  spectate <pid>             watch a player's room game      mode <casual|manual|arena|rotation>  (room owner)
  eval on|off   bot <1-8>|off   (local engine)
  ai [level 1-8] [white|black]    ai off     (offline game vs Stockfish, no server needed)
  wait <type> [ms]   sleep <ms>   json on|off   boardprint on|off   help   quit)");
}

void App::handle_line(const string &raw) {
    string line = raw;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    std::size_t p0 = line.find_first_not_of(' ');
    if (p0 == string::npos) return;
    line = line.substr(p0);
    if (line[0] == '#') return;
    std::istringstream is(line);
    string cmd;
    is >> cmd;
    std::vector<string> a;
    for (string t; is >> t;) a.push_back(t);
    auto rest = [&]() {
        std::size_t p = line.find(' ');
        return p == string::npos ? string() : line.substr(p + 1);
    };
    auto gid_req = [&](const char *type) {
        if (!st.game) { note("no game"); return; }
        send({{"type", type}, {"gid", st.game->gid}});
    };
    bool ok = true;

    if (cmd == "help" || cmd == "?") print_help();
    else if (cmd == "quit" || cmd == "exit") quit = true;
    else if (cmd == "connect") {
        if (a.size() >= 1) opt.host = a[0];
        if (a.size() >= 2) opt.port = static_cast<std::uint16_t>(parse_u64(a[1], ok));
        do_connect();
    } else if (cmd == "disconnect") {
        want_connected = false;
        net.close();
        st.reset_session();
        note("disconnected");
    } else if (cmd == "drop") {  // simulate a network failure (keeps auto reconnect)
        on_disconnect("dropped by user");
    } else if (cmd == "login") {
        if (a.empty()) { note("usage: login <name>"); return; }
        st.username = a[0];
        send({{"type", "guest_login"}, {"username", a[0]}});
    } else if (cmd == "logout") send({{"type", "logout"}});
    else if (cmd == "rooms") send({{"type", "list_rooms"}});
    else if (cmd == "players") send({{"type", "list_players"}});
    else if (cmd == "create") {
        json m{{"type", "create_room"}, {"name", a.size() > 0 ? a[0] : "room"},
               {"minutes", a.size() > 1 ? std::stoi(a[1]) : 5}, {"mode", a.size() > 2 ? a[2] : "casual"},
               {"rated", a.size() > 3 && a[3] == "1"}, {"is_private", a.size() > 4 && a[4] == "1"}};
        send(m);
    } else if (cmd == "join" || cmd == "watch") {
        if (a.empty()) { note("usage: " + cmd + " <rid>"); return; }
        std::uint64_t rid = parse_u64(a[0], ok);
        if (!ok) { note("bad rid"); return; }
        send({{"type", "join_room"}, {"rid", rid}});
    } else if (cmd == "leave") send({{"type", "leave_room"}});
    else if (cmd == "roomstate") send({{"type", "get_room_state"}});
    else if (cmd == "seat") send({{"type", "take_seat"}});
    else if (cmd == "unseat") send({{"type", "leave_seat"}});
    else if (cmd == "queue") send({{"type", "join_queue"}});
    else if (cmd == "unqueue") send({{"type", "leave_queue"}});
    else if (cmd == "ready") send({{"type", "set_ready"}, {"ready", a.empty() || a[0] != "0"}});
    else if (cmd == "request" && !a.empty()) send({{"type", "request_join_room"}, {"rid", parse_u64(a[0], ok)}});
    else if (cmd == "approve" && !a.empty()) send({{"type", "approve_join_request"}, {"pid", parse_u64(a[0], ok)}});
    else if (cmd == "reject" && !a.empty()) send({{"type", "reject_join_request"}, {"pid", parse_u64(a[0], ok)}});
    else if (cmd == "pending") send({{"type", "get_pending_requests"}});
    else if (cmd == "quick" || cmd == "ranked") {
        send({{"type", "join_matchmaking"}, {"mode", cmd == "quick" ? "random" : "rated"},
              {"minutes", a.empty() ? 5 : std::stoi(a[0])}});
    } else if (cmd == "cancelmm") send({{"type", "leave_matchmaking"}});
    else if (cmd == "move") { if (!a.empty()) move_cmd(a[0]); }
    else if (cmd == "premove") {
        if (a.empty() || a[0] == "off") { st.cancel_premove(); note("premove cleared"); }
        else {
            string why;
            if (st.set_premove(a[0], why)) note("premove set: " + a[0]);
            else note("cannot premove: " + why);
        }
    } else if (cmd == "resign") gid_req("resign");
    else if (cmd == "draw") gid_req("offer_draw");
    else if (cmd == "accept" || cmd == "decline") {
        if (!st.game) { note("no game"); return; }
        send({{"type", "respond_draw"}, {"gid", st.game->gid}, {"accept", cmd == "accept"}});
    } else if (cmd == "claim") {
        if (!st.game) { note("no game"); return; }
        send({{"type", "claim_draw"}, {"gid", st.game->gid}, {"revision", st.game->revision},
              {"uci", a.empty() ? json(nullptr) : json(a[0])}});
    } else if (cmd == "rematch") {
        std::optional<std::uint64_t> gid = st.last_finished_gid;
        if (!gid) { note("no finished game"); return; }
        if (a.empty()) send({{"type", "request_rematch"}, {"gid", *gid}});
        else send({{"type", "respond_rematch"}, {"gid", *gid}, {"accept", a[0] == "yes"}});
    } else if (cmd == "board" || cmd == "clock") {
        if (local.active) out(render_board(local.board, !local.human_white));
        else print_game();
    } else if (cmd == "history") gid_req("get_game_history");
    else if (cmd == "chat") send({{"type", "room_chat"}, {"message", rest()}});
    else if (cmd == "raw") {
        try { send(json::parse(rest())); } catch (const json::exception &e) { note(string("bad json: ") + e.what()); }
    } else if (cmd == "replay") {
        if (a.empty() || !replay.loaded) { load_replay(); if (!replay.loaded) return; }
        if (!a.empty()) {
            if (a[0] == "next") replay.ply = std::min(replay.ply + 1, replay.moves.size());
            else if (a[0] == "prev") replay.ply = replay.ply ? replay.ply - 1 : 0;
            else if (a[0] == "first") replay.ply = 0;
            else if (a[0] == "last") replay.ply = replay.moves.size();
            else {
                std::uint64_t n = parse_u64(a[0], ok);
                if (ok) replay.ply = std::min<std::size_t>(n, replay.moves.size());
            }
        }
        show_replay();
    } else if (cmd == "hint" || (cmd == "eval" && a.empty())) {
        bool hint = cmd == "hint";
        auto b = current_board();
        if (!b) { note("no game"); return; }
        if (hint) hint_move.clear();
        if (!local.active && st.game && !st.game->finished() && st.my_role() != Role::SPECTATOR &&
            st.my_role() != Role::NONE) {
            // A player in a live server game: only the server may help (assisted training).
            if (!training_assisted()) {
                note(string(hint ? "hints" : "evaluation") + " are only available in assisted training games");
                return;
            }
            hint_fen = b->getFen();
            (hint ? srv_hint_ack : srv_eval_ack) = true;
            send({{"type", hint ? "request_hint" : "request_evaluation"}, {"gid", st.game->gid},
                  {"revision", st.game->revision}});
            note(hint ? "asking the server for a hint..." : "asking the server for an evaluation...");
            return;
        }
        // Offline game, spectating or a finished game: local engine.
        if (!engine_ok()) return;
        engine.set_option("Skill Level", "20");
        SearchLimit lim;
        lim.movetime_ms = 1000;
        hint_fen = b->getFen();
        if (hint) hint_req = engine.go(hint_fen, {}, lim);
        else eval_req = engine.go(hint_fen, {}, lim);
        note("thinking...");
    } else if (cmd == "eval") {
        live_eval = a[0] == "on";
        if (live_eval && engine_ok()) { engine.set_option("Skill Level", "20"); maybe_eval(); }
    } else if (cmd == "cancel") {
        if (srv_hint_job) send({{"type", "cancel_assistance"}, {"job_id", *srv_hint_job}});
        else if (srv_eval_job) send({{"type", "cancel_assistance"}, {"job_id", *srv_eval_job}});
        else note("nothing to cancel");
    } else if (cmd == "undo") {
        if (!st.game) { note("no game"); return; }
        send({{"type", "undo_move"}, {"gid", st.game->gid}, {"revision", st.game->revision}});
    } else if (cmd == "train") {
        // Game against the server's Stockfish. Level 1-8 maps to Skill Level like the local engine.
        static const int skill[] = {0, 3, 6, 9, 12, 15, 18, 20};
        int level = a.size() > 0 ? std::clamp(std::stoi(a[0]), 1, 8) : 3;
        string color = a.size() > 1 ? a[1] : "white";
        string mode = a.size() > 2 ? a[2] : "assisted";
        int minutes = a.size() > 3 ? std::stoi(a[3]) : 0;
        send({{"type", "create_training_game"}, {"mode", mode}, {"color", color}, {"minutes", minutes},
              {"difficulty", skill[level - 1]}});
    } else if (cmd == "spectate") {
        if (a.empty()) { note("usage: spectate <pid>"); return; }
        send({{"type", "spectate_player"}, {"pid", parse_u64(a[0], ok)}});
    } else if (cmd == "mode") {
        if (a.empty()) { note("usage: mode casual|manual|arena|rotation"); return; }
        send({{"type", "change_room_mode"}, {"mode", a[0]}});
    } else if (cmd == "bot") {
        if (a.empty() || a[0] == "off") { bot_level = 0; note("bot off"); }
        else { bot_level = std::clamp(std::stoi(a[0]), 1, 8); note("bot on, level " + std::to_string(bot_level)); maybe_bot(); }
    } else if (cmd == "analyze") {
        if (!a.empty() && a[0] == "stop") {
            if (server_analysis && srv_analysis_job)
                send({{"type", "cancel_post_game_analysis"}, {"job_id", *srv_analysis_job}});
            analyzer.stop();
            server_analysis = false;
            note("analysis stopped");
            return;
        }
        load_replay();
        if (!replay.loaded) return;
        if (replay.moves.empty()) { note("no moves to analyze"); return; }
        analysis.clear();
        // Prefer the server: it analyses finished games for the players of that game.
        bool local_only = !a.empty() && a[0] == "local";
        const GameView *g = st.last_finished ? &*st.last_finished : nullptr;
        if (!local_only && g && net.connected() && st.pid && (g->white == st.pid || g->black == st.pid) &&
            g->moves == replay.moves && !local_view_active()) {
            if (!analyzer.begin(replay.start_fen, replay.moves)) { note("cannot analyze this game"); return; }
            server_analysis = true;
            srv_analysis_gid = g->gid;
            note("server analysis of " + std::to_string(replay.moves.size()) + " plies (about 1.5 s per position)");
            next_server_analysis();
            return;
        }
        server_analysis = false;
        if (!engine_ok()) return;
        engine.set_option("Skill Level", "20");
        SearchLimit lim;
        lim.depth = (a.empty() || local_only) ? 12 : std::stoi(a[0]);
        if (!analyzer.start(engine, replay.start_fen, replay.moves, lim)) note("cannot analyze this game");
        else if (!analyzer.active()) report_analysis();
        else note("analyzing " + std::to_string(replay.moves.size()) + " plies at depth " + std::to_string(lim.depth) +
                  " [local engine]");
    } else if (cmd == "ai") {
        if (!a.empty() && a[0] == "off") { local.active = false; engine.cancel(); note("local game stopped"); return; }
        if (!engine_ok()) return;
        local = LocalGame{};
        local.level = a.size() > 0 ? std::clamp(std::stoi(a[0]), 1, 8) : 3;
        local.human_white = !(a.size() > 1 && a[1] == "black");
        local.active = true;
        engine.new_game();
        note("local game vs Stockfish level " + std::to_string(local.level) + ", you are " +
             (local.human_white ? "white" : "black"));
        if (opt.show_board) out(render_board(local.board, !local.human_white));
        local_engine_turn();
    } else if (cmd == "wait") {
        if (a.empty()) return;
        wait_type = a[0];
        int ms = a.size() > 1 ? std::stoi(a[1]) : 10000;
        wait_deadline = Clock::now() + std::chrono::milliseconds(ms);
    } else if (cmd == "sleep") {
        sleep_until = Clock::now() + std::chrono::milliseconds(a.empty() ? 1000 : std::stoi(a[0]));
    } else if (cmd == "json") opt.print_json = a.empty() || a[0] == "on";
    else if (cmd == "boardprint") opt.show_board = a.empty() || a[0] == "on";
    else if (cmd.size() >= 4 && cmd.size() <= 5 && cmd[0] >= 'a' && cmd[0] <= 'h' && cmd[1] >= '1' && cmd[1] <= '8')
        move_cmd(cmd);
    else note("unknown command (help)");
}

void App::start() {
    if (!opt.name.empty()) st.username = opt.name;
    if (!opt.offline) do_connect();
}

bool App::idle() const {
    return commands.empty() && wait_type.empty() && Clock::now() >= sleep_until;
}

bool App::step(int timeout_ms, int extra_fd, bool *extra_ready) {
    if (extra_ready) *extra_ready = false;
    if (quit) return false;
    auto now = Clock::now();

    // Run queued commands unless a scripted wait/sleep is active.
    while (!commands.empty() && !quit) {
        if (!wait_type.empty()) {
            if (now < wait_deadline) break;
            note("wait " + wait_type + " timed out");
            wait_type.clear();
        }
        if (now < sleep_until) break;
        string c = commands.front();
        commands.pop_front();
        try {
            handle_line(c);
        } catch (const std::exception &e) {
            note(string("bad arguments: ") + e.what());
        }
        now = Clock::now();
        last_cmd = now;
    }
    if (quit) return false;

    if (net.connected() && now - last_ping >= ping_interval) {
        last_ping = now;
        if (!net.send({{"type", "ping"}})) on_disconnect(net.error());
    }
    if (net.connected() && resume_retry_at != Clock::time_point{} && now >= resume_retry_at && !st.pid) {
        resume_retry_at = {};
        if (!resume_token.empty()) send({{"type", "resume"}, {"resume_token", resume_token}});
    }

    if (!net.connected() && want_connected && opt.reconnect && now >= next_reconnect &&
        next_reconnect != Clock::time_point{}) {
        ++reconnect_attempt;
        note("reconnecting (attempt " + std::to_string(reconnect_attempt) + ")");
        if (do_connect()) {
            next_reconnect = {};
        } else {
            int delay = std::min(1 << std::min(reconnect_attempt, 4), 15);
            next_reconnect = now + std::chrono::seconds(delay);
            if (reconnect_attempt >= 10) { note("giving up reconnect"); next_reconnect = {}; }
        }
    }

    fd_set rfds, wfds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    int maxfd = -1;
    auto add = [&](int fd, fd_set &s) { if (fd >= 0) { FD_SET(fd, &s); maxfd = std::max(maxfd, fd); } };
    add(extra_fd, rfds);
    if (net.connected()) {
        add(net.fd(), rfds);
        if (net.want_write()) add(net.fd(), wfds);
    }
    if (engine.running()) add(engine.fd(), rfds);

    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int rc = select(maxfd + 1, &rfds, &wfds, nullptr, &tv);
    if (rc < 0) {
        if (errno == EINTR) return true;
        perror("select");
        return false;
    }

    if (extra_fd >= 0 && extra_ready) *extra_ready = FD_ISSET(extra_fd, &rfds);
    if (net.connected() && FD_ISSET(net.fd(), &wfds)) {
        if (!net.on_writable()) on_disconnect(net.error());
    }
    if (net.connected() && FD_ISSET(net.fd(), &rfds)) {
        std::vector<json> msgs;
        std::vector<string> bad;
        bool alive = net.on_readable(msgs, &bad);
        for (const auto &b : bad) note("unparsable line from server: " + b);
        for (const auto &m : msgs) handle_server(m);
        if (!alive) on_disconnect(net.error());
    }
    if (engine.running() && FD_ISSET(engine.fd(), &rfds)) {
        std::vector<EngineResult> res;
        if (!engine.on_readable(res)) {
            note("engine died: " + engine.error());
            engine.quit();
        }
        for (const auto &r : res) handle_engine(r);
    }

    // Flag fall is decided by the server; we only warn locally.
    if (st.game && !st.game->finished() && st.my_turn()) {
        bool white = st.my_role() == Role::WHITE;
        long long left = st.remaining_ms(white);
        if (st.game->minutes > 0 && left < 10000 &&
            Clock::now() - last_clock_print > std::chrono::seconds(2)) {
            last_clock_print = Clock::now();
            note("low time: " + format_ms(left));
        }
    }
    return !quit;
}

void App::shutdown() {
    engine.quit();
    net.close();
}

// ------------------------------------------------------------ server AI (Stockfish on the server)

std::optional<chess::Board> App::current_board() const {
    if (local.active || (!local.moves.empty() && !st.game)) return local.board;
    if (st.game) return st.game->board;
    return std::nullopt;
}

bool App::training_assisted() const {
    return st.game && st.game->training.is_object() && st.game->training.value("mode", string()) == "assisted";
}

bool App::local_view_active() const { return local.active || (!local.moves.empty() && !st.game); }

// Server scores are already from white's point of view.
static int score_white_cp(const json &score) {
    std::int64_t v = score.value("value", std::int64_t{0});
    if (score.value("type", string()) == "mate") return v > 0 ? 10000 - static_cast<int>(v) : -10000 - static_cast<int>(v);
    return static_cast<int>(v);
}

static string score_str(const json &score) {
    if (!score.is_object()) return "?";
    char buf[48];
    std::int64_t v = score.value("value", std::int64_t{0});
    if (score.value("type", string()) == "mate") std::snprintf(buf, sizeof buf, "#%lld", static_cast<long long>(v));
    else std::snprintf(buf, sizeof buf, "%+.2f", v / 100.0);
    string s = buf;
    string bound = score.value("bound", string("exact"));
    if (bound == "lowerbound") s = ">=" + s;
    if (bound == "upperbound") s = "<=" + s;
    return s;
}

void App::next_server_analysis() {
    if (!analyzer.active()) { server_analysis = false; report_analysis(); return; }
    srv_analysis_job.reset();
    send({{"type", "request_post_game_analysis"}, {"gid", srv_analysis_gid}, {"ply", analyzer.next_index()}});
}

void App::report_analysis() {
    out("analysis done:");
    analysis = analyzer.report();
    for (const auto &m : analysis) {
        std::ostringstream os;
        os << "  " << (m.ply + 1) / 2 << (m.ply % 2 ? ". " : "... ") << m.san << "  eval " << m.eval_after / 100.0;
        if (!m.label.empty()) os << "  " << m.label << " (-" << m.loss << "cp, best " << m.best << ")";
        out(os.str());
    }
    out(analyzer.summary());
}

void App::handle_server_ai(const json &m, const string &type) {
    bool ok = m.value("success", false);
    auto job = m.contains("job_id") && m["job_id"].is_number_unsigned()
                   ? std::optional<std::uint64_t>(m["job_id"].get<std::uint64_t>())
                   : std::nullopt;

    if (type == "request_hint" || type == "request_evaluation") {
        bool hint = type == "request_hint";
        (hint ? srv_hint_ack : srv_eval_ack) = false;
        if (ok || m.value("error", string()) == "assistance_already_pending") (hint ? srv_hint_job : srv_eval_job) = job;
    } else if (type == "hint_result" || type == "evaluation_result") {
        bool hint = type == "hint_result";
        auto &mine = hint ? srv_hint_job : srv_eval_job;
        if (!job || mine != job) return;
        mine.reset();
        bool current = st.game && st.game->gid == m.value("gid", std::uint64_t(-1)) &&
                       st.game->revision == m.value("revision", std::uint64_t(-1));
        if (!ok) {
            note(string(hint ? "hint" : "evaluation") + " " + m.value("status", string("failed")) + ": " +
                 m.value("error", string()));
            return;
        }
        if (!current) { note("server result is stale (position changed)"); return; }
        const json info = m.value("info", json());
        string sc = info.is_object() ? score_str(info.value("score", json())) : "?";
        if (hint) {
            hint_move = m.value("bestmove", string());
            hint_fen = st.game->board.getFen();
            note("hint: " + to_san(st.game->board, hint_move) + " (" + hint_move + ")  eval " + sc + " [server]");
        } else {
            eval_text = sc;
            note("eval " + sc + (info.is_object() ? " (depth " + info.value("depth", json(0)).dump() + ")" : "") +
                 " [server]");
        }
    } else if (type == "cancel_assistance" && ok) {
        note("assistance cancelled");
    } else if (type == "undo_move" && ok) {
        hint_move.clear();
        note("move undone");
    } else if (type == "create_training_game" && ok) {
        note("training game against the server's Stockfish started");
    } else if (type == "request_post_game_analysis") {
        if (!server_analysis) return;
        if (ok) { srv_analysis_job = job; return; }
        string err = m.value("error", string());
        if (err == "analysis_already_pending" && job) {  // a job from before is still running; wait for it
            srv_analysis_job = job;
            return;
        }
        note("server analysis unavailable (" + err + "), using the local engine");
        server_analysis = false;
        analyzer.stop();
        submit("analyze local");
    } else if (type == "post_game_analysis_result") {
        if (!server_analysis || !job || srv_analysis_job != job) return;
        srv_analysis_job.reset();
        if (!ok) {
            if (m.value("status", string()) == "cancelled") return;
            note("server analysis failed (" + m.value("error", string()) + "), using the local engine");
            server_analysis = false;
            analyzer.stop();
            submit("analyze local");
            return;
        }
        if (m.value("ply", std::size_t(-1)) != analyzer.next_index()) { next_server_analysis(); return; }
        const json info = m.value("info", json());
        int cp = info.is_object() && info.value("score", json()).is_object() ? score_white_cp(info["score"]) : 0;
        analyzer.feed(cp, m.value("bestmove", json()).is_string() ? m["bestmove"].get<string>() : string());
        if (analyzer.active() && analyzer.progress() % 10 == 0)
            note("analyzing " + std::to_string(analyzer.progress()) + "/" + std::to_string(analyzer.total()) +
                 " [server]");
        next_server_analysis();
    } else if (type == "game_started") {
        hint_move.clear();
        hint_fen.clear();
        srv_hint_job.reset();
        srv_eval_job.reset();
        srv_hint_ack = srv_eval_ack = false;
        eval_text.clear();
    }
}

}  // namespace ncc
