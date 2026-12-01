#include "room.hpp"
#include <algorithm>

std::optional<roomid> room_manager::create_room(
    playerid pid, const std::string &name,
    bool is_private, room_mode mode
) {
    if (name.empty()) return std::nullopt;

    if (find_room_by_pid(pid) != nullptr) return std::nullopt;

    roomid rid = curr_rid++;

    rooms.emplace(
        rid, room{rid, pid, name, is_private, mode, {pid}, {}}
    );

    return rid;
}

room *room_manager::find_room_by_rid(roomid rid) {
    auto it = rooms.find(rid);

    if (it == rooms.end()) return nullptr;

    return &it->second;
}

room *room_manager::find_room_by_pid(playerid pid) {
    for (auto &[rid, r] : rooms) {
        if (r.members.count(pid)) return &r;
    }

    return nullptr;
}

bool room_manager::join_room(playerid pid, roomid rid) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (find_room_by_pid(pid) != nullptr) return false;
    if (r->is_private) return false;

    r->members.insert(pid);

    return true;
}

std::optional<roomid> room_manager::leave_room(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return std::nullopt;

    roomid rid = r->rid;

    leave_queue(pid);

    r->members.erase(pid);
    r->players.erase(pid);

    fill_seats(*r);

    if (r->members.empty()) rooms.erase(rid);
    else if (r->owner == pid) r->owner = *r->members.begin();

    return rid;
}

std::vector<room_info> room_manager::list_rooms() const {
    std::vector<room_info> result;

    result.reserve(rooms.size());

    for (const auto &[rid, r] : rooms) {
        result.emplace_back(room_info{
            rid,
            r.owner,
            r.name,
            r.is_private,
            r.mode,
            r.members.size(),
            r.players.size()
        });
    }

    return result;
}

bool room_manager::take_seat(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return false;
    if (r->mode != room_mode::CASUAL) return false;
    if (r->players.size() >= 2) return false;
    if (r->players.count(pid)) return false;

    r->players.emplace(pid, false);

    return true;
}

bool room_manager::leave_seat(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return false;
    if (!r->players.erase(pid)) return false;

    fill_seats(*r);

    return true;
}

bool room_manager::is_owner(playerid pid, roomid rid) const {
    auto it = rooms.find(rid);

    if (it == rooms.end()) return false;

    return it->second.owner == pid;
}

bool room_manager::assign_players(playerid p1, playerid p2) {
    room *r = find_room_by_pid(p1);

    if (r == nullptr) return false;
    if (r->mode != room_mode::MANUAL) return false;
    if (p1 == p2) return false;
    if (!r->members.count(p2)) return false;

    r->players = {
        {p1, false},
        {p2, false}
    };

    return true;
}

bool room_manager::transfer_owner(roomid rid, playerid new_owner) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (!r->members.count(new_owner)) return false;
    if (r->owner == new_owner) return false;

    r->owner = new_owner;

    return true;
}

bool room_manager::set_ready(playerid pid, bool ready) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return false;

    auto it = r->players.find(pid);

    if (it == r->players.end()) return false;

    it->second = ready;

    return true;
}

bool room_manager::join_queue(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return false;

    if (r->mode != room_mode::ARENA &&
        r->mode != room_mode::ROTATION) return false;

    // if a player is playing
    if (r->players.count(pid)) return false;

    // if a player is in queue
    auto it = std::find(
        r->waiting_queue.begin(),
        r->waiting_queue.end(),
        pid
    );

    if (it != r->waiting_queue.end()) return false;

    r->waiting_queue.emplace_back(pid);

    fill_seats(*r);

    return true;
}

bool room_manager::leave_queue(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return false;

    auto it = std::find(
        r->waiting_queue.begin(),
        r->waiting_queue.end(),
        pid
    );

    if (it == r->waiting_queue.end()) return false;

    r->waiting_queue.erase(it);

    return true;
}

void room_manager::fill_seats(room &r) {
    if (r.mode != room_mode::ARENA &&
        r.mode != room_mode::ROTATION) return;

    while (r.players.size() < 2 &&
           !r.waiting_queue.empty()) {

        playerid pid = r.waiting_queue.front();
        r.waiting_queue.pop_front();

        r.players.emplace(pid, false);
    }
}