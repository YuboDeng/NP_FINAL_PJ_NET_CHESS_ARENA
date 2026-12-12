#include "application.hpp"
#include <iostream>
#include <ctime>
#include <chrono>

void application::handle_msg(connid id, const std::string &msg) {
    json response;

    try {
        json request = protocol::parse_msg(msg);
        std::string type = request.at("type").get<std::string>();
        
        if (type == "ping") {
            response = {
                {"type", "pong"},
                {"success", true}
            };
        }
        else if (awaiting_db.count(id) && (type=="guest_login" || type=="resume")) {
            response={{"type",type},{"success",false},{"error","request_pending"}};
        }
        else if (type=="login" || type=="register" || type=="get_profile" ||
                 type=="get_history" || type=="get_record" || type=="get_leaderboard" ||
                 type=="analyze_record" || type=="get_session_state" || type=="retry_storage") {
            response=database_request(id,type,request);
            if (response.is_null()) return; // ACK follows asynchronously
        }
        else if (type == "guest_login") response = handle_guest_login(id, request);
        else if (type == "resume") response = handle_resume(id, request);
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
    if (response.value("success", false)) mark_activity(id);

    prepare_msg(id, protocol::format_msg(response));
}


void application::handle_disconnect(connid id) {
    awaiting_db.erase(id);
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
    pump_storage();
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

    process_stockfish_results();
}

json application::handle_guest_login(connid id, const json &request) {
    std::string username = request.at("username").get<std::string>();

    auto pid = sessions.guest_login(id, username);

    if (pid.has_value()) {
        auto s = sessions.get_session_by_pid(*pid);
    
        return {
            {"type", "guest_login"},
            {"success", true},
            {"pid", *pid},
            {"resume_token", s->resume_token}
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
    if (pending_games.size() >= 128 && (type=="join_matchmaking" || type=="request_rematch" ||
        type=="respond_rematch" || type=="create_training_game" ||
        (type=="set_ready" && request.value("ready",false))))
        return {{"type",type},{"success",false},{"error","storage_backlog"}};
    if (type == "logout") return handle_logout(s);
    else if (type == "create_room") return handle_create_room(s, request);
    else if (type == "list_rooms") return handle_list_rooms();
    else if (type == "list_players") return handle_list_players();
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
    else if (type == "change_room_mode") return handle_change_room_mode(s, request);
    else if (type == "assign_players") return handle_assign_players(s, request);
    else if (type == "take_seat") return handle_take_seat(s);
    else if (type == "leave_seat") return handle_leave_seat(s);
    else if (type == "join_queue") return handle_join_queue(s);
    else if (type == "leave_queue") return handle_leave_queue(s);
    else if (type == "set_ready") return handle_set_ready(s, request);
    else if (type == "get_game_state") return handle_get_game_state(s, request);
    else if (type == "get_game_history") return handle_get_game_history(s, request);
    else if (type == "make_move") return handle_make_move(s, request);
    else if (type == "undo_move") return handle_undo_move(s, request);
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
    else if (type == "request_hint") return handle_request_hint(s, request);
    else if (type == "create_training_game") return handle_create_training_game(s, request);
    else if (type == "request_evaluation") return handle_request_evaluation(s, request);
    else if (type == "request_post_game_analysis") return handle_request_post_game_analysis(s, request);
    else if (type == "cancel_post_game_analysis") return handle_cancel_post_game_analysis(s, request);
    else if (type == "cancel_assistance") return handle_cancel_assistance(s, request);
    else if (type == "spectate_player") return handle_spectate_player(s, request);
    
    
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
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "leave_room"},
            {"success", false},
            {"error", "leave_room_failed"}
        };
    }

    if (r->current_game.has_value() && r->players.count(s.pid)) {

        gameid gid = *r->current_game;

        if (!games.resign(gid, s.pid)) {
            return {
                {"type", "leave_room"},
                {"success", false},
                {"error", "leave_room_failed"}
            };
        }

        settle_game(gid, s.pid);

        if (games.get_game_snapshot(gid).has_value()) {
            return {
                {"type", "leave_room"},
                {"success", false},
                {"error", "leave_room_failed"}
            };
        }
    }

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

    if (r->current_game.has_value() &&
        r->players.count(s.pid)) {

        gameid gid = *r->current_game;

        if (!games.resign(gid, s.pid)) {
            return {
                {"type", "leave_seat"},
                {"success", false},
                {"error", "leave_seat_failed"}
            };
        }

        settle_game(gid, s.pid);

        if (games.get_game_snapshot(gid).has_value()) {
            return {
                {"type", "leave_seat"},
                {"success", false},
                {"error", "leave_seat_failed"}
            };
        }
    }
    else if (!rooms.leave_seat(s.pid)) {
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

    cancel_assistance_jobs(gid);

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
    else{
        broadcast_game_state(gid);

        try_submit_ai_move(gid);
    }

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

void application::settle_game(
    gameid gid,
    std::optional<playerid> departing_player
) {
    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !snapshot->result.has_value()) return;

    cancel_ai_job(gid);
    cancel_assistance_jobs(gid);

    const auto &result = *snapshot->result;

    std::optional<playerid> winner = std::nullopt;

    if (result.outcome == game_outcome::WHITE_WIN) winner = snapshot->white;
    else if (result.outcome == game_outcome::BLACK_WIN) winner = snapshot->black;

    bool aborted = result.outcome == game_outcome::ABORTED;

    auto history = games.get_game_history(gid);

    if (!history) return;

    if (snapshot->rid.has_value()) {
        if (!rooms.finish_game(*snapshot->rid, gid, winner, aborted, departing_player)) {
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

    archive_game(*snapshot, *history);

    remember_game(*snapshot, *history, rating, message);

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

    if (snapshot->rid.has_value() && !departing_player) {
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
    FD_SET(database.fd(), &rset);
    maxfdp1 = std::max(maxfdp1, database.fd()+1);
    stockfish.prepare_fdsets(rset, wset, maxfdp1);
}

void application::process_extra_events(const fd_set &rset, const fd_set &wset) {
    stockfish.process_events(rset, wset);
    if (FD_ISSET(database.fd(), &rset)) database.dispatch();
}

void application::process_stockfish_results() {
    while (auto result = stockfish.pop_result()) {

        switch (result->job.purpose) {

            case search_purpose::AI_MOVE:
                handle_ai_move_result(*result);
                break;

            case search_purpose::HINT:
            case search_purpose::EVALUATION:
                handle_assistance_result(*result);
                break;

            case search_purpose::POST_GAME_ANALYSIS:
                handle_post_game_analysis_result(*result);
                break;
        }
    }
}

bool application::is_ai_turn(const game_snapshot &snapshot) {
    if (!snapshot.training.has_value()) return false;

    if (snapshot.result.has_value())
        return false;

    if (snapshot.white.has_value() == snapshot.black.has_value()) return false;

    if (snapshot.white_turn) return !snapshot.white.has_value();

    return !snapshot.black.has_value();
}

void application::cancel_ai_job(gameid gid) {
    auto it = ai_jobs.find(gid);

    if (it == ai_jobs.end()) return;

    jobid id = it->second.id;

    ai_jobs.erase(it);

    stockfish.cancel_job(id);
}

void application::fail_ai_game(gameid gid, const std::string &error) {
    std::cerr << "AI game " << gid << " failed: " << error << '\n';

    cancel_ai_job(gid);

    if (games.abort_game(gid)) settle_game(gid);
}

void application::try_submit_ai_move(gameid gid) {
    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot || !is_ai_turn(*snapshot)) {
        cancel_ai_job(gid);
        return;
    }

    auto it = ai_jobs.find(gid);

    if (it != ai_jobs.end()) {
        if (it->second.revision == snapshot->revision) return;

        cancel_ai_job(gid);
    }

    auto history = games.get_game_history(gid);

    if (!history) {
        fail_ai_game(gid, "Move history unavailable");
        return;
    }

    search_job job{};

    job.gid = gid;
    job.revision = snapshot->revision;

    job.requester = std::nullopt;

    job.purpose = search_purpose::AI_MOVE;

    job.movetime_ms = 1000;
    job.skill_level = snapshot->training->difficulty;

    job.moves.reserve(history->size());

    for (const auto &record : *history) {
        job.moves.emplace_back(chess::uci::moveToUci(record.move));
    }

    auto id = stockfish.submit_job(std::move(job));

    if (!id.has_value()) {
        fail_ai_game(gid, "AI job submission failed");
        return;
    }

    ai_jobs.emplace(
        gid,
        ai_job_state{
            *id,
            snapshot->revision
        }
    );
}

void application::handle_ai_move_result(const search_result &result) {
    gameid gid = result.job.gid;

    auto it = ai_jobs.find(gid);

    if (it == ai_jobs.end()) return;

    if (it->second.id != result.job.id) return;

    if (it->second.revision != result.job.revision) return;

    ai_jobs.erase(it);

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot) return;

    if (snapshot->revision != result.job.revision) return;

    if (!is_ai_turn(*snapshot)) return;

    if (result.status != search_status::SUCCESS) {
        fail_ai_game(
            gid,
            result.error.empty()
                ? "AI search failed"
                : result.error
        );

        return;
    }

    if (!result.bestmove.has_value()) {
        fail_ai_game(gid, "AI returned no move");
        return;
    }

    move_result move_status = games.make_move(
        gid,
        std::nullopt,
        result.job.revision,
        *result.bestmove
    );

    if (move_status == move_result::TIMEOUT ||
        move_status == move_result::GAME_FINISHED) {

        settle_game(gid);
        return;
    }

    if (move_status != move_result::SUCCESS) {
        fail_ai_game(
            gid,
            move_result_to_string(move_status)
        );

        return;
    }

    snapshot = games.get_game_snapshot(gid);

    if (!snapshot) return;

    broadcast_game(*snapshot, {
        {"type", "move_made"},
        {"gid", gid},
        {"pid", nullptr},
        {"uci", *result.bestmove},
        {"revision", snapshot->revision},
        {"white_time", snapshot->white_time.count()},
        {"black_time", snapshot->black_time.count()}
    });

    if (snapshot->result.has_value()) settle_game(gid);
    else broadcast_game_state(gid);
}

json application::handle_request_hint(const session &s, const json &request) {
    return submit_assistance_job(
        s,
        request,
        search_purpose::HINT
    );
}

json application::handle_request_evaluation(const session &s, const json &request) {
    return submit_assistance_job(
        s,
        request,
        search_purpose::EVALUATION
    );
}

json application::submit_assistance_job(
    const session &s,
    const json &request,
    search_purpose purpose
) {
    const std::string type = 
        purpose == search_purpose::HINT? 
            "request_hint" : "request_evaluation";

    const auto &gid_json = request.at("gid");
    const auto &revision_json = request.at("revision");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", type},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    if (!revision_json.is_number_unsigned()) {
        return {
            {"type", type},
            {"success", false},
            {"error", "invalid_revision"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    std::uint64_t revision = revision_json.get<std::uint64_t>();

    if (!games.can_request_assistance(gid, s.pid, revision)) {
        return {
            {"type", type},
            {"success", false},
            {"error", "assistance_not_allowed"}
        };
    }

    for (const auto &[id, state] : assistance_jobs) {
        if (state.gid == gid &&
            state.revision == revision &&
            state.requester == s.pid) {

            return {
                {"type", type},
                {"success", false},
                {"error", "assistance_already_pending"},
                {"job_id", id}
            };
        }
    }

    auto history = games.get_game_history(gid);

    if (!history.has_value()) {
        return {
            {"type", type},
            {"success", false},
            {"error", "history_unavailable"}
        };
    }

    search_job job{};

    job.gid = gid;
    job.revision = revision;
    job.requester = s.pid;
    job.purpose = purpose;

    job.movetime_ms = 1000;
    job.skill_level = 20;

    job.moves.reserve(history->size());

    for (const auto &record : *history) {
        job.moves.emplace_back(
            chess::uci::moveToUci(record.move)
        );
    }

    auto id = stockfish.submit_job(std::move(job));

    if (!id.has_value()) {
        return {
            {"type", type},
            {"success", false},
            {"error", "assistance_submission_failed"}
        };
    }

    auto &used = training_usage[gid];
    if (purpose == search_purpose::HINT) ++used.hints;
    else ++used.evaluations;
    assistance_jobs.emplace(
        *id,
        assistance_job_state{
            gid,
            s.pid,
            revision,
            purpose
        }
    );

    return {
        {"type", type},
        {"success", true},
        {"job_id", *id},
        {"gid", gid},
        {"revision", revision}
    };
}

std::string application::search_status_to_string(search_status status) {
    switch (status) {
        case search_status::SUCCESS:
            return "success";

        case search_status::FAILED:
            return "failed";

        case search_status::CANCELLED:
            return "cancelled";

        case search_status::TIMEOUT:
            return "timeout";
    }

    return "unknown";
}

json application::serialize_search_info(
    const search_info &info,
    bool white_turn
) {
    json score = nullptr;

    if (info.score.has_value()) {

        const auto &s = *info.score;

        std::string type = s.type == score_type::CP ? "cp" : "mate";

        std::int64_t value = s.value;

        score_bound bound = s.bound;

        // convert to white's perspective
        if (!white_turn) {
            value = -value;

            if (bound == score_bound::LOWERBOUND) bound = score_bound::UPPERBOUND;
            else if (bound == score_bound::UPPERBOUND) bound = score_bound::LOWERBOUND;
        }

        std::string bound_str;

        switch (bound) {
            case score_bound::EXACT:
                bound_str = "exact";
                break;

            case score_bound::LOWERBOUND:
                bound_str = "lowerbound";
                break;

            case score_bound::UPPERBOUND:
                bound_str = "upperbound";
                break;
        }

        score = {
            {"type", type},
            {"value", value},
            {"bound", bound_str},
            {"perspective", "white"}
        };
    }

    return {
        {"depth", info.depth},
        {"seldepth", info.seldepth},
        {"score", score},
        {"nodes", info.nodes},
        {"nps", info.nps},
        {"time_ms", info.time_ms},
        {"pv", info.pv}
    };
}

void application::handle_assistance_result(const search_result &result) {
    const auto &job = result.job;

    auto it = assistance_jobs.find(job.id);

    if (it == assistance_jobs.end()) return;

    auto state = it->second;

    assistance_jobs.erase(it);

    if (!job.requester.has_value()) return;

    if (state.gid != job.gid ||
        state.revision != job.revision ||
        state.requester != *job.requester ||
        state.purpose != job.purpose)
        return;

    if (!games.can_request_assistance(
        job.gid,
        *job.requester,
        job.revision
    )) return;

    auto snapshot = games.get_game_snapshot(job.gid);

    if (!snapshot.has_value()) return;

    std::string type =
        job.purpose == search_purpose::HINT? 
            "hint_result" : "evaluation_result";

    json message = {
        {"type", type},
        {"job_id", job.id},
        {"gid", job.gid},
        {"revision", job.revision},
        {"success", false},
        {"status", search_status_to_string(result.status)}
    };

    if (state.cancel_requested) {
        message["status"] = "cancelled";
        message["error"] = "assistance_cancelled";
    
        send_to_player(state.requester, message);
    
        return;
    }

    if (result.status != search_status::SUCCESS) {

        message["error"] = result.error.empty()? 
            "assistance_search_failed" : result.error;

        send_to_player(*job.requester, message);

        return;
    }

    if (job.purpose == search_purpose::HINT &&
        !result.bestmove.has_value()) {

        message["status"] = "failed";
        message["error"] = "no_bestmove";

        send_to_player(*job.requester, message);

        return;
    }

    if (job.purpose == search_purpose::EVALUATION &&
        (!result.info.has_value() || !result.info->score.has_value())) {

        message["status"] = "failed";
        message["error"] = "evaluation_unavailable";

        send_to_player(*job.requester, message);

        return;
    }

    message["success"] = true;

    message["bestmove"] = result.bestmove.has_value()? json(*result.bestmove) : json(nullptr);

    message["ponder"] = result.ponder.has_value()? json(*result.ponder) : json(nullptr);

    message["info"] = result.info.has_value()? 
        serialize_search_info(
            *result.info,
            snapshot->white_turn
        )
        : json(nullptr);

    send_to_player(*job.requester, message);
}

void application::cancel_assistance_jobs(gameid gid) {
    for (auto it = assistance_jobs.begin(); it != assistance_jobs.end();) {

        if (it->second.gid != gid) {
            it++;
            continue;
        }

        jobid id = it->first;

        it = assistance_jobs.erase(it);

        stockfish.cancel_job(id);
    }
}

json application::handle_undo_move(const session &s, const json &request) {
    const auto &gid_json = request.at("gid");
    const auto &revision_json = request.at("revision");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "undo_move"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    if (!revision_json.is_number_unsigned()) {
        return {
            {"type", "undo_move"},
            {"success", false},
            {"error", "invalid_revision"}
        };
    }

    gameid gid = gid_json.get<gameid>();

    std::uint64_t revision = revision_json.get<std::uint64_t>();

    if (!games.undo_move(gid, s.pid, revision)) {
        return {
            {"type", "undo_move"},
            {"success", false},
            {"error", "undo_move_failed"}
        };
    }

    ++training_usage[gid].undos;
    // cancel outdated
    cancel_ai_job(gid);
    cancel_assistance_jobs(gid);

    auto snapshot = games.get_game_snapshot(gid);

    if (!snapshot.has_value()) {
        return {
            {"type", "undo_move"},
            {"success", false},
            {"error", "game_not_found"}
        };
    }

    broadcast_game_state(gid);

    // schedule AI if necessary
    try_submit_ai_move(gid);

    return {
        {"type", "undo_move"},
        {"success", true},
        {"gid", gid},
        {"revision", snapshot->revision}
    };
}

void application::archive_game(
    const game_snapshot &snapshot,
    const std::vector<move_record> &history
) {
    if (!snapshot.result.has_value()) return;
 
    if (snapshot.result->outcome == game_outcome::ABORTED) return;

    if (find_completed_game(snapshot.gid) != nullptr) return;

    if (history.size() > 2048) return;

    completed_game record{};

    record.gid = snapshot.gid;

    record.white = snapshot.white;
    record.black = snapshot.black;

    record.revision = snapshot.revision;

    record.moves.reserve(history.size());

    for (const auto &move : history) {
        record.moves.emplace_back(
            chess::uci::moveToUci(move.move)
        );
    }

    completed_games.push_back(std::move(record));

    while (completed_games.size() > max_completed_games) {
        completed_games.pop_front();
    }
}

const application::completed_game *
application::find_completed_game(gameid gid) const {

    for (const auto &record : completed_games) {
        if (record.gid == gid) return &record;
    }

    return nullptr;
}

json application::handle_request_post_game_analysis(
    const session &s,
    const json &request
) {
    const auto &gid_json = request.at("gid");
    const auto &ply_json = request.at("ply");

    if (!gid_json.is_number_unsigned()) {
        return {
            {"type", "request_post_game_analysis"},
            {"success", false},
            {"error", "invalid_gid"}
        };
    }

    if (!ply_json.is_number_unsigned()) {
        return {
            {"type", "request_post_game_analysis"},
            {"success", false},
            {"error", "invalid_ply"}
        };
    }

    gameid gid = gid_json.get<gameid>();


    const auto *record = find_completed_game(gid);

    if (record == nullptr ||
        (record->white != s.pid &&
         record->black != s.pid)) {

        return {
            {"type", "request_post_game_analysis"},
            {"success", false},
            {"error", "game_not_accessible"}
        };
    }

    if (ply_json.get<std::uint64_t>() >
        record->moves.size()) {

        return {
            {"type", "request_post_game_analysis"},
            {"success", false},
            {"error", "invalid_ply"}
        };
    }

    std::size_t ply = ply_json.get<std::size_t>();

    for (const auto &entry : post_game_jobs) {

        if (entry.second.requester == s.pid) {
            return {
                {"type", "request_post_game_analysis"},
                {"success", false},
                {"error", "analysis_already_pending"},
                {"job_id", entry.first}
            };
        }
    }

    search_job job{};

    job.gid = gid;
    job.revision = record->revision;

    job.requester = s.pid;

    job.purpose = search_purpose::POST_GAME_ANALYSIS;

    job.movetime_ms = 1500;
    job.skill_level = 20;


    job.moves.assign(
        record->moves.begin(),
        record->moves.begin() + ply
    );

    auto id = stockfish.submit_job(std::move(job));

    if (!id.has_value()) {
        return {
            {"type", "request_post_game_analysis"},
            {"success", false},
            {"error", "analysis_submission_failed"}
        };
    }

    post_game_jobs.emplace(
        *id,
        post_game_job_state{
            gid,
            s.pid,
            record->revision,
            ply
        }
    );

    return {
        {"type", "request_post_game_analysis"},
        {"success", true},
        {"gid", gid},
        {"ply", ply},
        {"job_id", *id}
    };
}

void application::handle_post_game_analysis_result(const search_result &result) {
    const auto &job = result.job;

    auto it = post_game_jobs.find(job.id);

    if (it == post_game_jobs.end()) return;

    auto state = it->second;

    post_game_jobs.erase(it);

    if (!job.requester.has_value()) return;

    if (state.gid != job.gid ||
        state.requester != *job.requester ||
        state.revision != job.revision ||
        state.ply != job.moves.size())
        return;

    json message = {
        {"type", "post_game_analysis_result"},
        {"job_id", job.id},
        {"gid", job.gid},
        {"ply", state.ply},
        {"success", false},
        {"status", search_status_to_string(result.status)}
    };

    if (state.cancel_requested) {
        message["status"] = "cancelled";
        message["error"] = "analysis_cancelled";

        send_to_player(state.requester, message);

        return;
    }

    if (result.status != search_status::SUCCESS) {

        message["error"] = result.error.empty()?  "analysis_failed" : result.error;

        send_to_player(state.requester, message);

        return;
    }

    if (!result.info.has_value() || !result.info->score.has_value()) {

        message["status"] = "failed";
        message["error"] = "analysis_unavailable";

        send_to_player(state.requester, message);

        return;
    }


    bool white_turn = state.ply % 2 == 0;

    message["success"] = true;

    message["bestmove"] = result.bestmove.has_value() ? json(*result.bestmove)  : json(nullptr);

    message["ponder"] = result.ponder.has_value()? json(*result.ponder) : json(nullptr);

    message["info"] = serialize_search_info(*result.info, white_turn);

    send_to_player(state.requester, message);
}

json application::handle_cancel_post_game_analysis(
    const session &s,
    const json &request
) {
    const auto &id_json = request.at("job_id");

    if (!id_json.is_number_unsigned()) {
        return {
            {"type", "cancel_post_game_analysis"},
            {"success", false},
            {"error", "invalid_job_id"}
        };
    }

    jobid id = id_json.get<jobid>();

    auto it = post_game_jobs.find(id);

    if (it == post_game_jobs.end() || it->second.requester != s.pid) {

        return {
            {"type", "cancel_post_game_analysis"},
            {"success", false},
            {"error", "analysis_not_accessible"}
        };
    }

    if (!it->second.cancel_requested) {

        it->second.cancel_requested = true;

        stockfish.cancel_job(id);
    }

    return {
        {"type", "cancel_post_game_analysis"},
        {"success", true},
        {"job_id", id}
    };
}

json application::handle_create_training_game(
    const session &s,
    const json &request
) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "create_training_game"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    std::string mode_str = request.at("mode").get<std::string>();

    training_mode mode;

    if (mode_str == "challenge") mode = training_mode::CHALLENGE;
    else if (mode_str == "assisted") mode = training_mode::ASSISTED;
    else {
        return {
            {"type", "create_training_game"},
            {"success", false},
            {"error", "invalid_training_mode"}
        };
    }

    std::string color_str = request.at("color").get<std::string>();

    color_preference color;

    if (color_str == "white") color = color_preference::WHITE;
    else if (color_str == "black") color = color_preference::BLACK;
    else if (color_str == "random") color = color_preference::RANDOM;
    else {
        return {
            {"type", "create_training_game"},
            {"success", false},
            {"error", "invalid_color"}
        };
    }

    const auto &minutes_json = request.at("minutes");

    if (!minutes_json.is_number_integer() ||
        (minutes_json != 0 &&
         minutes_json != 1 &&
         minutes_json != 3 &&
         minutes_json != 5 &&
         minutes_json != 10)) {

        return {
            {"type", "create_training_game"},
            {"success", false},
            {"error", "invalid_minutes"}
        };
    }

    const auto &difficulty_json = request.at("difficulty");

    if (!difficulty_json.is_number_integer() || difficulty_json.get<std::uint64_t>() > 20) {

        return {
            {"type", "create_training_game"},
            {"success", false},
            {"error", "invalid_difficulty"}
        };
    }

    int minutes = minutes_json.get<int>();
    int difficulty = difficulty_json.get<int>();


    auto gid = games.create_training_game(
        s.pid,
        color,
        minutes,
        training_settings{mode, difficulty}
    );

    if (!gid.has_value()) {
        return {
            {"type", "create_training_game"},
            {"success", false},
            {"error", "create_training_game_failed"}
        };
    }


    clear_rematch(s.pid);
    rooms.clear_join_requests(s.pid);

    send_to_player(s.pid, {
        {"type", "game_started"},
        {"rid", nullptr},
        {"gid", *gid}
    });

    broadcast_game_state(*gid);

    try_submit_ai_move(*gid);

    return {
        {"type", "create_training_game"},
        {"success", true},
        {"gid", *gid}
    };
}

json application::handle_cancel_assistance(
    const session &s,
    const json &request
) {
    const auto &id_json = request.at("job_id");

    if (!id_json.is_number_unsigned()) {
        return {
            {"type", "cancel_assistance"},
            {"success", false},
            {"error", "invalid_job_id"}
        };
    }

    jobid id = id_json.get<jobid>();

    auto it = assistance_jobs.find(id);

    if (it == assistance_jobs.end() || it->second.requester != s.pid) {

        return {
            {"type", "cancel_assistance"},
            {"success", false},
            {"error", "assistance_not_accessible"}
        };
    }

    if (!it->second.cancel_requested) {
        it->second.cancel_requested = true;

        stockfish.cancel_job(id);
    }

    return {
        {"type", "cancel_assistance"},
        {"success", true},
        {"job_id", id}
    };
}

json application::handle_change_room_mode(const session &s, const json &request) {
    const room *r = rooms.find_room_by_pid(s.pid);

    if (r == nullptr) {
        return {
            {"type", "change_room_mode"},
            {"success", false},
            {"error", "not_in_room"}
        };
    }

    roomid rid = r->rid;

    if (!rooms.is_owner(s.pid, rid)) {
        return {
            {"type", "change_room_mode"},
            {"success", false},
            {"error", "not_room_owner"}
        };
    }

    std::string mode_str = request.at("mode").get<std::string>();

    room_mode mode;

    if (mode_str == "casual") mode = room_mode::CASUAL;
    else if (mode_str == "manual") mode = room_mode::MANUAL;
    else if (mode_str == "arena") mode = room_mode::ARENA;
    else if (mode_str == "rotation") mode = room_mode::ROTATION;
    else {
        return {
            {"type", "change_room_mode"},
            {"success", false},
            {"error", "invalid_room_mode"}
        };
    }

    if (!rooms.change_room_mode(rid, mode)) {
        return {
            {"type", "change_room_mode"},
            {"success", false},
            {"error", "change_room_mode_failed"}
        };
    }

    broadcast_room_state(rid);

    return {
        {"type", "change_room_mode"},
        {"success", true},
        {"rid", rid}
    };
}

json application::handle_spectate_player(const session &s, const json &request) {
    if (!is_in_lobby(s.pid)) {
        return {
            {"type", "spectate_player"},
            {"success", false},
            {"error", "player_busy"}
        };
    }

    const auto &pid_json = request.at("pid");

    if (!pid_json.is_number_unsigned()) {
        return {
            {"type", "spectate_player"},
            {"success", false},
            {"error", "invalid_pid"}
        };
    }

    playerid pid = pid_json.get<playerid>();

    auto target = sessions.get_session_by_pid(pid);

    if (!target || !target->cid.has_value()) {
        return {
            {"type", "spectate_player"},
            {"success", false},
            {"error", "player_not_online"}
        };
    }

    auto gid = games.find_game_by_pid(pid);

    if (!gid.has_value()) {
        return {
            {"type", "spectate_player"},
            {"success", false},
            {"error", "player_not_in_game"}
        };
    }

    auto snapshot = games.get_game_snapshot(*gid);

    if (!snapshot ||
        snapshot->result.has_value() ||
        !snapshot->rid.has_value()) {

        return {
            {"type", "spectate_player"},
            {"success", false},
            {"error", "game_not_spectatable"}
        };
    }

    roomid rid = *snapshot->rid;

    auto room_snapshot = rooms.get_room_snapshot(rid);

    if (!room_snapshot || room_snapshot->current_game != *gid) {

        return {
            {"type", "spectate_player"},
            {"success", false},
            {"error", "game_not_spectatable"}
        };
    }

    bool is_private = room_snapshot->info.is_private;

    json join_request = {
        {"rid", rid}
    };

    json response;

    if (is_private) response = handle_request_join_room(s, join_request);
    else response = handle_join_room(s, join_request);

    response["type"] = "spectate_player";

    if (response.at("success").get<bool>()) response["pending"] = is_private;

    return response;
}

json application::handle_resume(connid id, const json &request) {
    std::string token = request.at("resume_token").get<std::string>();

    auto s = sessions.resume(id, token);

    if (!s.has_value()) {
        return {
            {"type", "resume"},
            {"success", false},
            {"error", "resume_failed"}
        };
    }

    const room *r = rooms.find_room_by_pid(s->pid);

    if (r != nullptr) broadcast_room_state(r->rid);

    return {
        {"type", "resume"},
        {"success", true},
        {"pid", s->pid},
        {"username", s->username},
        {"resume_token", s->resume_token}
    };
}

json application::handle_list_players() {
    auto players = sessions.get_online_players();

    json result = json::array();

    for (const auto &p : players) {

        std::string status = "lobby";
        bool spectatable = false;
        bool requires_approval = false;

        const room *r = rooms.find_room_by_pid(p.pid);
        auto gid = games.find_game_by_pid(p.pid);

        // active game
        if (gid.has_value()) {
            auto g = games.get_game_snapshot(*gid);

            if (g.has_value() && !g->result.has_value()) {

                if (g->training.has_value()) status = "training";
                else {
                    status = "playing";

                    if (r != nullptr &&
                        g->rid == r->rid &&
                        r->current_game == *gid) {

                        spectatable = true;
                        requires_approval = r->is_private;
                    }
                }
            }
        }

        // room member, but not an active participant
        else if (r != nullptr) {

            if (r->current_game.has_value()) status = "spectating";
            else status = "in_room";
        }

        // matchmaking
        else if (matchmaking.get_request(p.pid).has_value()) status = "matchmaking";
        
        result.push_back({
            {"pid", p.pid},
            {"username", p.username},
            {"status", status},
            {"spectatable", spectatable},
            {"requires_approval", requires_approval}
        });
    }

    return {
        {"type", "list_players"},
        {"success", true},
        {"players", result}
    };
}