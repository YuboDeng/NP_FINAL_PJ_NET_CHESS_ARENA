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
};