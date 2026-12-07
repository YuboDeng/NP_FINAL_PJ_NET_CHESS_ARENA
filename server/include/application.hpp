#pragma once

#include "tcp_serv.hpp"
#include "session.hpp"
#include "protocol.hpp"
#include "room.hpp"
#include "game.hpp"
#include "matchmaking.hpp"
#include "rating.hpp"
#include "stockfish.hpp"

struct rematch_state {
    playerid p1;
    playerid p2;

    game_settings settings;

    std::optional<playerid> offered_by = std::nullopt;
};

class application : public tcp_serv {
    session_manager sessions;
    room_manager rooms;
    game_manager games;
    matchmaking_manager matchmaking;
    rating_manager ratings;
    stockfish_manager stockfish;

    std::unordered_map<gameid, rematch_state> rematches;

    // authenciation 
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

    // private room handler
    json handle_request_join_room(const session &s, const json &request);
    json handle_approve_join_request(const session &s, const json &request);
    json handle_reject_join_request(const session &s, const json &request);
    json handle_cancel_join_request(const session &s, const json &request);
    json handle_get_pending_requests(const session &s);
    json handle_room_chat(const session &s, const json &request);

    // owner related handler
    json handle_transfer_owner(const session &s, const json &request);
    json handle_change_game_settings(const session &s, const json &request);
    json handle_assign_players(const session &s, const json &request);

    // room queue 
    json handle_take_seat(const session &s);
    json handle_leave_seat(const session &s);
    json handle_join_queue(const session &s);
    json handle_leave_queue(const session &s);
    json handle_set_ready(const session &s, const json &request);

    // game handler
    json handle_get_game_state(const session &s, const json &request);
    json handle_get_game_history(const session &s, const json &request);
    json handle_make_move(const session &s, const json &request);
    json handle_resign(const session &s, const json &request);
    json handle_offer_draw(const session &s, const json &request);
    json handle_respond_draw(const session &s, const json &request);
    json handle_claim_draw(const session &s, const json &request);

    // matchmaking handlers
    json handle_join_matchmaking(const session &s, const json &request);
    json handle_leave_matchmaking(const session &s);
    json handle_get_matchmaking_state(const session &s);

    // rematch handlers
    json handle_request_rematch(const session &s, const json &request);
    json handle_respond_rematch(const session &s, const json &request);

    // cross manager handler 
    void try_start_room_game(roomid rid);
    void settle_game(gameid gid);
    void fill_online_seats(roomid rid);
    void process_matchmaking();

    // validation
    bool is_in_lobby(playerid pid);
    bool can_access_game(playerid pid, const game_snapshot &snapshot);

    // handle msg by cid -> send by pid
    bool send_to_player(playerid pid, const json &message);

    void broadcast_room(roomid rid, const json &message);
    void broadcast_game(const game_snapshot &snapshot, const json &message);

    void broadcast_room_state(roomid rid);
    void broadcast_game_state(gameid gid);

    // helper functions
    // serialization
    static std::string room_mode_to_string(room_mode mode);
    static std::string game_outcome_to_string(game_outcome outcome);
    static std::string game_end_reason_to_string(game_end_reason reason);
    static std::string move_result_to_string(move_result result);

    json serialize_room_state(const room_snapshot &snapshot) const;
    json serialize_game_state(const game_snapshot &snapshot) const;

    // rematch 
    bool can_rematch(const rematch_state &r);
    void clear_rematch(playerid pid);
    
    // advanced arena settings
    static std::string get_arena_date();

    std::string last_arena_date = get_arena_date();

    void process_daily_arena();
protected:
    void handle_msg(connid id, const std::string &msg) override;
    void handle_disconnect(connid id) override;
    void handle_tick() override;

    // stockfish hook
    void prepare_extra_fdsets(fd_set &rset, fd_set &wset, int &maxfdp1) override;
    void process_extra_events(const fd_set &rset, const fd_set &wset) override;

public:
    application(std::uint16_t port);
};