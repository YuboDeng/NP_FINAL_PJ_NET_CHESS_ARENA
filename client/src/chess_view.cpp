#include "chess_view.hpp"
namespace netchess::client{
std::optional<chess::Move> legal_uci(const chess::Board& b,const std::string& u){
    chess::Movelist moves;chess::movegen::legalmoves(moves,b);
    for(auto m:moves)if(chess::uci::moveToUci(m)==u)return m;return {};
}
std::vector<std::string> legal_moves(const chess::Board& b){
    chess::Movelist moves;chess::movegen::legalmoves(moves,b);std::vector<std::string> v;
    for(auto m:moves)v.push_back(chess::uci::moveToUci(m));return v;
}
std::optional<chess::Board> from_fen(const std::string& f){
    // Reject malformed or missing king placements before invoking vendored parser.
    auto end=f.find(' ');if(end==std::string::npos)return {};
    auto p=f.substr(0,end);int rank=1,files=0,w=0,k=0;
    for(char c:p){
        if(c=='/'){if(files!=8)return {};files=0;++rank;}
        else if(c>='1'&&c<='8')files+=c-'0';
        else if(std::string("PNBRQKpnbrqk").find(c)!=std::string::npos){++files;w+=c=='K';k+=c=='k';}
        else return {};
        if(files>8)return {};
    }
    if(rank!=8||files!=8||w!=1||k!=1)return {};
    chess::Board b;if(!b.setFen(f))return {};return b;
}
bool Analysis::load(const Json& h,std::size_t ply){
    if(!h.is_array()||ply>h.size())return false;chess::Board b;
    try{for(std::size_t i=0;i<ply;++i){auto m=legal_uci(b,h[i].at("uci").get<std::string>());if(!m)return false;b.makeMove<true>(*m);}}
    catch(const Json::exception&){return false;}
    board_=std::move(b);variation_.clear();cursor_=0;return true;
}
bool Analysis::move(const std::string& u){auto m=legal_uci(board_,u);if(!m)return false;variation_.resize(cursor_);variation_.push_back(*m);board_.makeMove<true>(*m);++cursor_;return true;}
bool Analysis::undo(){if(!cursor_)return false;board_.unmakeMove(variation_[--cursor_]);return true;}
bool Analysis::redo(){if(cursor_>=variation_.size())return false;board_.makeMove<true>(variation_[cursor_++]);return true;}
}
