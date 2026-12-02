#include "game.hpp"
#include <utility>
#include <vector>
#include <cstdint>
#include <string>

std::optional<gameid> game_manager::create_game(
    roomid rid,
    playerid p1,
    playerid p2,
    const game_settings &settings
) {
    if (p1 == p2) return std::nullopt;

    int m = settings.minutes;

    if (m != 1 && m != 3 && m != 5 && m != 10) return std::nullopt;

    for (const auto &[gid, g] : games) {
        if (g.rid == rid) return std::nullopt;

        if (g.white == p1 || g.black == p1 || 
            g.white == p2 || g.black == p2) return std::nullopt;
    }

    std::uniform_int_distribution<int> dist(0, 1);

    if (dist(rng) == 1) std::swap(p1, p2);

    gameid gid = curr_gid++;

    std::chrono::milliseconds duration = std::chrono::minutes(m);

    timestamp now = std::chrono::steady_clock::now();

    games.emplace(
        gid, game{
            gid,
            rid,
            settings,
            chess::Board{},
            p1,
            p2,
            duration,
            duration,
            now,
            now
        }
    );

    return gid;
}

std::optional<gameid> game_manager::create_training_game(
    playerid pid,
    color_preference color,
    int minutes,
    const training_settings &training_setting
) {
    if (minutes != 0 && minutes != 1 &&
        minutes != 3 && minutes != 5 &&
        minutes != 10)
        return std::nullopt;

    for (const auto &[gid, g] : games) {
        if (g.white == pid || g.black == pid) return std::nullopt;
    }

    if (color == color_preference::RANDOM) {
        std::uniform_int_distribution<int> dist(0, 1);

        color = dist(rng) ? color_preference::WHITE : color_preference::BLACK;
    }

    std::optional<playerid> white;
    std::optional<playerid> black;

    if (color == color_preference::WHITE) white = pid;
    else if (color == color_preference::BLACK) black = pid;
    else return std::nullopt;

    gameid gid = curr_gid++;

    std::chrono::milliseconds duration =std::chrono::minutes(minutes);

    timestamp now = std::chrono::steady_clock::now();

    games.emplace(
    gid, game{
            gid,
            std::nullopt,
            game_settings{minutes, false},
            chess::Board{},
            white,
            black,
            duration,
            duration,
            now,
            now,
            training_setting
        }
    );

    return gid;
}

game *game_manager::find_game_by_gid(gameid gid) {
    auto it = games.find(gid);

    if (it == games.end()) return nullptr;

    return &it->second;
}

move_result game_manager::make_move(
    gameid gid,
    std::optional<playerid> pid,
    uint64_t revision,
    const std::string &uci
) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return move_result::GAME_NOT_FOUND;

    if (g->result.has_value()) return move_result::GAME_FINISHED;

    if (g->revision != revision) return move_result::STALE_POSITION;

    bool is_white = g->board.sideToMove() == chess::Color::WHITE;

    if ((is_white ? g->white : g->black) != pid) return move_result::NOT_YOUR_TURN;

    auto &remaining = is_white ? g->white_time : g->black_time;

    timestamp now = std::chrono::steady_clock::now();

    auto elapsed = now - g->curr_turn_started_at;

    if (g->settings.minutes != 0 && elapsed >= remaining) {
        remaining = std::chrono::milliseconds(0);
    
        g->result = game_result{
            is_white
                ? game_outcome::BLACK_WIN
                : game_outcome::WHITE_WIN,
            game_end_reason::TIMEOUT
        };
    
        return move_result::TIMEOUT;
    }

    // generate all moves to check if a move is legal
    // not trusting client
    chess::Movelist moves;
    chess::movegen::legalmoves(moves, g->board);

    for (const auto &move : moves) {
        if (chess::uci::moveToUci(move) != uci) continue;

        // update the move and clock
        g->board.makeMove<true>(move);

        if (g->settings.minutes != 0) {
            // for precision
            remaining -= std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
        }

        g->curr_turn_started_at = now;

        g->history.push_back({
            move,
            g->white_time,
            g->black_time
        });

        if (g->draw_offer.has_value() && g->draw_offer != pid) g->draw_offer.reset();
        
        g->revision++;

        check_board_result(*g);

        return move_result::SUCCESS;
    }

    return move_result::ILLEGAL_MOVE;
} 

void game_manager::check_board_result(game &g) {
    // a game is ended already
    if (g.result.has_value()) return;

    chess::Movelist moves;
    chess::movegen::legalmoves(moves, g.board);

    if (moves.empty()) {
        if (g.board.inCheck()) {
            bool white_loses = g.board.sideToMove() == chess::Color::WHITE;

            g.result = game_result{
                white_loses
                    ? game_outcome::BLACK_WIN
                    : game_outcome::WHITE_WIN,
                game_end_reason::CHECKMATE
            };
        }
        else {
            g.result = game_result{
                game_outcome::DRAW,
                game_end_reason::STALEMATE
            };
        }

        return;
    }

    if (g.board.isInsufficientMaterial()) {
        g.result = game_result{
            game_outcome::DRAW,
            game_end_reason::INSUFFICIENT_MATERIAL
        };

        return;
    }

    if (g.board.isRepetition(4)) {
        g.result = game_result{
            game_outcome::DRAW,
            game_end_reason::FIVEFOLD_REPETITION
        };

        return;
    }

    if (g.board.halfMoveClock() >= 150) {
        g.result = game_result{
            game_outcome::DRAW,
            game_end_reason::SEVENTY_FIVE_MOVE_RULE
        };
    }
}

std::vector<gameid> game_manager::check_timeout() {
    std::vector<gameid> expired;

    timestamp now = std::chrono::steady_clock::now();

    for (auto &[gid, g] : games) {
        if (g.result.has_value()) continue;
        if (g.settings.minutes == 0) continue;

        bool is_white = g.board.sideToMove() == chess::Color::WHITE;

        auto &remaining = is_white ? g.white_time : g.black_time;

        auto elapsed = now - g.curr_turn_started_at;

        if (elapsed < remaining) continue;

        remaining = std::chrono::milliseconds(0);

        g.result = game_result{
            is_white
                ? game_outcome::BLACK_WIN
                : game_outcome::WHITE_WIN,
            game_end_reason::TIMEOUT
        };

        expired.emplace_back(gid);
    }

    return expired;
}

bool game_manager::resign(gameid gid, playerid pid) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;

    if (g->result.has_value()) return false;

    if (g->white != pid && g->black != pid) return false;

    bool white_resigns = g->white == pid;

    bool white_turn = g->board.sideToMove() == chess::Color::WHITE;

    auto &remaining = white_turn ? g->white_time : g->black_time;

    timestamp now = std::chrono::steady_clock::now();

    auto elapsed = now - g->curr_turn_started_at;

    if (g->settings.minutes != 0) {
        if (elapsed >= remaining) {
            remaining = std::chrono::milliseconds(0);

            g->result = game_result{
                white_turn
                    ? game_outcome::BLACK_WIN
                    : game_outcome::WHITE_WIN,
                game_end_reason::TIMEOUT
            };

            return true;
        }

        remaining -= std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    }

    g->result = game_result{
        white_resigns
            ? game_outcome::BLACK_WIN
            : game_outcome::WHITE_WIN,
        game_end_reason::RESIGNATION
    };

    return true;
}

bool game_manager::offer_draw(gameid gid, playerid pid) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;

    if (g->result.has_value()) return false;

    if (g->training.has_value()) return false;

    if (g->white != pid && g->black != pid) return false;

    if (g->draw_offer.has_value()) return false;

    g->draw_offer = pid;

    return true;
}

bool game_manager::respond_draw(gameid gid, playerid pid, bool accept) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;

    if (g->result.has_value()) return false;

    if (g->white != pid && g->black != pid) return false;

    if (!g->draw_offer.has_value()) return false;

    if (g->draw_offer == pid) return false;

    g->draw_offer.reset();

    if (!accept) return true;

    bool white_turn = g->board.sideToMove() == chess::Color::WHITE;

    auto &remaining = white_turn ? g->white_time : g->black_time;

    timestamp now = std::chrono::steady_clock::now();

    auto elapsed = now - g->curr_turn_started_at;

    if (g->settings.minutes != 0) {
        if (elapsed >= remaining) {
            remaining = std::chrono::milliseconds(0);

            g->result = game_result{
                white_turn
                    ? game_outcome::BLACK_WIN
                    : game_outcome::WHITE_WIN,
                game_end_reason::TIMEOUT
            };

            return true;
        }

        remaining -= std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    }

    g->result = game_result{
        game_outcome::DRAW,
        game_end_reason::DRAW_AGREEMENT
    };

    return true;
}

// a player can have purpose a move that does not capture to attain draw
bool game_manager::claim_draw(
    gameid gid,
    playerid pid,
    uint64_t revision,
    const std::optional<std::string> &uci
) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;

    if (g->result.has_value()) return false;

    if (g->revision != revision) return false;

    bool is_white = g->board.sideToMove() == chess::Color::WHITE;

    if ((is_white ? g->white : g->black) != pid) return false;

    auto &remaining = is_white ? g->white_time : g->black_time;

    timestamp now = std::chrono::steady_clock::now();

    auto elapsed = now - g->curr_turn_started_at;

    if (g->settings.minutes != 0 && elapsed >= remaining) {
        remaining = std::chrono::milliseconds(0);

        g->result = game_result{
            is_white
                ? game_outcome::BLACK_WIN
                : game_outcome::WHITE_WIN,
            game_end_reason::TIMEOUT
        };

        return true;
    }

    // a tmp board to validate the move
    chess::Board board = g->board;

    if (uci.has_value()) {
        chess::Movelist moves;
        chess::movegen::legalmoves(moves, board);

        bool found = false;

        for (const auto &move : moves) {
            if (chess::uci::moveToUci(move) != *uci)
                continue;

            board.makeMove<true>(move);

            found = true;
            break;
        }

        if (!found) return false;
    }

    std::optional<game_end_reason> reason;

    if (board.isRepetition(2)) reason = game_end_reason::THREEFOLD_REPETITION;
    else if (board.halfMoveClock() >= 100) reason = game_end_reason::FIFTY_MOVE_RULE;

    if (!reason.has_value()) return false;

    if (g->settings.minutes != 0) {
        remaining -= std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    }

    g->draw_offer.reset();

    g->result = game_result{
        game_outcome::DRAW,
        *reason
    };

    return true;
}