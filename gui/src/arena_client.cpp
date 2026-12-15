#include "arena_client.hpp"
#include <algorithm>
#include <chrono>

namespace arena {
using namespace std::chrono_literals;

void Online::reset() {
    net.reset();
    token.clear();
    queue.clear();
    pending.clear();
    retries = 0;
    retry_at = {};
}
void Online::open(std::string h, int p, json auth) {
    if (opening.valid())
        return;
    reset();
    host = std::move(h);
    port = p;
    queue.push_back(std::move(auth));
    dial();
}
void Online::dial() {
    retry_at = {};
    opening = std::async(std::launch::async, [h = host, p = port] {
        auto conn = std::make_unique<ncc::NetClient>();
        conn->connect(h, p, 2500);
        return conn;
    });
}
bool Online::post(json msg) {
    if (!net || queue.size() >= 64)
        return false;
    auto type = msg.at("type").get<std::string>();
    if (type.substr(0, 4) == "get_" || type.substr(0, 5) == "list_") {
        if (std::find(queue.begin(), queue.end(), msg) != queue.end())
            return true;
    }
    queue.push_back(std::move(msg));
    return true;
}
void Online::lost() {
    net.reset();
    queue.clear();
    pending.clear();
    if (!token.empty() && retries < 7) {
        retry_at = Clock::now() + std::chrono::seconds(1 << std::min(retries++, 3));
        receive({{"type", "reconnecting"}, {"attempt", retries}});
    } else {
        reset();
        receive({{"type", "offline"}});
    }
}
void Online::flush() {
    if (!net || !pending.empty() || queue.empty())
        return;
    json req = std::move(queue.front());
    queue.pop_front();
    pending = req.at("type").get<std::string>();
    if (pending == "ping")
        pending = "pong";
    deadline = Clock::now() + 15s;
    if (!net->send(req))
        lost();
}
void Online::poll() {
    auto now = Clock::now();
    if (retry_at != Clock::time_point{} && now >= retry_at)
        dial();
    if (opening.valid() && opening.wait_for(0ms) == std::future_status::ready) {
        net = opening.get();
        if (!net->connected()) {
            lost();
            return;
        }
        ping_at = now + 10s;
        if (!token.empty())
            post({{"type", "resume"}, {"resume_token", token}});
    }
    if (!net)
        return;
    if (!pending.empty() && now > deadline) {
        lost();
        return;
    }
    if (now >= ping_at) {
        queue.push_front({{"type", "ping"}});
        ping_at = now + 10s;
    }
    if (net->want_write() && !net->on_writable()) {
        lost();
        return;
    }
    std::vector<json> messages;
    bool alive = net->on_readable(messages);
    for (auto &msg : messages) {
        if (!msg.is_object() || !msg.contains("type") || !msg["type"].is_string())
            continue;
        auto type = msg["type"].get<std::string>();
        if (type == pending || type == "error")
            pending.clear();
        if (type == "resume" && !msg.value("success", false)) {
            lost();
            return;
        }
        if ((type == "guest_login" || type == "login" || type == "resume") && msg.value("success", false)) {
            token = msg.value("resume_token", std::string{});
            retries = 0;
            msg.erase("resume_token");
        }
        bool ended = type == "force_logout" || (type == "logout" && msg.value("success", false));
        if (ended)
            reset();
        if (type != "pong")
            receive(msg);
        if (!net)
            return;
    }
    if (!alive) {
        lost();
        return;
    }
    flush();
}

bool Study::play(const std::string &uci) {
    auto m = ncc::find_legal(position, uci);
    if (!m)
        return false;
    position.makeMove(*m);
    applied.resize(cursor);
    applied.push_back(*m);
    line.resize(cursor);
    line.push_back(uci);
    ++cursor;
    return true;
}
void Study::undo() {
    if (!cursor)
        return;
    // The copy keeps its own reversible stack.
    position.unmakeMove(applied.at(cursor - 1));
    --cursor;
}
void Study::redo() {
    if (cursor < line.size() && ncc::apply_uci(position, line[cursor]))
        ++cursor;
}

void Model::clear() {
    state = ncc::ClientState{};
    players = json::array();
    profile = finished = nullptr;
    plies = json::array();
    registered = false;
    back();
}
void Model::apply(const json &m) {
    auto type = m.value("type", std::string{});
    if (type == "force_logout" || type == "offline" || (type == "logout" && m.value("success", false))) {
        clear();
        return;
    }
    if (type == "reconnecting") {
        state.pending_move.reset();
        state.cancel_premove();
        return;
    }
    if (!m.value("success", true)) {
        if (type == "make_move")
            for (auto &req : state.apply(m).requests)
                link.post(req);
        return;
    }
    if (type == "guest_login" || type == "login" || type == "resume") {
        if (type != "resume")
            clear();
        state.pid = m.at("pid").get<Id>();
        registered = type == "login" || (type == "resume" && registered);
        state.username = m.value("username", state.username);
        if (type == "login")
            profile = m;
        link.post({{"type", "get_session_state"}});
        return;
    }
    if (type == "get_session_state") {
        registered = m.at("registered");
        state.username = m.at("username").get<std::string>();
        state.in_matchmaking = m.at("queued");
        state.rid.reset();
        state.room = nullptr;
        state.game.reset();
        finished = nullptr;
        plies = json::array();
        back();
        if (m.at("room").is_object())
            apply(m.at("room"));
        if (m.at("game").is_object())
            apply(m.at("game"));
        return;
    }
    if (type == "get_profile")
        profile = m;
    if (type == "list_players")
        players = m.at("players");
    bool changeRoom = (type == "room_state" || type == "get_room_state") &&
                      (!state.room.is_object() || state.room.at("rid") != m.at("rid"));
    if (type == "leave_room" || (changeRoom && !running())) {
        state.game.reset();
        state.cancel_premove();
        state.pending_move.reset();
        finished = nullptr;
        plies = json::array();
        back();
    }
    if (type == "game_started") {
        back();
        finished = nullptr;
        plies = json::array();
    }
    const bool snap = type == "game_state" || type == "get_game_state" || type == "game_finished";
    const bool hist = type == "get_game_history";
    if (snap || hist || type == "move_made") {
        if (state.game && state.game->gid == m.at("gid")) {
            if (m.at("revision") < state.game->revision ||
                (state.game->finished() && type != "game_finished" && !hist))
                return;
            if (type == "move_made" && m.at("revision") == state.game->revision)
                return;
        } else if (hist || type == "move_made")
            return;
    }
    if (type == "move_made") {
        plies.push_back(
            {{"uci", m.at("uci")}, {"white_time", m.at("white_time")}, {"black_time", m.at("black_time")}});
    }
    if (type == "game_finished") {
        finished = m;
        plies = m.at("history");
        // Keep the spectator's local variation open, but let its slider
        // reach the actual final position and show the official result.
        if (reviewing && !record.contains("record_id") && !participant())
            record = finished;
    }
    if (hist)
        plies = m.at("history");
    auto update = state.apply(m);
    if (update.game_started) {
        back();
        if (type != "game_finished")
            plies = json::array();
    }
    for (const auto &req : update.requests) {
        if (type == "game_started" || type == "game_finished")
            continue;
        if (req.at("type") == "make_move" && !participant())
            continue;
        if (!link.post(req) && req.at("type") == "make_move")
            state.pending_move.reset();
    }
    if (type == "undo_move" && running())
        link.post({{"type", "get_game_history"}, {"gid", state.game->gid}});
    if (type == "join_matchmaking" && running())
        state.in_matchmaking = false;
}
std::string Model::move(const std::string &uci) {
    if (study)
        return study->play(uci) ? "" : "Illegal variation";
    if (reviewing || !livePlayer())
        return "Read-only board";
    std::string why;
    if (!state.my_turn()) {
        if (state.set_premove(uci, why))
            return "";
        return why;
    }
    auto req = state.make_move_request(uci, why);
    if (!req)
        return why;
    if (!link.post(*req))
        return "Connection unavailable";
    state.pending_move = uci;
    return "";
}
void Model::review(json game) {
    if (livePlayer())
        return;
    record = std::move(game);
    reviewing = true;
    seek(record.at("history").size());
}
size_t Model::count() const {
    return reviewing ? record.at("history").size() : (state.game ? state.game->moves.size() : 0);
}
void Model::seek(size_t target) {
    if (!reviewing)
        return;
    study.reset();
    ply = std::min(target, count());
    replayBoard.setFen(record.value("initial_fen", ncc::START_FEN));
    replayLast.clear();
    for (size_t i = 0; i < ply; ++i) {
        auto uci = record.at("history")[i].at("uci").get<std::string>();
        if (!ncc::apply_uci(replayBoard, uci)) {
            ply = i;
            break;
        }
        replayLast = uci;
    }
}
void Model::branch() {
    if (livePlayer())
        return;
    if (!reviewing && state.game) {
        json game = {{"history", plies},
                     {"white_time", state.game->white_ms},
                     {"black_time", state.game->black_ms},
                     {"settings", {{"minutes", state.game->minutes}}},
                     {"result", state.game->result}};
        if (!finished.is_null())
            game = finished;
        review(game);
    }
    if (reviewing)
        study = Study{replayBoard, {}, 0, {}};
}
void Model::back() {
    record = nullptr;
    reviewing = false;
    study.reset();
    ply = 0;
}
chess::Board Model::board() const {
    if (study)
        return study->position;
    if (reviewing)
        return replayBoard;
    if (state.game)
        return state.game->board;
    return chess::Board{};
}
std::string Model::lastMove() const {
    if (study && study->cursor)
        return study->line[study->cursor - 1];
    if (reviewing)
        return replayLast;
    return state.game ? state.game->last_move : "";
}
long long Model::remaining(bool white) const {
    if (!reviewing)
        return state.remaining_ms(white);
    auto key = white ? "white_time" : "black_time";
    if (ply == count() && !record.at("result").is_null())
        return record.at(key);
    if (!ply)
        return record.at("settings").value("minutes", 0) * 60000LL;
    return record.at("history")[ply - 1].at(key);
}
} // namespace arena
