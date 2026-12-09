#pragma once

#include <optional>
#include <string>
#include <vector>

#include "chess.hpp"

namespace ncc {

inline const std::string START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

// Find the legal move whose UCI string equals uci (network input is never trusted).
std::optional<chess::Move> find_legal(const chess::Board &board, const std::string &uci);
bool apply_uci(chess::Board &board, const std::string &uci);
std::vector<std::string> legal_ucis(const chess::Board &board);
std::string to_san(const chess::Board &board, const std::string &uci);

// Premove check: is uci a legal move for `color` if it were that side's turn now
// (opponent pieces stay where they are). Used only for early filtering; the move is
// checked again against the real position before it is sent.
bool premove_plausible(const chess::Board &board, chess::Color color, const std::string &uci);

// ASCII board, white at the bottom unless flip. Optional highlight of last move.
std::string render_board(const chess::Board &board, bool flip, const std::string &last_uci = "");

// "white_win" / "black_win" / "draw" / "" (ongoing), plus a reason, from the local board.
std::pair<std::string, std::string> local_game_over(const chess::Board &board);

std::string format_ms(long long ms);

}  // namespace ncc
