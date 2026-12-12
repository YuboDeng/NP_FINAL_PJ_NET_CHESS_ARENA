#include "game.hpp"
#include <utility>

std::optional<gameid> game_manager::create_game(
    std::optional<roomid> rid,
    playerid p1,
    playerid p2,
    const game_settings &settings
) {
    if (p1 == p2) return std::nullopt;

    int m = settings.minutes;

    if (m != 1 && m != 3 && m != 5 && m != 10) return std::nullopt;

    for (const auto &[gid, g] : games) {
        if (rid.has_value() && g.rid == rid) return std::nullopt;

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
    if (training_setting.difficulty < 0 ||
        training_setting.difficulty > 20)
        return std::nullopt;
    
    if (training_setting.mode != training_mode::CHALLENGE &&
        training_setting.mode != training_mode::ASSISTED)
        return std::nullopt;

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

    timestamp now = std::chrono::steady_clock::now();

    if (settle_timeout(*g, now)) return move_result::TIMEOUT;

    // generate all moves to check if a move is legal
    // not trusting client
    chess::Movelist moves;
    chess::movegen::legalmoves(moves, g->board);

    for (const auto &move : moves) {
        if (chess::uci::moveToUci(move) != uci) continue;

        // update the move and clock
        update_clock(*g, now);

        g->board.makeMove<true>(move);


        g->history.push_back({
            move,
            g->white_time,
            g->black_time
        });

        if (g->draw_offer.has_value() && g->draw_offer != pid) g->draw_offer.reset();
        
        g->revision++;

        check_board_result(*g);

        if (g->result.has_value()) g->draw_offer.reset();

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
                white_loses? 
                    game_outcome::BLACK_WIN : game_outcome::WHITE_WIN,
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

    if (has_insufficient_material(g.board, chess::Color::WHITE) &&
        has_insufficient_material(g.board, chess::Color::BLACK)) {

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
        if (settle_timeout(g, now)) expired.emplace_back(gid);
    }

    return expired;
}

bool game_manager::resign(gameid gid, playerid pid) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;

    if (g->result.has_value()) return false;

    if (g->white != pid && g->black != pid) return false;

    chess::Color winner = g->white == pid ? 
        chess::Color::BLACK : chess::Color::WHITE;

    timestamp now = std::chrono::steady_clock::now();

    if (settle_timeout(*g, now)) return true;

    update_clock(*g, now);

    g->draw_offer.reset();

    g->result = game_result{
        has_insufficient_material(g->board, winner)? 
            game_outcome::DRAW : winner == chess::Color::WHITE? 
            game_outcome::WHITE_WIN : game_outcome::BLACK_WIN,
    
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

    timestamp now = std::chrono::steady_clock::now();

    if (settle_timeout(*g, now)) return true;

    update_clock(*g, now);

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

    timestamp now = std::chrono::steady_clock::now();

    if (settle_timeout(*g, now)) return true;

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

    update_clock(*g, now);

    g->draw_offer.reset();

    g->result = game_result{
        game_outcome::DRAW,
        *reason
    };

    return true;
}

std::optional<gameid> game_manager::disconnect_forfeit(playerid pid, timestamp deadline) {
    if (deadline > std::chrono::steady_clock::now()) return std::nullopt;

    for (auto &[gid, g] : games) {
        if (g.result.has_value()) continue;

        if (g.white != pid && g.black != pid) continue;

        if (deadline < g.curr_turn_started_at) return std::nullopt;

        bool white_disconnected = g.white == pid;

        if (settle_timeout(g, deadline)) return gid;

        update_clock(g, deadline);

        g.result = game_result{
            white_disconnected
                ? game_outcome::BLACK_WIN
                : game_outcome::WHITE_WIN,
            game_end_reason::DISCONNECT
        };

        g.draw_offer.reset();

        return gid;
    }

    return std::nullopt;
}

std::optional<game_snapshot> game_manager::get_game_snapshot(gameid gid) const {
    auto it = games.find(gid);

    if (it == games.end()) return std::nullopt;

    const game &g = it->second;

    bool white_turn = g.board.sideToMove() == chess::Color::WHITE;

    auto white_time = g.white_time;
    auto black_time = g.black_time;

    auto &remaining = white_turn ? white_time : black_time;

    remaining = get_remaining_time(g, std::chrono::steady_clock::now());

    return game_snapshot{
        g.gid,
        g.rid,
        g.settings,
        g.white,
        g.black,
        g.board.getFen(),
        white_turn,
        white_time,
        black_time,
        g.revision,
        g.training,
        g.draw_offer,
        g.result,
        g.game_started_at
    };
}

std::optional<std::vector<move_record>>
game_manager::get_game_history(gameid gid) const {
    auto it = games.find(gid);

    if (it == games.end()) return std::nullopt;

    return it->second.history;
}

std::optional<gameid> game_manager::find_game_by_pid(playerid pid) const {
    for (const auto &[gid, g] : games) {
        if (g.result.has_value()) continue;

        if (g.white == pid || g.black == pid) return gid;
    }

    return std::nullopt;
}

bool game_manager::remove_game(gameid gid) {
    auto it = games.find(gid);

    if (it == games.end()) return false;

    if (!it->second.result.has_value()) return false;

    games.erase(it);

    return true;
}

bool game_manager::abort_game(gameid gid) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;

    if (g->result.has_value()) return false;

    update_clock(*g, std::chrono::steady_clock::now());

    g->draw_offer.reset();

    g->result = game_result{
        game_outcome::ABORTED,
        game_end_reason::ABORTED
    };

    return true;
}

bool game_manager::undo_move(gameid gid, playerid pid, uint64_t revision) {
    game *g = find_game_by_gid(gid);

    if (g == nullptr) return false;
    if (g->result.has_value()) return false;
    if (g->revision != revision) return false;

    if (!g->training.has_value()) return false;

    if (g->training->mode != training_mode::ASSISTED) return false;

    if (g->white != pid && g->black != pid) return false;

    bool is_white = g->white == pid;

    bool white_turn = g->board.sideToMove() == chess::Color::WHITE;

    std::size_t count = is_white == white_turn ? 2 : 1;

    if (g->history.size() < count) return false;

    if (is_timeout(*g, std::chrono::steady_clock::now())) return false;

    for (std::size_t i = 0; i < count; i++) {
        g->board.unmakeMove(g->history.back().move);
        g->history.pop_back();
    }

    if (g->history.empty()) {
        g->white_time = std::chrono::minutes(g->settings.minutes);

        g->black_time = std::chrono::minutes(g->settings.minutes);
    }
    else {
        const auto &record = g->history.back();

        g->white_time = record.white_time;
        g->black_time = record.black_time;
    }

    g->curr_turn_started_at = std::chrono::steady_clock::now();

    g->revision++;

    return true;
}

bool game_manager::can_request_assistance(gameid gid, playerid pid, uint64_t revision) const {
    auto it = games.find(gid);

    if (it == games.end()) return false;

    const game &g = it->second;

    if (g.result.has_value()) return false;

    if (g.revision != revision) return false;

    if (!g.training.has_value()) return false;

    if (g.training->mode != training_mode::ASSISTED) return false;

    bool white_turn = g.board.sideToMove() == chess::Color::WHITE;

    if ((white_turn ? g.white : g.black) != pid) return false;

    if (is_timeout(g, std::chrono::steady_clock::now())) return false;

    return true;
}

bool game_manager::is_timeout(const game &g, timestamp now) const {
    if (g.result.has_value()) return false;

    if (g.settings.minutes == 0) return false;

    return get_remaining_time(g, now) == std::chrono::milliseconds(0);
}

void game_manager::update_clock(game &g, timestamp now) {
    if (g.result.has_value()) return;

    bool white_turn = g.board.sideToMove() == chess::Color::WHITE;

    auto &remaining = white_turn ? g.white_time : g.black_time;

    remaining = get_remaining_time(g, now);

    g.curr_turn_started_at = now;
}

bool game_manager::settle_timeout(game &g, timestamp now) {
    if (!is_timeout(g, now)) return false;

    chess::Color winner = ~g.board.sideToMove();

    update_clock(g, now);

    g.result = game_result{
        has_insufficient_material(g.board, winner)? 
        game_outcome::DRAW
            : winner == chess::Color::WHITE?
                game_outcome::WHITE_WIN : game_outcome::BLACK_WIN,

        game_end_reason::TIMEOUT
    };

    g.draw_offer.reset();

    return true;
}

std::chrono::milliseconds game_manager::get_remaining_time(const game &g, timestamp now) const {
    bool white_turn = g.board.sideToMove() == chess::Color::WHITE;

    const auto &remaining = white_turn ? g.white_time : g.black_time;

    if (g.result.has_value() || g.settings.minutes == 0) return remaining;

    auto elapsed = now - g.curr_turn_started_at;

    if (elapsed >= remaining) return std::chrono::milliseconds(0);

    return remaining - std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
}

bool game_manager::has_insufficient_material(
    const chess::Board &board,
    chess::Color color
) const {
    using chess::PieceType;

    // pawn, rook or queen
    if (board.pieces(PieceType::PAWN, color) ||
        board.pieces(PieceType::ROOK, color) ||
        board.pieces(PieceType::QUEEN, color))
        return false;

    // knight
    if (board.pieces(PieceType::KNIGHT, color)) {
        if (board.us(color).count() > 2) return false;

        chess::Color opponent = ~color;

        return !board.pieces(PieceType::PAWN, opponent) &&
               !board.pieces(PieceType::KNIGHT, opponent) &&
               !board.pieces(PieceType::BISHOP, opponent) &&
               !board.pieces(PieceType::ROOK, opponent);
    }

    // bishop
    if (board.pieces(PieceType::BISHOP, color)) {
        if (board.pieces(PieceType::PAWN) ||
            board.pieces(PieceType::KNIGHT))
            return false;

        auto bishops = board.pieces(PieceType::BISHOP);

        chess::Square first(bishops.pop());

        while (bishops) {
            chess::Square sq(bishops.pop());

            if (!chess::Square::same_color(first, sq)) return false;
        }

        return true;
    }

    // bare king
    return true;
}