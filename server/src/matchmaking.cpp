#include "matchmaking.hpp"
#include <algorithm>
#include <cmath>  
#include <cstdlib>

bool matchmaking_manager::join_queue(
    playerid pid,
    matchmaking_type type,
    int minutes,
    const std::optional<int> &rating
) {
    if (requests.count(pid)) return false;

    if (type != matchmaking_type::RANDOM &&
        type != matchmaking_type::RATED)
        return false;

    if (minutes != 1 && minutes != 3 &&
        minutes != 5 && minutes != 10)
        return false;

    if (type == matchmaking_type::RATED && !rating.has_value()) return false;

    requests.emplace(
        pid, matchmaking_request{
            pid,
            type,
            minutes,
            type == matchmaking_type::RATED
                ? rating
                : std::nullopt,
            std::chrono::steady_clock::now()
        }
    );

    return true;
}

bool matchmaking_manager::leave_queue(playerid pid) {
    return requests.erase(pid) != 0;
}


// find if a player is queued
// also able to query queue time
// provide client with their req
std::optional<matchmaking_request>
matchmaking_manager::get_request(playerid pid) const {
    auto it = requests.find(pid);

    if (it == requests.end()) return std::nullopt;

    return it->second;
}

std::optional<playerid> matchmaking_manager::find_random_opponent(
    const matchmaking_request &request
) {
    if (request.type != matchmaking_type::RANDOM) return std::nullopt;

    std::vector<playerid> candidates;

    for (const auto &[pid, r] : requests) {
        if (pid == request.pid) continue;

        if (r.type != request.type) continue;

        if (r.minutes != request.minutes) continue;

        candidates.emplace_back(pid);
    }

    if (candidates.empty()) return std::nullopt;

    // randomize selection
    std::uniform_int_distribution<std::size_t> dist(
        0, candidates.size() - 1
    );

    return candidates[dist(rng)];
}

int matchmaking_manager::get_rating_range(
    const matchmaking_request &request,
    timestamp now
) const {
    auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - request.queued_at).count();

    // default R(t) = min (500, 100 + 50 * floor(t / 10))
    int steps = static_cast<int>(std::floor(static_cast<double>(elapsed) / rating_range_interval));

    return std::min(max_rating_range, initial_rating_range + rating_range_increment * steps);
}

std::optional<playerid> matchmaking_manager::find_rated_opponent(
    const matchmaking_request &request,
    timestamp now
) const {
    if (request.type != matchmaking_type::RATED) return std::nullopt;

    if (!request.rating.has_value()) return std::nullopt;

    int range = get_rating_range(request, now);

    const matchmaking_request *best = nullptr;

    long long best_diff = 0;

    for (const auto &[pid, r] : requests) {
        if (pid == request.pid) continue;

        if (r.type != request.type) continue;

        if (r.minutes != request.minutes) continue;

        if (!r.rating.has_value()) continue;

        long long diff = std::abs(
            static_cast<long long>(*request.rating) - *r.rating
        );

        if (diff > range) continue;

        if (diff > get_rating_range(r, now)) continue;

        if (best == nullptr ||
            diff < best_diff ||
            (diff == best_diff && r.queued_at < best->queued_at) ||
            (diff == best_diff && r.queued_at == best->queued_at &&
             r.pid < best->pid)) {

            best = &r;
            best_diff = diff;
        }
    }

    if (best == nullptr) return std::nullopt;

    return best->pid;
}

std::vector<matchmaking_result>
matchmaking_manager::match_players() {
    std::vector<matchmaking_result> results;

    // smaller pid first for tie breaking
    std::vector<playerid> order;
    
    order.reserve(requests.size());

    for (const auto &[pid, r] : requests) {
        order.emplace_back(pid);
    }

    // prioritize players who have waited longer
    std::sort(
        order.begin(),
        order.end(),
        [this](playerid a, playerid b) {
            const auto &ra = requests.at(a);
            const auto &rb = requests.at(b);

            if (ra.queued_at != rb.queued_at)
                return ra.queued_at < rb.queued_at;

            return a < b;
        }
    );

    timestamp now = std::chrono::steady_clock::now();

    for (playerid pid : order) {
        auto it = requests.find(pid);

        if (it == requests.end()) continue;

        const auto &request = it->second;

        std::optional<playerid> opponent;

        if (request.type == matchmaking_type::RANDOM) opponent = find_random_opponent(request);
        else  opponent = find_rated_opponent(request, now);
        

        if (!opponent.has_value()) continue;

        results.push_back({
            pid,
            *opponent,
            game_settings{
                request.minutes,
                request.type == matchmaking_type::RATED
            }
        });

        requests.erase(pid);
        requests.erase(*opponent);
    }

    return results;
}