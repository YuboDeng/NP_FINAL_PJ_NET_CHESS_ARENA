
#pragma once

#include "game.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <array>

enum class rating_category {
    BULLET = 0,
    BLITZ = 1,
    RAPID = 2
};

struct rating_record {
    int rating = 1200;
    uint64_t games_played = 0;
};

struct rating_profile {
    userid uid;

    // bullet blitz rapid
    std::array<rating_record, 3> records{};
};

struct rating_change {
    userid uid;

    int old_rating;
    int new_rating;
};

struct rating_result {
    rating_category category;

    rating_change white;
    rating_change black;
};

class rating_manager {
    std::unordered_map<userid, rating_profile> profiles;

    // Elo rating constants
    static constexpr int min_rating = 100;

    static constexpr int provisional_games = 30;
    static constexpr int high_rating_threshold = 2400;

    static constexpr int provisional_k = 40;
    static constexpr int normal_k = 32;
    static constexpr int high_rating_k = 16;

    static constexpr double rating_scale = 400.0;

    int get_k_factor(const rating_record &record) const;
    double get_expected_score(
        int rating,
        int opponent_rating
    ) const;

    int calculate_rating(
        const rating_record &record,
        int opponent_rating,
        double actual_score
    ) const;

public:
    std::optional<rating_category> get_category(
        int minutes
    ) const;

    // app -> rating mgr
    bool load_profile(const rating_profile &profile);
    bool remove_profile(userid uid);

    // rating mgr -> app
    std::optional<rating_profile> get_profile(userid uid) const;
    std::optional<rating_record> get_rating(userid uid, rating_category category) const;

    std::optional<rating_result> settle_rating(
        userid white,
        userid black,
        int minutes,
        game_outcome outcome
    );
};