#pragma once

#include "room.hpp"

#include <chrono>
#include <optional>
#include <unordered_map>
#include <vector>
#include <random>

enum class matchmaking_type {
    RANDOM,
    RATED
};

struct matchmaking_request {
    playerid pid;

    matchmaking_type type;

    int minutes;

    std::optional<int> rating;

    timestamp queued_at;
};

struct matchmaking_result {
    playerid p1;
    playerid p2;

    game_settings settings;
};

class matchmaking_manager {
    std::unordered_map<playerid, matchmaking_request> requests;

    std::mt19937 rng{std::random_device{}()};

    // dynamic elo match making 
    // initially allow opponent at pA.elo ± 100 elo
    // increase as time elapsed with 50 elo a time every 10 sec
    // max elo diff = 500 to avoid a player be overpower by another player
    static constexpr int initial_rating_range = 100;
    static constexpr int rating_range_increment = 50;
    static constexpr int rating_range_interval = 10;
    static constexpr int max_rating_range = 500;

    // matchmaking related functions
    int get_rating_range(
        const matchmaking_request &request,
        timestamp now
    ) const;

    std::optional<playerid> find_random_opponent(
        const matchmaking_request &request
    );

    std::optional<playerid> find_rated_opponent(
        const matchmaking_request &request,
        timestamp now
    ) const;

public:
    // queue management
    bool join_queue(
        playerid pid,
        matchmaking_type type,
        int minutes,
        const std::optional<int> &rating = std::nullopt
    );
    bool leave_queue(playerid pid);

    // matchmaking
    std::vector<matchmaking_result> match_players();

    std::optional<matchmaking_request> get_request(
        playerid pid
    ) const;
};