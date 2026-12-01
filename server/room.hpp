#pragma once

#include "session.hpp"

#include <string>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <deque>

using roomid = uint64_t;

enum class room_mode {
    CASUAL,      // freely join or leave seats 
    MANUAL,      // the room owner has the authority
    ARENA,       // the winner stays while the loser requeues, both stay if draw.
    ROTATION     // all player requeue after a game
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

class room_manager {
    roomid curr_rid = 0;
    std::unordered_map<roomid, room> rooms;

    room *find_room_by_rid(roomid rid);
    room *find_room_by_pid(playerid pid);
    
public:
    std::optional<roomid> create_room(
        playerid pid, const std::string &name,
        bool is_private, room_mode mode
    );
    bool join_room(playerid pid, roomid rid);
    std::optional<roomid> leave_room(playerid pid);
    std::vector<room_info> list_rooms() const;
    
    bool is_owner(playerid pid, roomid rid) const;
    bool transfer_owner(roomid rid, playerid new_owner);

    // common player functions
    bool set_ready(playerid pid, bool ready);
    bool leave_seat(playerid pid);

    // casual mode
    bool take_seat(playerid pid); 

    // manual mode
    bool assign_players(playerid p1, playerid p2); 

     // arena mode and rotation mode only
     bool join_queue(playerid pid); 
     bool leave_queue(playerid pid);
     void fill_seats(room &r);
     
    
};