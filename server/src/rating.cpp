#include "rating.hpp"
#include <cmath>
#include <algorithm>
#include <limits>
#include <stdexcept>

// k is the coeff to ctl rating change
int rating_manager::get_k_factor(const rating_record &record) const {
    if (record.games_played < provisional_games) return provisional_k;

    if (record.rating >= high_rating_threshold) return high_rating_k;

    return normal_k;
}

double rating_manager::get_expected_score(int rating, int opponent_rating) const {
    double diff = static_cast<double>(opponent_rating) - rating;
    
    // UPDATE LIKE ML 
    // E = 1/ 1+10^(diff/400)
    // R' = R + K(S - E)  
    return 1.0 / (1.0 + std::pow(10.0, diff / rating_scale));
}

int rating_manager::calculate_rating(
    const rating_record &record,
    int opponent_rating,
    double actual_score
) const {
    int k = get_k_factor(record);

    double expected_score = get_expected_score(
        record.rating,
        opponent_rating
    );

    double new_rating = std::clamp(
        record.rating + k * (actual_score - expected_score),
        static_cast<double>(min_rating),
        static_cast<double>(std::numeric_limits<int>::max())
    );
    
    return static_cast<int>(std::lround(new_rating));
}

std::optional<rating_category>
rating_manager::get_category(int minutes) const {
    switch (minutes) {
        case 1: return rating_category::BULLET;

        case 3:
        case 5: return rating_category::BLITZ;

        case 10: return rating_category::RAPID;

        default: return std::nullopt;
    }
}

bool rating_manager::load_profile(const rating_profile &profile) {
    for (const auto &record : profile.records) {
        if (record.rating < min_rating) return false;
    }

    return profiles.emplace(profile.uid, profile).second;
}

bool rating_manager::remove_profile(userid uid) {
    return profiles.erase(uid) != 0;
}

std::optional<rating_profile>
rating_manager::get_profile(userid uid) const {
    auto it = profiles.find(uid);

    if (it == profiles.end()) return std::nullopt;

    return it->second;
}

std::optional<rating_record> rating_manager::get_rating(
    userid uid,
    rating_category category
) const {
    auto it = profiles.find(uid);

    if (it == profiles.end()) return std::nullopt;

    auto index = static_cast<std::size_t>(category);

    if (index >= it->second.records.size()) return std::nullopt;

    return it->second.records[index];
}

std::optional<rating_result>
rating_manager::settle_rating(
    userid white,
    userid black,
    int minutes,
    game_outcome outcome
) {
    if (white == black) return std::nullopt;

    auto category = get_category(minutes);

    if (!category.has_value()) return std::nullopt;

    auto wit = profiles.find(white);
    auto bit = profiles.find(black);

    if (wit == profiles.end() || bit == profiles.end()) return std::nullopt;

    double white_score;

    switch (outcome) {
        case game_outcome::WHITE_WIN:
            white_score = 1.0;
            break;

        case game_outcome::BLACK_WIN:
            white_score = 0.0;
            break;

        case game_outcome::DRAW:
            white_score = 0.5;
            break;

        default:
            return std::nullopt;
    }

    double black_score = 1.0 - white_score;

    auto index = static_cast<std::size_t>(*category);

    auto &wr = wit->second.records[index];
    auto &br = bit->second.records[index];

    int new_white = calculate_rating(wr, br.rating, white_score);
    int new_black = calculate_rating(br, wr.rating, black_score);

    if (wr.games_played == std::numeric_limits<uint64_t>::max() ||
        br.games_played == std::numeric_limits<uint64_t>::max())
        return std::nullopt;

    rating_result result{
        *category,
        {white, wr.rating, new_white},
        {black, br.rating, new_black}
    };

    wr.rating = new_white;
    br.rating = new_black;

    wr.games_played++;
    br.games_played++;

    return result;
}