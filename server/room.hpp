#pragma once

#include "session.hpp"

#include <string>
#include <optional>
#include <unordered_map>
#include <unordered_set>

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
    std::unordered_set<playerid> players;
};

class room_manager {
    roomid curr_rid = 0;
    std::unordered_map<roomid, room> rooms;

public:
    std::optional<roomid> create_room(
        playerid pid, const std::string &name,
        bool is_private, room_mode mode
    );
};