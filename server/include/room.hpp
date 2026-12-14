#pragma once

#include "session.hpp"

#include <cstdint>
#include <string>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <deque>

using roomid = uint64_t;
using gameid = uint64_t;

enum class room_mode {
    CASUAL,      // freely join or leave seats 
    MANUAL,      // the room owner has the authority
    ARENA,       // the winner stays while the loser requeues, both stay if draw.
    ROTATION     // all player requeue after a game
};

struct daily_arena_result {
    roomid rid;
    playerid champion;
    unsigned int highest_streak;
};

struct arena_stats {
    std::optional<playerid> champion = std::nullopt;
    unsigned int win_streak = 0;

    unsigned int daily_streak = 0;
    unsigned int daily_highest_streak = 0;
    std::optional<playerid> daily_champion = std::nullopt;

    unsigned int highest_win_streak = 0;
    std::optional<playerid> record_holder = std::nullopt;

    unsigned int total_defenses = 0;
};

struct game_settings {
    int minutes = 10;
    bool rated = false;
};

struct room {
    roomid rid;
    playerid owner;

    std::string name;
    bool is_private;
    room_mode mode;

    std::unordered_set<playerid> members;
    std::unordered_map<playerid, bool> players; // pid -> ready state

    std::deque<playerid> waiting_queue{};

    std::optional<gameid> current_game = std::nullopt;
    game_settings settings{};
    arena_stats arena{};

    std::unordered_set<playerid> pending_requests{};
};

struct room_info {
    roomid rid;
    playerid owner;

    std::string name;
    bool is_private;
    room_mode mode;

    std::size_t member_count;
    std::size_t player_count;
    
};

struct room_start_info {
    playerid p1;
    playerid p2;
    game_settings settings;
};

struct room_snapshot {
    room_info info;
    game_settings settings;
    std::optional<gameid> current_game;

    std::vector<playerid> members;
    std::unordered_map<playerid, bool> players;
    std::vector<playerid> waiting_queue;

    std::optional<arena_stats> arena; 
};

class room_manager {
    roomid curr_rid = 0;
    std::unordered_map<roomid, room> rooms;

    room *find_room_by_rid(roomid rid);

    void update_arena_stats(room &r, playerid winner);
    void reset_champion(room &r, playerid pid);
    
public:
    // room operations
    std::optional<roomid> create_room(
        playerid pid, const std::string &name,
        bool is_private, room_mode mode,
        const game_settings &settings = {}
    );
    bool join_room(playerid pid, roomid rid);
    std::optional<roomid> leave_room(playerid pid);
    std::vector<room_info> list_rooms() const;
    
    // owner and room setting managements
    bool is_owner(playerid pid, roomid rid) const;
    bool transfer_owner(roomid rid, playerid new_owner);
    bool change_game_settings(
        roomid rid,
        const game_settings &settings
    );
    bool request_join_room(playerid pid, roomid rid);
    bool approve_join_request(roomid rid, playerid pid);
    bool remove_join_request(roomid rid, playerid pid);
    void clear_join_requests(playerid pid);
    std::optional<std::vector<playerid>> get_pending_requests(roomid rid) const;
    bool change_room_mode(roomid rid, room_mode mode);

    // common player functions (seating and readiness)
    bool set_ready(playerid pid, bool ready);
    bool leave_seat(playerid pid);
    bool take_seat(playerid pid);                               // casual mode
    bool assign_players(roomid rid, playerid p1, playerid p2);  // manual mode
    void fill_seats(roomid rid);                                // arena mode and rotation mode only

    // queues management
    bool join_queue(playerid pid);             // arena mode and rotation mode only
    bool leave_queue(playerid pid);            // arena mode and rotation mode only

    // stats settlement
    std::vector<daily_arena_result> daily_arena_settlement(); // arena mode 

    // application as a mid man to get start info and req game manager to create a game
    std::optional<room_start_info> get_start_info(roomid rid) const;
    bool bind_game(roomid rid, gameid gid);
    bool finish_game(
        roomid rid,
        gameid gid,
        std::optional<playerid> winner,
        bool aborted = false,
        std::optional<playerid> departing_player = std::nullopt
    );
    std::optional<arena_stats> get_arena_stats(roomid rid) const;
    std::optional<room_snapshot> get_room_snapshot(roomid rid) const;
    room *find_room_by_pid(playerid pid);
};