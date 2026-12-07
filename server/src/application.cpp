#include "application.hpp"
#include <iostream>
#include <ctime>
#include <chrono>

application::application(std::uint16_t port) : tcp_serv(port), stockfish(2) {}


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
    auto pid = sessions.disconnect(id);

    if (!pid.has_value()) return;

    clear_rematch(*pid);

    matchmaking.leave_queue(*pid);

    const room *r = rooms.find_room_by_pid(*pid);

    if (r == nullptr) return;

    roomid rid = r->rid;

    rooms.leave_queue(*pid);

    if (!r->current_game.has_value()) rooms.set_ready(*pid, false);

    broadcast_room_state(rid);
}

void application::handle_tick() {
    stockfish.tick();
    
    process_daily_arena();

    auto expired = sessions.get_expired_sessions();

    for (const auto &s : expired) {
        if (!s.disconnected_at) continue;

        auto deadline = *s.disconnected_at + session_manager::reconnect_timeout;

        auto gid = games.disconnect_forfeit(s.pid, deadline);

        if (gid.has_value()) settle_game(*gid);
    }

    auto expired_games = games.check_timeout();

    for (gameid gid : expired_games) settle_game(gid);
    

    for (const auto &s : expired) {
        matchmaking.leave_queue(s.pid);
        rooms.clear_join_requests(s.pid);

        if (games.find_game_by_pid(s.pid).has_value()) continue;

        if (rooms.find_room_by_pid(s.pid) != nullptr) {
            auto rid = rooms.leave_room(s.pid);

            if (!rid.has_value()) continue;

            broadcast_room(*rid, {
                {"type", "player_left"},
                {"rid", *rid},
                {"pid", s.pid},
                {"username", s.username}
            });

            fill_online_seats(*rid);
            broadcast_room_state(*rid);
        }

        sessions.remove_session(s.pid);

    }

    process_matchmaking();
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

    clear_rematch(s.pid);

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
    else if (type == "transfer_owner") return handle_transfer_owner(s, request);
    else if (type == "change_game_settings") return handle_change_game_settings(s, request);
    else if (type == "assign_players") return handle_assign_players(s, request);
    else if (type == "take_seat") return handle_take_seat(s);
    else if (type == "leave_seat") return handle_leave_seat(s);
    else if (type == "join_queue") return handle_join_queue(s);
    else if (type == "leave_queue") return handle_leave_queue(s);
    else if (type == "set_ready") return handle_set_ready(s, request);
    else if (type == "get_game_state") return handle_get_game_state(s, request);
    else if (type == "get_game_history") return handle_get_game_history(s, request);
    else if (type == "make_move") return handle_make_move(s, request);
    else if (type == "resign") return handle_resign(s, request);
    else if (type == "offer_draw") return handle_offer_draw(s, request);
    else if (type == "respond_draw") return handle_respond_draw(s, request);
    else if (type == "claim_draw") return handle_claim_draw(s, request);
    else if (type == "join_matchmaking") return handle_join_matchmaking(s, request);
    else if (type == "leave_matchmaking") return handle_leave_matchmaking(s);
    else if (type == "room_chat") return handle_room_chat(s, request);
    else if (type == "get_matchmaking_state") return handle_get_matchmaking_state(s);
    else if (type == "request_rematch") return handle_request_rematch(s, request);
    else if (type == "respond_rematch") return handle_respond_rematch(s, request);
    
    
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

    clear_rematch(s.pid);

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

    clear_rematch(s.pid);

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

    fill_online_seats(*rid);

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

    clear_rematch(pid);
    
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

json application::handle_transfer_owner(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "transfer_owner"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "transfer_owner"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    const auto &pid_json = request.at("pid");

    if (!pid_json.is_number_unsigned()) {
        return {
            {"type", "transfer_owner"},
            {"success", false},
            {"error", "invalid_pid"}
        };
    }

    playerid pid = pid_json.get<playerid>();

    if (!rooms.transfer_owner(rid, pid)) {
        return {
            {"type", "transfer_owner"},
            {"success", false},
            {"error", "transfer_owner_failed"}
        };
    }

    broadcast_room(rid, {
        {"type", "owner_changed"},
        {"rid", rid},
        {"old_owner", s.pid},
        {"new_owner", pid}
    });

    broadcast_room_state(rid);

    return {
        {"type", "transfer_owner"},
        {"success", true},
        {"rid", rid},
        {"owner", pid}
    };
}

json application::handle_change_game_settings(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "change_game_settings"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "change_game_settings"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    const auto &minutes_json = request.at("minutes");

    if (!minutes_json.is_number_integer() ||
        (minutes_json != 1 &&
         minutes_json != 3 &&
         minutes_json != 5 &&
         minutes_json != 10)) {
        return {
            {"type", "change_game_settings"},
            {"success", false},
            {"error", "invalid_minutes"}
        };
    }

    game_settings settings{
        minutes_json.get<int>(),
        request.at("rated").get<bool>()
    };

    if (!rooms.change_game_settings(rid, settings)) {
        return {
            {"type", "change_game_settings"},
            {"success", false},
            {"error", "change_game_settings_failed"}
        };
    }

    broadcast_room_state(rid);

    return {
        {"type", "change_game_settings"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_assign_players(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "assign_players"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "assign_players"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    const auto &p1_json = request.at("p1");
    const auto &p2_json = request.at("p2");

    if (!p1_json.is_number_unsigned() ||
        !p2_json.is_number_unsigned()) {
        return {
            {"type", "assign_players"},
            {"success", false},
            {"error", "invalid_pid"}
        };
    }

    playerid p1 = p1_json.get<playerid>();
    playerid p2 = p2_json.get<playerid>();

    if (!rooms.assign_players(rid, p1, p2)) {
        return {
            {"type", "assign_players"},
            {"success", false},
            {"error", "assign_players_failed"}
        };
    }

    broadcast_room_state(rid);

    return {
        {"type", "assign_players"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_take_seat(const session &s) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "take_seat"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.take_seat(s.pid)) {
        return {
            {"type", "take_seat"},
            {"success", false},
            {"error", "take_seat_failed"}
        };
    }

    broadcast_room_state(rid);

    return {
        {"type", "take_seat"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_leave_seat(const session &s) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "leave_seat"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.leave_seat(s.pid)) {
        return {
            {"type", "leave_seat"},
            {"success", false},
            {"error", "leave_seat_failed"}
        };
    }

    fill_online_seats(rid);

    broadcast_room_state(rid);

    return {
        {"type", "leave_seat"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_join_queue(const session &s) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "join_queue"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.join_queue(s.pid)) {
        return {
            {"type", "join_queue"},
            {"success", false},
            {"error", "join_queue_failed"}
        };
    }

    fill_online_seats(rid);

    broadcast_room_state(rid);

    return {
        {"type", "join_queue"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_leave_queue(const session &s) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "leave_queue"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.leave_queue(s.pid)) {
        return {
            {"type", "leave_queue"},
            {"success", false},
            {"error", "leave_queue_failed"}
        };
    }

    broadcast_room_state(rid);

    return {
        {"type", "leave_queue"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_set_ready(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "set_ready"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    bool ready = request.at("ready").get<bool>();

    if (!rooms.set_ready(s.pid, ready)) {
        return {
            {"type", "set_ready"},
            {"success", false},
            {"error", "set_ready_failed"}
        };
    }

    broadcast_room_state(rid);

    if (ready) try_start_room_game(rid);

    return {
        {"type", "set_ready"},
        {"success", true},
        {"rid", rid}
    };
}

void application::try_start_room_game(roomid rid) {
    auto info = rooms.get_start_info(rid);

    if (!info.has_value()) return;

    auto s1 = sessions.get_session_by_pid(info->p1);
    auto s2 = sessions.get_session_by_pid(info->p2);

    if (!s1 || !s2) return;
    if (!s1->cid || !s2->cid) return;

    if (info->settings.rated) {
        if (!s1->uid || !s2->uid) return;
        if (*s1->uid == *s2->uid) return;

        if (!ratings.get_profile(*s1->uid) ||
            !ratings.get_profile(*s2->uid)) return;
    }

    auto gid = games.create_game(
        rid,
        info->p1,
        info->p2,
        info->settings
    );

    if (!gid.has_value()) return;

    if (!rooms.bind_game(rid, *gid)) {
        games.abort_game(*gid);
        games.remove_game(*gid);
        return;
    }

    broadcast_room(rid, {
        {"type", "game_started"},
        {"rid", rid},
        {"gid", *gid}
    });

    broadcast_room_state(rid);

    broadcast_game_state(*gid);
}

std::string application::game_outcome_to_string(game_outcome outcome) {
    switch (outcome) {
        case game_outcome::WHITE_WIN: return "white_win";
        case game_outcome::BLACK_WIN: return "black_win";
        case game_outcome::DRAW:      return "draw";
        case game_outcome::ABORTED:   return "aborted";
    }

    return "unknown";
}

std::string application::game_end_reason_to_string(game_end_reason reason) {
    switch (reason) {
        case game_end_reason::CHECKMATE:                return "checkmate";

        case game_end_reason::STALEMATE: return "stalemate";

        case game_end_reason::INSUFFICIENT_MATERIAL:  return "insufficient_material";

        case game_end_reason::THREEFOLD_REPETITION:   return "threefold_repetition";

        case game_end_reason::FIVEFOLD_REPETITION:    return "fivefold_repetition";

        case game_end_reason::FIFTY_MOVE_RULE:        return "fifty_move_rule";

        case game_end_reason::SEVENTY_FIVE_MOVE_RULE: return "seventy_five_move_rule";

        case game_end_reason::RESIGNATION:            return "resignation";

        case game_end_reason::TIMEOUT:                return "timeout";

        case game_end_reason::DRAW_AGREEMENT:         return "draw_agreement";

        case game_end_reason::DISCONNECT:             return "disconnect";

        case game_end_reason::ABORTED:                return "aborted";
    }

    return "unknown";
}

json application::serialize_game_state(const game_snapshot &snapshot) const {
    json training = nullptr;
    json result = nullptr;

    if (snapshot.training.has_value()) {
        const auto &t = *snapshot.training;

        training = {
            {"mode", t.mode == training_mode::CHALLENGE
                ? "challenge" : "assisted"},
            {"difficulty", t.difficulty}
        };
    }

    if (snapshot.result.has_value()) {
        const auto &r = *snapshot.result;

        result = {
            {"outcome", game_outcome_to_string(r.outcome)},
            {"reason", game_end_reason_to_string(r.reason)}
        };
    }

    return {
        {"type", "game_state"},

        {"gid", snapshot.gid},

        {"rid", snapshot.rid ? json(*snapshot.rid) : json(nullptr)},

        {"settings", {
            {"minutes", snapshot.settings.minutes},
            {"rated", snapshot.settings.rated}
        }},

        {"white", snapshot.white ? json(*snapshot.white) : json(nullptr)},

        {"black", snapshot.black ? json(*snapshot.black) : json(nullptr)},

        {"fen", snapshot.fen},
        {"white_turn", snapshot.white_turn},

        {"white_time", snapshot.white_time.count()},
        {"black_time", snapshot.black_time.count()},

        {"revision", snapshot.revision},

        {"training", training},

        {"draw_offer", snapshot.draw_offer ? json(*snapshot.draw_offer) : json(nullptr)},

        {"result", result}
    };
}

void application::broadcast_game(const game_snapshot &snapshot, const json &message) {
    if (snapshot.rid.has_value()) {
        broadcast_room(*snapshot.rid, message);
        return;
    }

    if (snapshot.white.has_value()) send_to_player(*snapshot.white, message);

    if (snapshot.black.has_value()) send_to_player(*snapshot.black, message);
    
}

void application::broadcast_game_state(gameid gid) {
    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot.has_value()) return;

    json message = serialize_game_state(*snapshot);

    broadcast_game(*snapshot, message);
}

bool application::can_access_game(playerid pid, const game_snapshot &snapshot) {
    if (snapshot.rid.has_value()) {
        const room *r = rooms.find_room_by_pid(pid);

        return r != nullptr && r->rid == *snapshot.rid;
    }

    return snapshot.white == pid || snapshot.black == pid;
}

json application::handle_get_game_state(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "get_game_state"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "get_game_state"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    json response = serialize_game_state(*snapshot);

    response["type"] = "get_game_state";
    response["success"] = true;

    return response;
}

json application::handle_get_game_history(
    const session &s,
    const json &request
) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "get_game_history"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "get_game_history"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    auto history = games.get_game_history(gid);

    if (!history.has_value()) {
        return {
            {"type", "get_game_history"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    json moves = json::array();

    for (const auto &record : *history) {
        moves.push_back({
            {"uci", chess::uci::moveToUci(record.move)},
            {"white_time", record.white_time.count()},
            {"black_time", record.black_time.count()}
        });
    }

    return {
        {"type", "get_game_history"},
        {"success", true},
        {"gid", gid},
        {"revision", snapshot->revision},
        {"ply", history->size()},
        {"history", moves}
    };
}

std::string application::move_result_to_string(move_result result) {
    switch (result) {
        case move_result::SUCCESS:         return "success";

        case move_result::GAME_NOT_FOUND:  return "game_not_found";

        case move_result::STALE_POSITION:  return "stale_position";

        case move_result::NOT_YOUR_TURN:   return "not_your_turn";

        case move_result::ILLEGAL_MOVE:    return "illegal_move";

        case move_result::TIMEOUT:         return "timeout";

        case move_result::GAME_FINISHED:   return "game_finished";
    }

    return "unknown";
}

json application::handle_make_move(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");
    const auto &revision_json = request.at("revision");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "make_move"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    if (!revision_json.is_number_unsigned()) {
        return {
            {"type", "make_move"},
            {"success", false},
            {"error", "invalid_revision"}
        };
    }

    gameid gid = gid_json.get<gameid>();
    uint64_t revision = revision_json.get<uint64_t>();
    std::string uci = request.at("uci").get<std::string>();

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "make_move"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    move_result result = games.make_move(
        gid,
        s.pid,
        revision,
        uci
    );

    if (result != move_result::SUCCESS) {

        if (result == move_result::TIMEOUT) settle_game(gid);
        

        return {
            {"type", "make_move"},
            {"success", false},
            {"error", move_result_to_string(result)}
        };
    }

    snapshot = games.get_game_snapshot(gid);

    broadcast_game(*snapshot, {
        {"type", "move_made"},
        {"gid", gid},
        {"pid", s.pid},
        {"uci", uci},
        {"revision", snapshot->revision},
        {"white_time", snapshot->white_time.count()},
        {"black_time", snapshot->black_time.count()}
    });

    if (snapshot->result.has_value()) settle_game(gid);
    else broadcast_game_state(gid);

    return {
        {"type", "make_move"},
        {"success", true},
        {"gid", gid},
        {"revision", snapshot->revision}
    };
}

json application::handle_resign(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "resign"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "resign"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    if (!games.resign(gid, s.pid)) {
        return {
            {"type", "resign"},
            {"success", false},
            {"error", "resign_failed"}
        };
    }

    settle_game(gid);

    return {
        {"type", "resign"},
        {"success", true},
        {"gid", gid}
    };
}

json application::handle_offer_draw(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "offer_draw"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "offer_draw"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    if (!games.offer_draw(gid, s.pid)) {
        return {
            {"type", "offer_draw"},
            {"success", false},
            {"error", "offer_draw_failed"}
        };
    }

    broadcast_game_state(gid);

    return {
        {"type", "offer_draw"},
        {"success", true},
        {"gid", gid}
    };
}

json application::handle_respond_draw(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "respond_draw"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();
    bool accept = request.at("accept").get<bool>();

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "respond_draw"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    if (!games.respond_draw(gid, s.pid, accept)) {
        return {
            {"type", "respond_draw"},
            {"success", false},
            {"error", "respond_draw_failed"}
        };
    }

    snapshot = games.get_game_snapshot(gid);

    if (snapshot->result.has_value()) settle_game(gid);
    else broadcast_game_state(gid);

    return {
        {"type", "respond_draw"},
        {"success", true},
        {"gid", gid}
    };
}

json application::handle_claim_draw(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");
    const auto &revision_json = request.at("revision");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "claim_draw"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    if (!revision_json.is_number_unsigned()) {
        return {
            {"type", "claim_draw"},
            {"success", false},
            {"error", "invalid_revision"}
        };
    }

    gameid gid = gid_json.get<gameid>();
    uint64_t revision = revision_json.get<uint64_t>();

    std::optional<std::string> uci = std::nullopt;

    if (request.contains("uci") &&
        !request.at("uci").is_null()) {
        uci = request.at("uci").get<std::string>();
    }

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !can_access_game(s.pid, *snapshot)) {
        return {
            {"type", "claim_draw"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    if (!games.claim_draw(gid, s.pid, revision, uci)) {
        return {
            {"type", "claim_draw"},
            {"success", false},
            {"error", "claim_draw_failed"}
        };
    }

    settle_game(gid);

    return {
        {"type", "claim_draw"},
        {"success", true},
        {"gid", gid}
    };
}

void application::settle_game(gameid gid) {
    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !snapshot->result.has_value()) return;

    const auto &result = *snapshot->result;

    std::optional<playerid> winner = std::nullopt;

    if (result.outcome == game_outcome::WHITE_WIN) winner = snapshot->white;
    else if (result.outcome == game_outcome::BLACK_WIN) winner = snapshot->black;

    bool aborted = result.outcome == game_outcome::ABORTED;

    auto history = games.get_game_history(gid);

    if (!history) return;

    if (snapshot->rid.has_value()) {
        if (!rooms.finish_game(*snapshot->rid, gid, winner, aborted)) {
            std::cerr << "Room settlement failed: " << gid << '\n';
            return;
        }
    }

    std::optional<rating_result> rating = std::nullopt;

    if (snapshot->settings.rated && !aborted && !snapshot->training && snapshot->white && snapshot->black) {

        auto white = sessions.get_session_by_pid(*snapshot->white);

        auto black = sessions.get_session_by_pid(*snapshot->black);

        if (white && black && white->uid && black->uid) {
            rating = ratings.settle_rating(
                *white->uid,
                *black->uid,
                snapshot->settings.minutes,
                result.outcome
            );
        }
    }

    json message = serialize_game_state(*snapshot);

    message["type"] = "game_finished";
    message["rating"] = nullptr;

    if (rating.has_value()) {
        message["rating"] = {
            {"white", {
                {"old_rating", rating->white.old_rating},
                {"new_rating", rating->white.new_rating}
            }},
            {"black", {
                {"old_rating", rating->black.old_rating},
                {"new_rating", rating->black.new_rating}
            }}
        };
    }

    json moves = json::array();

    for (const auto &record : *history) {
        moves.push_back({
            {"uci", chess::uci::moveToUci(record.move)},
            {"white_time", record.white_time.count()},
            {"black_time", record.black_time.count()}
        });
    }

    message["history"] = std::move(moves);
    message["ply"] = history->size();

    // TODO: submit completed game record to DB Worker

    broadcast_game(*snapshot, serialize_game_state(*snapshot));

    broadcast_game(*snapshot, message);

    games.remove_game(gid);
    if (!snapshot->rid && !snapshot->training && !aborted &&
        snapshot->white && snapshot->black) {

        rematch_state r{
            *snapshot->white,
            *snapshot->black,
            snapshot->settings
        };

        clear_rematch(r.p1);
        clear_rematch(r.p2);

        if (can_rematch(r)) rematches.emplace(gid, r);
    }

    if (snapshot->rid.has_value()) {
        roomid rid = *snapshot->rid;
    
        fill_online_seats(rid);
        broadcast_room_state(rid);
    }
}

void application::fill_online_seats(roomid rid) {
    auto snapshot = rooms.get_room_snapshot(rid);

    if (!snapshot) return;

    if (snapshot->current_game.has_value()) return;

    for (playerid pid : snapshot->waiting_queue) {
        auto s = sessions.get_session_by_pid(pid);

        if (!s || !s->cid.has_value()) rooms.leave_queue(pid);
    }

    rooms.fill_seats(rid);
}

json application::handle_join_matchmaking(const session &s, const json &request) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "join_matchmaking"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    std::string mode = request.at("mode").get<std::string>();

    matchmaking_type type;

    if (mode == "random") type = matchmaking_type::RANDOM;
    else if (mode == "rated") type = matchmaking_type::RATED;
    else {
        return {
            {"type", "join_matchmaking"},
            {"success", false},
            {"error", "invalid_matchmaking_type"}
        };
    }

    const auto &minutes_json = request.at("minutes");

    if (!minutes_json.is_number_integer() ||
        (minutes_json != 1 &&
         minutes_json != 3 &&
         minutes_json != 5 &&
         minutes_json != 10)) {
        return {
            {"type", "join_matchmaking"},
            {"success", false},
            {"error", "invalid_minutes"}
        };
    }

    int minutes = minutes_json.get<int>();

    std::optional<int> rating = std::nullopt;

    if (type == matchmaking_type::RATED) {
        if (!s.uid.has_value()) {
            return {
                {"type", "join_matchmaking"},
                {"success", false},
                {"error", "registered_account_required"}
            };
        }

        auto category = ratings.get_category(minutes);

        auto record = category? ratings.get_rating(*s.uid, *category) : std::nullopt;

        if (!record.has_value()) {
            return {
                {"type", "join_matchmaking"},
                {"success", false},
                {"error", "rating_not_available"}
            };
        }

        rating = record->rating;
    }

    if (!matchmaking.join_queue(s.pid, type, minutes, rating)) {
        return {
            {"type", "join_matchmaking"},
            {"success", false},
            {"error", "join_matchmaking_failed"}
        };
    }

    clear_rematch(s.pid);

    rooms.clear_join_requests(s.pid);

    return {
        {"type", "join_matchmaking"},
        {"success", true},
        {"mode", mode},
        {"minutes", minutes}
    };
}

json application::handle_leave_matchmaking(const session &s) {
    if (!matchmaking.leave_queue(s.pid)) {
        return {
            {"type", "leave_matchmaking"},
            {"success", false},
            {"error", "leave_matchmaking_failed"}
        };
    }

    return {
        {"type", "leave_matchmaking"},
        {"success", true}
    };
}

void application::process_matchmaking() {
    auto matches = matchmaking.match_players();

    for (const auto &match : matches) {
        auto s1 = sessions.get_session_by_pid(match.p1);
        auto s2 = sessions.get_session_by_pid(match.p2);

        if (!s1 || !s2 ||
            !s1->cid || !s2->cid ||
            !is_in_lobby(match.p1) ||
            !is_in_lobby(match.p2)) {

            json message = {
                {"type", "matchmaking_failed"},
                {"error", "player_unavailable"}
            };

            send_to_player(match.p1, message);
            send_to_player(match.p2, message);

            continue;
        }

        auto gid = games.create_game(
            std::nullopt,
            match.p1,
            match.p2,
            match.settings
        );

        if (!gid.has_value()) {
            json message = {
                {"type", "matchmaking_failed"},
                {"error", "game_creation_failed"}
            };

            send_to_player(match.p1, message);
            send_to_player(match.p2, message);

            continue;
        }

        json message = {
            {"type", "game_started"},
            {"rid", nullptr},
            {"gid", *gid}
        };

        send_to_player(match.p1, message);
        send_to_player(match.p2, message);

        broadcast_game_state(*gid);
    }
}

json application::handle_room_chat(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "room_chat"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    std::string message = request.at("message").get<std::string>();

    if (message.empty() || message.size() > 1024) {
        return {
            {"type", "room_chat"},
            {"success", false},
            {"error", "invalid_message"}
        };
    }

    roomid rid = r->rid;

    broadcast_room(rid, {
        {"type", "chat_message"},
        {"rid", rid},
        {"pid", s.pid},
        {"username", s.username},
        {"message", message}
    });

    return {
        {"type", "room_chat"},
        {"success", true}
    };
}

json application::handle_get_matchmaking_state(const session &s) {
    auto request = matchmaking.get_request(s.pid);

    if (!request.has_value()) {
        return {
            {"type", "get_matchmaking_state"},
            {"success", true},
            {"queued", false}
        };
    }

    return {
        {"type", "get_matchmaking_state"},
        {"success", true},
        {"queued", true},
        {"mode", request->type == matchmaking_type::RANDOM? "random" : "rated"},
        {"minutes", request->minutes}
    };
}

std::string application::get_arena_date() {
    auto now = std::chrono::system_clock::now() + std::chrono::hours(8);

    std::time_t t = std::chrono::system_clock::to_time_t(now);

    std::tm tm{};

    if (gmtime_r(&t, &tm) == nullptr) return "";

    char date[11];

    if (std::strftime(date, sizeof(date), "%Y-%m-%d", &tm) == 0) return "";

    return date;
}

void application::process_daily_arena() {
    std::string today = get_arena_date();

    if (today.empty()) return;

    if (last_arena_date.empty()) {
        last_arena_date = today;
        return;
    }

    if (today <= last_arena_date) return;

    std::string settled_date = last_arena_date;

    auto results = rooms.daily_arena_settlement();

    last_arena_date = today;

    for (const auto &result : results) {
        broadcast_room(result.rid, {
            {"type", "daily_arena_result"},
            {"rid", result.rid},
            {"date", settled_date},
            {"champion", result.champion},
            {"highest_streak", result.highest_streak}
        });

        // TODO: Persist daily arena result if needed
    }

    for (const auto &r : rooms.list_rooms()) {
        if (r.mode == room_mode::ARENA) broadcast_room_state(r.rid);
    }
}

bool application::can_rematch(const rematch_state &r) {
    auto s1 = sessions.get_session_by_pid(r.p1);
    auto s2 = sessions.get_session_by_pid(r.p2);

    if (!s1 || !s2) return false;

    if (!s1->cid || !s2->cid) return false;

    if (!is_in_lobby(r.p1) || !is_in_lobby(r.p2)) return false;

    if (r.settings.rated) {
        if (!s1->uid || !s2->uid) return false;

        if (*s1->uid == *s2->uid) return false;

        if (!ratings.get_profile(*s1->uid) ||
            !ratings.get_profile(*s2->uid))
            return false;
    }

    return true;
}

void application::clear_rematch(playerid pid) {
    for (auto it = rematches.begin(); it != rematches.end();) {

        const auto &r = it->second;

        if (r.p1 != pid && r.p2 != pid) {
            it++;
            continue;
        }

        playerid opponent = r.p1 == pid ? r.p2 : r.p1;

        if (r.offered_by.has_value()) {
            send_to_player(opponent, {
                {"type", "rematch_cancelled"},
                {"gid", it->first}
            });
        }

        it = rematches.erase(it);
    }
}

json application::handle_request_rematch(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "request_rematch"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    auto it = rematches.find(gid);

    if (it == rematches.end() ||
        (it->second.p1 != s.pid &&
         it->second.p2 != s.pid)) {

        return {
            {"type", "request_rematch"},
            {"success", false},
            {"error", "rematch_not_available"}
        };
    }

    auto &r = it->second;

    if (!can_rematch(r)) {
        return {
            {"type", "request_rematch"},
            {"success", false},
            {"error", "player_unavailable"}
        };
    }

    if (r.offered_by.has_value()) {
        return {
            {"type", "request_rematch"},
            {"success", false},
            {"error", "rematch_already_requested"}
        };
    }

    r.offered_by = s.pid;

    playerid opponent = r.p1 == s.pid ? r.p2 : r.p1;

    send_to_player(opponent, {
        {"type", "rematch_request"},
        {"gid", gid},
        {"pid", s.pid},
        {"username", s.username}
    });

    return {
        {"type", "request_rematch"},
        {"success", true},
        {"gid", gid}
    };
}

json application::handle_respond_rematch(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "respond_rematch"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    gameid gid = gid_json.get<gameid>();
    bool accept = request.at("accept").get<bool>();

    auto it = rematches.find(gid);

    if (it == rematches.end() ||
        (it->second.p1 != s.pid && it->second.p2 != s.pid) ||
        !it->second.offered_by || it->second.offered_by == s.pid) {

        return {
            {"type", "respond_rematch"},
            {"success", false},
            {"error", "rematch_not_available"}
        };
    }

    auto r = it->second;

    playerid requester = *r.offered_by;

    if (!accept) {
        rematches.erase(it);

        send_to_player(requester, {
            {"type", "rematch_rejected"},
            {"gid", gid}
        });

        return {
            {"type", "respond_rematch"},
            {"success", true},
            {"gid", gid}
        };
    }

    if (!can_rematch(r)) {
        clear_rematch(s.pid);

        return {
            {"type", "respond_rematch"},
            {"success", false},
            {"error", "player_unavailable"}
        };
    }

    auto new_gid = games.create_game(
        std::nullopt,
        r.p1,
        r.p2,
        r.settings
    );

    if (!new_gid.has_value()) {
        clear_rematch(s.pid);

        return {
            {"type", "respond_rematch"},
            {"success", false},
            {"error", "game_creation_failed"}
        };
    }

    rematches.erase(it);

    rooms.clear_join_requests(r.p1);
    rooms.clear_join_requests(r.p2);

    json message = {
        {"type", "game_started"},
        {"rid", nullptr},
        {"gid", *new_gid}
    };

    send_to_player(r.p1, message);
    send_to_player(r.p2, message);

    broadcast_game_state(*new_gid);

    return {
        {"type", "respond_rematch"},
        {"success", true},
        {"gid", gid},
        {"new_gid", *new_gid}
    };
}

void application::prepare_extra_fdsets(fd_set &rset, fd_set &wset, int &maxfdp1) {
    stockfish.prepare_fdsets(rset, wset, maxfdp1);
}

void application::process_extra_events(const fd_set &rset, const fd_set &wset) {
    stockfish.process_events(rset, wset);
}