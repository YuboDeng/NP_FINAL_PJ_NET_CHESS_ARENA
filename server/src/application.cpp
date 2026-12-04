#include "application.hpp"

application::application(std::uint16_t port) : tcp_serv(port) {}


void application::handle_msg(connid id, const std::string &msg) {
    json response;

    try {
        json request = protocol::parse_msg(msg);
        std::string type = request.at("type").get<std::string>();

        if (type == "guest_login") response = handle_guest_login(id, request);
        else {
            // req authenciation
            auto s = sessions.get_session_by_cid(id);

            if (!s.has_value()) {
                response = {
                    {"type", type},
                    {"success", false},
                    {"error", "not_logged_in"}
                };
            }

            else response = handle_authenticated(*s, type, request);
        }
    }
    catch (const json::exception &) {
        response = {
            {"type", "error"},
            {"success", false},
            {"error", "invalid_request"}
        };
    }

    prepare_msg(id, protocol::format_msg(response));
}


void application::handle_disconnect(connid id) {
    sessions.disconnect(id);
}

void application::handle_tick() {
    auto expired = sessions.get_expired_sessions();

    for (const auto &s : expired) {
        // cross-manager cleanup
        rooms.clear_join_requests(s.pid);

        sessions.remove_session(s.pid);
    }
}

json application::handle_guest_login(connid id, const json &request) {
    std::string username = request.at("username").get<std::string>();

    auto pid = sessions.guest_login(id, username);

    if (pid.has_value()) {
        return {
            {"type", "guest_login"},
            {"success", true},
            {"pid", pid.value()}
        };
    }
    else {
        return {
            {"type", "guest_login"},
            {"success", false},
            {"error", "guest_login_failed"}
        };
    }
}

json application::handle_logout(const session &s) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "logout"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    if (!sessions.remove_session(s.pid)) {
        return {
            {"type", "logout"},
            {"success", false},
            {"error", "logout_failed"}
        };
    }

    rooms.clear_join_requests(s.pid);

    return {
        {"type", "logout"},
        {"success", true}
    };
}

bool application::is_in_lobby(playerid pid) {
    if (rooms.find_room_by_pid(pid) != nullptr) return false;

    if (games.find_game_by_pid(pid).has_value()) return false;

    if (matchmaking.get_request(pid).has_value()) return false;

    return true;
}

bool application::send_to_player(playerid pid,const json &message) {
    auto s = sessions.get_session_by_pid(pid);

    if (!s.has_value()) return false;

    if (!s->cid.has_value()) return false;

    return prepare_msg(*s->cid, protocol::format_msg(message));
}

void application::broadcast_room(roomid rid, const json &message) {
    auto snapshot = rooms.get_room_snapshot(rid);

    if (!snapshot.has_value()) return;

    for (playerid pid : snapshot->members) send_to_player(pid, message);
}

json application::handle_authenticated(
    const session &s,
    const std::string &type,
    const json &request
) {
    if (type == "logout") return handle_logout(s);
    else if (type == "create_room") return handle_create_room(s, request);
    else if (type == "list_rooms") return handle_list_rooms();
    else if (type == "join_room") return handle_join_room(s, request);
    else if (type == "leave_room") return handle_leave_room(s);
    else if (type == "get_room_state") return handle_get_room_state(s);
    else if (type == "request_join_room") return handle_request_join_room(s, request);
    else if (type == "approve_join_request") return handle_approve_join_request(s, request);
    else if (type == "reject_join_request") return handle_reject_join_request(s, request);
    else if (type == "cancel_join_request") return handle_cancel_join_request(s, request);
    else if (type == "get_pending_requests") return handle_get_pending_requests(s);

    return {
        {"type", "error"},
        {"success", false},
        {"error", "unknown_request"}
    };
}

json application::handle_create_room(const session &s, const json &request) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "create_room"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    std::string name = request.at("name").get<std::string>();
    bool is_private = request.at("is_private").get<bool>();

    std::string mode_str = request.at("mode").get<std::string>();

    room_mode mode;

    if (mode_str == "casual") mode = room_mode::CASUAL;
    else if (mode_str == "manual") mode = room_mode::MANUAL;
    else if (mode_str == "arena") mode = room_mode::ARENA;
    else if (mode_str == "rotation") mode = room_mode::ROTATION;
    else {
        return {
            {"type", "create_room"},
            {"success", false},
            {"error", "invalid_room_mode"}
        };
    }

    const auto &minutes = request.at("minutes");

    if (!minutes.is_number_integer() ||
        (minutes != 1 && minutes != 3 &&
         minutes != 5 && minutes != 10)) {
        return {
            {"type", "create_room"},
            {"success", false},
            {"error", "invalid_minutes"}
        };
    }

    game_settings settings{
        minutes.get<int>(),
        request.at("rated").get<bool>()
    };

    auto rid = rooms.create_room( s.pid, name, is_private, mode, settings);

    if (!rid.has_value()) {
        return {
            {"type", "create_room"},
            {"success", false},
            {"error", "create_room_failed"}
        };
    }

    broadcast_room_state(*rid);
    
    return {
        {"type", "create_room"},
        {"success", true},
        {"rid", *rid}
    };
}

json application::handle_list_rooms() {
    auto room_list = rooms.list_rooms();

    json result = json::array();

    for (const auto &r : room_list) {
        result.push_back({
            {"rid", r.rid},
            {"owner", r.owner},
            {"name", r.name},
            {"is_private", r.is_private},
            {"mode", room_mode_to_string(r.mode)},
            {"member_count", r.member_count},
            {"player_count", r.player_count}
        });
    }

    return {
        {"type", "list_rooms"},
        {"success", true},
        {"rooms", result}
    };
}

json application::handle_join_room(const session &s, const json &request) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "join_room"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    const auto &rid_json = request.at("rid");

    if (!rid_json.is_number_unsigned()) {
        return {
            {"type", "join_room"},
            {"success", false},
            {"error", "invalid_rid"}
        };
    }

    roomid rid = rid_json.get<roomid>();

    if (!rooms.join_room(s.pid, rid)) {
        return {
            {"type", "join_room"},
            {"success", false},
            {"error", "join_room_failed"}
        };
    }

    broadcast_room(rid, {
        {"type", "player_joined"},
        {"rid", rid},
        {"pid", s.pid},
        {"username", s.username}
    });

    broadcast_room_state(rid);

    return {
        {"type", "join_room"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_leave_room(const session &s) {
    auto rid = rooms.leave_room(s.pid);

    if (!rid.has_value()) {
        return {
            {"type", "leave_room"},
            {"success", false},
            {"error", "leave_room_failed"}
        };
    }

    broadcast_room(*rid, {
        {"type", "player_left"},
        {"rid", *rid},
        {"pid", s.pid},
        {"username", s.username}
    });

    broadcast_room_state(*rid);

    return {
        {"type", "leave_room"},
        {"success", true},
        {"rid", *rid}
    };
}

std::string application::room_mode_to_string(room_mode mode) {
    switch (mode) {
        case room_mode::CASUAL:   return "casual";
        case room_mode::MANUAL:   return "manual";
        case room_mode::ARENA:    return "arena";
        case room_mode::ROTATION: return "rotation";
    }

    return "unknown";
}

json application::serialize_room_state(const room_snapshot &snapshot) const {
    const auto &info = snapshot.info;

    json members = json::array();
    json players = json::array();
    json arena = nullptr;

    for (playerid pid : snapshot.members) {
        auto s = sessions.get_session_by_pid(pid);

        members.push_back({
            {"pid", pid},
            {"username", s ? s->username : ""},
            {"online", s && s->cid.has_value()}
        });
    }

    for (const auto &[pid, ready] : snapshot.players) {
        players.push_back({
            {"pid", pid},
            {"ready", ready}
        });
    }

    if (snapshot.arena.has_value()) {
        const auto &a = *snapshot.arena;

        arena = {
            {"champion", a.champion
                ? json(*a.champion) : json(nullptr)},

            {"win_streak", a.win_streak},
            {"daily_streak", a.daily_streak},
            {"daily_highest_streak", a.daily_highest_streak},

            {"daily_champion", a.daily_champion
                ? json(*a.daily_champion) : json(nullptr)},

            {"highest_win_streak", a.highest_win_streak},

            {"record_holder", a.record_holder
                ? json(*a.record_holder) : json(nullptr)},

            {"total_defenses", a.total_defenses}
        };
    }

    return {
        {"type", "room_state"},
        {"rid", info.rid},
        {"owner", info.owner},
        {"name", info.name},
        {"is_private", info.is_private},
        {"mode", room_mode_to_string(info.mode)},

        {"settings", {
            {"minutes", snapshot.settings.minutes},
            {"rated", snapshot.settings.rated}
        }},

        {"members", members},
        {"players", players},
        {"waiting_queue", snapshot.waiting_queue},

        {"current_game", snapshot.current_game
            ? json(*snapshot.current_game) : json(nullptr)},

        {"arena", arena}
    };
}

json application::handle_get_room_state(const session &s) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "get_room_state"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    auto snapshot = rooms.get_room_snapshot(r->rid);

    if (!snapshot.has_value()) {
        return {
            {"type", "get_room_state"},
            {"success", false},
            {"error", "room_not_found"}
        };
    }

    json response = serialize_room_state(*snapshot);

    response["type"] = "get_room_state";
    response["success"] = true;

    return response;
}

void application::broadcast_room_state(roomid rid) {
    auto snapshot = rooms.get_room_snapshot(rid);

    if (!snapshot.has_value()) return;

    json message = serialize_room_state(*snapshot);

    for (playerid pid : snapshot->members) send_to_player(pid, message);
}

json application::handle_request_join_room(const session &s,const json &request) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "request_join_room"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    const auto &rid_json = request.at("rid");

    if (!rid_json.is_number_unsigned()) {
        return {
            {"type", "request_join_room"},
            {"success", false},
            {"error", "invalid_rid"}
        };
    }

    roomid rid = rid_json.get<roomid>();

    if (!rooms.request_join_room(s.pid, rid)) {
        return {
            {"type", "request_join_room"},
            {"success", false},
            {"error", "request_join_room_failed"}
        };
    }

    auto snapshot = rooms.get_room_snapshot(rid);

    if (snapshot.has_value()) {
        send_to_player(snapshot->info.owner, {
            {"type", "join_request"},
            {"rid", rid},
            {"pid", s.pid},
            {"username", s.username}
        });
    }

    return {
        {"type", "request_join_room"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_approve_join_request(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "approve_join_request"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "approve_join_request"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    const auto &pid_json = request.at("pid");

    if (!pid_json.is_number_unsigned()) {
        return {
            {"type", "approve_join_request"},
            {"success", false},
            {"error", "invalid_pid"}
        };
    }

    playerid pid = pid_json.get<playerid>();

    auto applicant = sessions.get_session_by_pid(pid);

    if (!applicant || !applicant->cid.has_value()) {
        return {
            {"type", "approve_join_request"},
            {"success", false},
            {"error", "applicant_offline"}
        };
    }

    if (!is_in_lobby(pid)) {
        return {
            {"type", "approve_join_request"},
            {"success", false},
            {"error", "applicant_busy"}
        };
    }

    if (!rooms.approve_join_request(rid, pid)) {
        return {
            {"type", "approve_join_request"},
            {"success", false},
            {"error", "approve_join_request_failed"}
        };
    }

    send_to_player(pid, {
        {"type", "join_request_approved"},
        {"rid", rid}
    });

    broadcast_room(rid, {
        {"type", "player_joined"},
        {"rid", rid},
        {"pid", pid},
        {"username", applicant->username}
    });

    broadcast_room_state(rid);

    return {
        {"type", "approve_join_request"},
        {"success", true},
        {"rid", rid},
        {"pid", pid}
    };
}

json application::handle_reject_join_request(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "reject_join_request"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "reject_join_request"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    const auto &pid_json = request.at("pid");

    if (!pid_json.is_number_unsigned()) {
        return {
            {"type", "reject_join_request"},
            {"success", false},
            {"error", "invalid_pid"}
        };
    }

    playerid pid = pid_json.get<playerid>();

    if (!rooms.remove_join_request(rid, pid)) {
        return {
            {"type", "reject_join_request"},
            {"success", false},
            {"error", "reject_join_request_failed"}
        };
    }

    send_to_player(pid, {
        {"type", "join_request_rejected"},
        {"rid", rid}
    });

    return {
        {"type", "reject_join_request"},
        {"success", true},
        {"rid", rid},
        {"pid", pid}
    };
}

json application::handle_cancel_join_request(const session &s, const json &request) {
    const auto &rid_json = request.at("rid");

    if (!rid_json.is_number_unsigned()) {
        return {
            {"type", "cancel_join_request"},
            {"success", false},
            {"error", "invalid_rid"}
        };
    }

    roomid rid = rid_json.get<roomid>();

    if (!rooms.remove_join_request(rid, s.pid)) {
        return {
            {"type", "cancel_join_request"},
            {"success", false},
            {"error", "cancel_join_request_failed"}
        };
    }

    auto snapshot = rooms.get_room_snapshot(rid);

    if (snapshot.has_value()) {
        send_to_player(snapshot->info.owner, {
            {"type", "join_request_cancelled"},
            {"rid", rid},
            {"pid", s.pid}
        });
    }

    return {
        {"type", "cancel_join_request"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_get_pending_requests(const session &s) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "get_pending_requests"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "get_pending_requests"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    auto pending = rooms.get_pending_requests(rid);

    if (!pending.has_value()) {
        return {
            {"type", "get_pending_requests"},
            {"success", false},
            {"error", "get_pending_requests_failed"}
        };
    }

    json result = json::array();

    for (playerid pid : *pending) {
        auto applicant = sessions.get_session_by_pid(pid);

        result.push_back({
            {"pid", pid},
            {"username", applicant ? applicant->username : ""},
            {"online", applicant && applicant->cid.has_value()}
        });
    }

    return {
        {"type", "get_pending_requests"},
        {"success", true},
        {"rid", rid},
        {"requests", result}
    };
}