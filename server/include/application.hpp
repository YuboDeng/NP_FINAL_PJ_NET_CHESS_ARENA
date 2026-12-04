#pragma once

#include "tcp_serv.hpp"
#include "session.hpp"
#include "protocol.hpp"
#include "room.hpp"
#include "game.hpp"
#include "matchmaking.hpp"
#include "rating.hpp"

class application : public tcp_serv {
    session_manager sessions;
    room_manager rooms;
    game_manager games;
    matchmaking_manager matchmaking;
    rating_manager ratings;

    json handle_guest_login(connid id, const json &request);
    json handle_logout(const session &s);
    json handle_authenticated(
        const session &s,
        const std::string &type,
        const json &request
    );

    // room handlers
    json handle_create_room(const session &s, const json &request);
    json handle_list_rooms();
    json handle_join_room(const session &s, const json &request);
    json handle_leave_room(const session &s);
    json handle_get_room_state(const session &s);
    json handle_request_join_room(const session &s, const json &request);
    json handle_approve_join_request(const session &s, const json &request);
    json handle_reject_join_request(const session &s, const json &request);
    json handle_cancel_join_request(const session &s, const json &request);
    json handle_get_pending_requests(const session &s);

    // player state validation
    bool is_in_lobby(playerid pid);

    // handle msg by cid -> send by pid
    bool send_to_player(playerid pid, const json &message);
    void broadcast_room(roomid rid, const json &message);

    // helper functions
    static std::string room_mode_to_string(room_mode mode);

    // cross manager serilaization (room and session)
    json serialize_room_state(const room_snapshot &snapshot) const;

    void broadcast_room_state(roomid rid);
    
protected:
    void handle_msg(connid id, const std::string &msg) override;
    void handle_disconnect(connid id) override;
    void handle_tick() override;

public:
    application(std::uint16_t port);
};