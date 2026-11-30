#include "room.hpp"


std::optional<roomid> room_manager::create_room(
    playerid pid, const std::string &name,
    bool is_private, room_mode mode
) {
    if (name.empty()) return std::nullopt;

    for (const auto &[rid, r] : rooms) {
        if (r.members.count(pid)) return std::nullopt;
    }

    roomid rid = curr_rid++;

    rooms.emplace(
        rid, room{rid, pid, name, is_private, mode, {pid}, {}}
    );

    return rid;
}