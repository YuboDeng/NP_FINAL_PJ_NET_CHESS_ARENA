#include "chess_util.hpp"

#include <cstdio>
#include <sstream>

namespace ncc {

std::optional<chess::Move> find_legal(const chess::Board &board, const std::string &uci) {
    chess::Movelist moves;
    chess::movegen::legalmoves(moves, board);
    for (const auto &m : moves) {
        if (chess::uci::moveToUci(m) == uci) return m;
    }
    return std::nullopt;
}

bool apply_uci(chess::Board &board, const std::string &uci) {
    auto m = find_legal(board, uci);
    if (!m) return false;
    board.makeMove(*m);
    return true;
}

std::vector<std::string> legal_ucis(const chess::Board &board) {
    chess::Movelist moves;
    chess::movegen::legalmoves(moves, board);
    std::vector<std::string> out;
    for (const auto &m : moves) out.push_back(chess::uci::moveToUci(m));
    return out;
}

std::string to_san(const chess::Board &board, const std::string &uci) {
    auto m = find_legal(board, uci);
    if (!m) return uci;
    return chess::uci::moveToSan(board, *m);
}

bool premove_plausible(const chess::Board &board, chess::Color color, const std::string &uci) {
    if (uci.size() < 4 || uci.size() > 5) return false;
    if (board.sideToMove() == color) return find_legal(board, uci).has_value();
    chess::Board b = board;
    b.makeNullMove();
    if (find_legal(b, uci)) return true;
    // A capture-to-be: the target square may be empty now but the opponent could
    // move a piece there, so pawn diagonal steps are allowed loosely.
    chess::Square from(std::string_view(uci).substr(0, 2));
    auto piece = b.at<chess::Piece>(from);
    if (piece == chess::Piece::NONE || piece.color() != color) return false;
    if (piece.type() != chess::PieceType::PAWN) return false;
    int df = uci[2] - uci[0];
    int dr = uci[3] - uci[1];
    int dir = color == chess::Color::WHITE ? 1 : -1;
    return (df == 1 || df == -1) && dr == dir;
}

std::string render_board(const chess::Board &board, bool flip, const std::string &last_uci) {
    std::ostringstream os;
    std::string from = last_uci.size() >= 4 ? last_uci.substr(0, 2) : "";
    std::string to = last_uci.size() >= 4 ? last_uci.substr(2, 2) : "";
    for (int r = 0; r < 8; ++r) {
        int rank = flip ? r : 7 - r;
        os << (rank + 1) << " ";
        for (int c = 0; c < 8; ++c) {
            int file = flip ? 7 - c : c;
            std::string sq{static_cast<char>('a' + file), static_cast<char>('1' + rank)};
            auto p = board.at<chess::Piece>(chess::Square(file + rank * 8));
            std::string s = static_cast<std::string>(p);
            bool mark = sq == from || sq == to;
            os << (mark ? '[' : ' ') << s << (mark ? ']' : ' ');
        }
        os << "\n";
    }
    os << "  ";
    for (int c = 0; c < 8; ++c) os << ' ' << static_cast<char>('a' + (flip ? 7 - c : c)) << ' ';
    os << "\n";
    return os.str();
}

std::pair<std::string, std::string> local_game_over(const chess::Board &board) {
    auto [reason, result] = board.isGameOver();
    if (result == chess::GameResult::NONE) return {"", ""};
    std::string r;
    switch (reason) {
        case chess::GameResultReason::CHECKMATE: r = "checkmate"; break;
        case chess::GameResultReason::STALEMATE: r = "stalemate"; break;
        case chess::GameResultReason::INSUFFICIENT_MATERIAL: r = "insufficient_material"; break;
        case chess::GameResultReason::FIFTY_MOVE_RULE: r = "fifty_move_rule"; break;
        case chess::GameResultReason::THREEFOLD_REPETITION: r = "threefold_repetition"; break;
        default: r = "other"; break;
    }
    if (result == chess::GameResult::DRAW) return {"draw", r};
    // LOSE is from the side to move.
    bool white_lost = board.sideToMove() == chess::Color::WHITE;
    return {white_lost ? "black_win" : "white_win", r};
}

std::string format_ms(long long ms) {
    if (ms < 0) ms = 0;
    long long s = ms / 1000;
    char buf[32];
    if (ms < 10000) std::snprintf(buf, sizeof buf, "%lld.%lld", s, (ms % 1000) / 100);
    else std::snprintf(buf, sizeof buf, "%lld:%02lld", s / 60, s % 60);
    return buf;
}

}  // namespace ncc
