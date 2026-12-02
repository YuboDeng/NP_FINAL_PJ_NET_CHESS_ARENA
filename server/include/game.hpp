#pragma once

#include "room.hpp"
#include "chess.hpp"

#include <chrono>
#include <optional>
#include <unordered_map>
#include <random>

enum class training_mode {
    CHALLENGE,
    ASSISTED
};

enum class color_preference {
    WHITE,
    BLACK,
    RANDOM
};

struct training_settings {
    training_mode mode;
    int difficulty;
};

enum class move_result {
    SUCCESS,
    GAME_NOT_FOUND,
    STALE_POSITION,
    NOT_YOUR_TURN,
    ILLEGAL_MOVE,
    TIMEOUT,
    GAME_FINISHED
};

struct move_record {
    chess::Move move;

    std::chrono::milliseconds white_time;
    std::chrono::milliseconds black_time;
};

enum class game_outcome {
    WHITE_WIN,
    BLACK_WIN,
    DRAW,
    ABORTED
};

enum class game_end_reason {
    CHECKMATE,
    STALEMATE,
    INSUFFICIENT_MATERIAL,
    THREEFOLD_REPETITION,
    FIVEFOLD_REPETITION,
    FIFTY_MOVE_RULE,
    SEVENTY_FIVE_MOVE_RULE,
    RESIGNATION,
    TIMEOUT,
    DRAW_AGREEMENT,
    DISCONNECT,
    ABORTED
};

struct game_result {
    game_outcome outcome;
    game_end_reason reason;
};

struct game {
    // an ai practice will not happen in a room
    gameid gid;
    std::optional<roomid> rid;

    game_settings settings;
    chess::Board board;

    std::optional<playerid> white;
    std::optional<playerid> black;

    std::chrono::milliseconds white_time;
    std::chrono::milliseconds black_time;

    timestamp curr_turn_started_at;
    timestamp game_started_at;

    std::optional<training_settings> training = std::nullopt;

    std::vector<move_record> history{};

    // revision to prevent race condition
    uint64_t revision = 0;

    std::optional<playerid> draw_offer = std::nullopt;
    std::optional<game_result> result = std::nullopt;
};

class game_manager {
    gameid curr_gid = 0;
    std::unordered_map<gameid, game> games;

    // random number genarator : 
    // random device obtains a random seed
    // MT engine
    std::mt19937 rng{std::random_device{}()};

    game *find_game_by_gid(gameid gid);

    void check_board_result(game &g);
public:
    std::optional<gameid> create_game(
        roomid rid,
        playerid p1,
        playerid p2,
        const game_settings &settings
    );

    std::optional<gameid> create_training_game(
        playerid pid,
        color_preference color,
        int minutes,
        const training_settings &training_setting
    );

    move_result make_move(
        gameid gid,
        std::optional<playerid> pid,
        uint64_t exp_revision,
        const std::string &uci
    );
    
    bool resign(gameid gid, playerid pid);
    bool offer_draw(gameid gid, playerid pid);
    bool respond_draw(gameid gid, playerid pid, bool accept);
    bool claim_draw(
        gameid gid,
        playerid pid,
        uint64_t revision,
        const std::optional<std::string> &uci = std::nullopt
    );

    // application bridge
    std::vector<gameid> check_timeout();
};