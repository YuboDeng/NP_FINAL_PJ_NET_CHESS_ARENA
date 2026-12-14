#include "room.hpp"
#include <algorithm>

std::optional<roomid> room_manager::create_room(
    playerid pid, const std::string &name,
    bool is_private, room_mode mode,
    const game_settings &settings
) {
    if (name.empty()) return std::nullopt;

    if (find_room_by_pid(pid) != nullptr) return std::nullopt;

    int m = settings.minutes;

    if (m != 1 && m != 3 && m != 5 && m != 10) return std::nullopt;

    roomid rid = curr_rid++;

    rooms.emplace(
        rid, room{
            rid, pid, name, is_private, mode,
            {pid}, {}, {}, std::nullopt, settings
        }
    );

    clear_join_requests(pid);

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

    clear_join_requests(pid);

    return true;
}

std::optional<roomid> room_manager::leave_room(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return std::nullopt;

    if (r->current_game.has_value() &&
        r->players.count(pid)) return std::nullopt;

    roomid rid = r->rid;

    leave_queue(pid);
    r->members.erase(pid);
    r->players.erase(pid);

    reset_champion(*r, pid);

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
    if (r->current_game.has_value()) return false;
    if (r->mode != room_mode::CASUAL) return false;
    if (r->players.size() >= 2) return false;
    if (r->players.count(pid)) return false;

    r->players.emplace(pid, false);

    return true;
}

bool room_manager::leave_seat(playerid pid) {
    room *r = find_room_by_pid(pid);

    if (r == nullptr) return false;
    if (r->current_game.has_value()) return false;
    if (!r->players.erase(pid)) return false;

    reset_champion(*r, pid);

    return true;
}

bool room_manager::is_owner(playerid pid, roomid rid) const {
    auto it = rooms.find(rid);

    if (it == rooms.end()) return false;

    return it->second.owner == pid;
}

// owner can only set players in his room
bool room_manager::assign_players(roomid rid, playerid p1, playerid p2) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (r->current_game.has_value()) return false;
    if (r->mode != room_mode::MANUAL) return false;
    if (p1 == p2) return false;

    if (!r->members.count(p1)) return false;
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

    if (r->current_game.has_value()) return false;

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

void room_manager::fill_seats(roomid rid) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return;
    if (r->current_game.has_value()) return;

    if (r->mode != room_mode::ARENA &&
        r->mode != room_mode::ROTATION) return;

    while (r->players.size() < 2 &&
           !r->waiting_queue.empty()) {

        playerid pid = r->waiting_queue.front();
        r->waiting_queue.pop_front();

        r->players.emplace(pid, false);
    }
}

std::optional<room_start_info>
room_manager::get_start_info(roomid rid) const {
    auto it = rooms.find(rid);
    if (it == rooms.end()) return std::nullopt;

    const room &r = it->second;

    if (r.current_game.has_value()) return std::nullopt;
    if (r.players.size() != 2) return std::nullopt;

    auto p1 = r.players.begin();
    auto p2 = p1++;

    if (!p1->second || !p2->second) return std::nullopt;

    return room_start_info{
        p1->first,
        p2->first,
        r.settings
    };
}

bool room_manager::bind_game(roomid rid, gameid gid) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (!get_start_info(rid)) return false;

    r->current_game = gid;

    return true;
}

bool room_manager::finish_game(
    roomid rid,
    gameid gid,
    std::optional<playerid> winner,
    bool aborted,
    std::optional<playerid> departing_player
) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (r->current_game != gid) return false;
    if (winner && !r->players.count(*winner)) return false;
    if (aborted && winner) return false;

    if (departing_player && !r->players.count(*departing_player)) return false;

    r->current_game.reset();

    if (!aborted) {
        if (r->mode == room_mode::ARENA && winner) {
            update_arena_stats(*r, *winner);

            for (auto it = r->players.begin(); it != r->players.end();) {

                if (it->first != *winner) it = r->players.erase(it);
                else it++;
            }
        }
        else if (r->mode == room_mode::ROTATION) {
            for (const auto &[pid, ready] : r->players) {

                if (departing_player == pid) continue;

                r->waiting_queue.emplace_back(pid);
            }

            r->players.clear();
        }
    }

    if (departing_player) {
        r->players.erase(*departing_player);
        reset_champion(*r, *departing_player);
    }

    for (auto &[pid, ready] : r->players) ready = false;

    return true;
}

bool room_manager::change_game_settings(roomid rid, const game_settings &settings) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (r->current_game.has_value()) return false;
    if (r->mode == room_mode::ARENA) return false;

    int m = settings.minutes;

    if (m != 1 && m != 3 && m != 5 && m != 10) return false;

    if (r->settings.minutes == settings.minutes &&
        r->settings.rated == settings.rated) return false;

    r->settings = settings;

    for (auto &[pid, ready] : r->players) ready = false;

    return true;
}

void room_manager::update_arena_stats(room &r, playerid winner) {
    arena_stats &s = r.arena;

    if (s.champion == winner) {
        s.win_streak++;
        s.daily_streak++;
        s.total_defenses++;
    }
    else {
        s.champion = winner;
        s.win_streak = 1;
        s.daily_streak = 1;
    }

    if (s.win_streak > s.highest_win_streak) {
        s.highest_win_streak = s.win_streak;
        s.record_holder = winner;
    }

    if (s.daily_streak > s.daily_highest_streak) {
        s.daily_highest_streak = s.daily_streak;
        s.daily_champion = winner;
    }
}

void room_manager::reset_champion(room &r, playerid pid) {
    if (r.mode != room_mode::ARENA) return;

    arena_stats &s = r.arena;

    if (s.champion != pid) return;

    s.champion.reset();
    s.win_streak = 0;
    s.daily_streak = 0;
}

std::vector<daily_arena_result>
room_manager::daily_arena_settlement() {
    std::vector<daily_arena_result> results;

    for (auto &[rid, r] : rooms) {
        if (r.mode != room_mode::ARENA) continue;

        arena_stats &s = r.arena;

        if (s.daily_champion) {
            results.emplace_back(daily_arena_result{
                rid,
                *s.daily_champion,
                s.daily_highest_streak
            });
        }

        s.daily_streak = 0;
        s.daily_highest_streak = 0;
        s.daily_champion.reset();
    }

    return results;
}

std::optional<arena_stats> room_manager::get_arena_stats(roomid rid) const {
    auto it = rooms.find(rid);

    if (it == rooms.end()) return std::nullopt;

    const room &r = it->second;

    if (r.mode != room_mode::ARENA) return std::nullopt;

    return r.arena;
}

bool room_manager::request_join_room(playerid pid, roomid rid) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (!r->is_private) return false;
    if (find_room_by_pid(pid) != nullptr) return false;

    return r->pending_requests.insert(pid).second;
}

bool room_manager::approve_join_request(roomid rid, playerid pid) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (!r->is_private) return false;
    if (!r->pending_requests.count(pid)) return false;
    if (find_room_by_pid(pid) != nullptr) return false;

    r->members.insert(pid);

    // only one of rooms can be joined
    clear_join_requests(pid);
    
    return true;
}

bool room_manager::remove_join_request(roomid rid, playerid pid) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (!r->is_private) return false;

    return r->pending_requests.erase(pid) != 0;
}

void room_manager::clear_join_requests(playerid pid) {
    for (auto &[rid, r] : rooms) r.pending_requests.erase(pid);
}

std::optional<std::vector<playerid>> room_manager::get_pending_requests(roomid rid) const {
    auto it = rooms.find(rid);

    if (it == rooms.end()) return std::nullopt;

    const room &r = it->second;

    if (!r.is_private) return std::nullopt;

    return std::vector<playerid>(
        r.pending_requests.begin(),
        r.pending_requests.end()
    );
}

std::optional<room_snapshot>
room_manager::get_room_snapshot(roomid rid) const {
    auto it = rooms.find(rid);

    if (it == rooms.end()) return std::nullopt;

    const room &r = it->second;

    return room_snapshot{
        room_info{
            r.rid,
            r.owner,
            r.name,
            r.is_private,
            r.mode,
            r.members.size(),
            r.players.size()
        },
        r.settings,
        r.current_game,
        std::vector<playerid>(r.members.begin(), r.members.end()),
        r.players,
        std::vector<playerid>(r.waiting_queue.begin(), r.waiting_queue.end()),
        get_arena_stats(rid)
    };
}

bool room_manager::change_room_mode(roomid rid, room_mode mode) {
    room *r = find_room_by_rid(rid);

    if (r == nullptr) return false;
    if (r->current_game.has_value()) return false;
    if (r->mode == room_mode::ARENA) return false;
    if (r->mode == mode) return false;

    r->mode = mode;

    r->players.clear();
    r->waiting_queue.clear();

    if (mode == room_mode::ARENA) r->arena = arena_stats{};

    return true;
}