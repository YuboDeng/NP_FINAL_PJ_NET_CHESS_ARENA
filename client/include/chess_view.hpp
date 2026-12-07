#pragma once
#include "model.hpp"
#include "chess.hpp"
#include <vector>
namespace netchess::client {
std::optional<chess::Move> legal_uci(const chess::Board&,const std::string&);
std::vector<std::string> legal_moves(const chess::Board&);
std::optional<chess::Board> from_fen(const std::string&);
class Analysis{
    chess::Board board_;
    std::vector<chess::Move> variation_;
    std::size_t cursor_=0;
public:
    bool load(const Json&,std::size_t);
    bool move(const std::string&);
    bool undo();
    bool redo();
    const chess::Board& board()const{return board_;}
};
}
