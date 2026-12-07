#include "controller.hpp"
namespace netchess::client{
namespace{
bool syntax(const std::string& u){
    if(u.size()!=4&&u.size()!=5)return false;
    for(int i:{0,2})if(u[i]<'a'||u[i]>'h'||u[i+1]<'1'||u[i+1]>'8')return false;
    return u.substr(0,2)!=u.substr(2,2)&&(u.size()==4||std::string("qrbn").find(u[4])!=std::string::npos);
}
}
void Controller::reset(){pending_.reset();premove_.reset();model_.reset();ack_=nullptr;next_sync_=Clock::now();}
bool Controller::connect(const std::string& host,std::uint16_t port){
    reset();bool ok=transport_.connect(host,port);deadline_=Clock::now()+std::chrono::seconds(10);
    status_=ok?(state()==Transport::State::Connected?"Connected":"Connecting"):transport_.error();return ok;
}
void Controller::disconnect(){transport_.close();reset();status_="Disconnected";}
void Controller::fail(const std::string& s){transport_.close(s);reset();status_=s;}
bool Controller::request(Json j){
    if(state()!=Transport::State::Connected||pending_){status_="Not connected or awaiting ACK";return false;}
    if(!j.is_object()||!j.contains("type")||!j["type"].is_string())return false;
    auto t=j["type"].get<std::string>();
    if(t.empty()||is_event(t)||t=="error")return false;
    if(!model_.pid&&t!="guest_login"){status_="Login first";return false;}
    // Do not send account secrets over current plaintext guest-only protocol.
    if(j.contains("password")||j.contains("token")||j.contains("resume_token")||t=="login"||t=="register"){status_="Account wire API not available";return false;}
    try{if(!transport_.queue(j.dump()+"\n")){status_="TX limit";return false;}}
    catch(const Json::exception&){status_="Invalid request";return false;}
    pending_=Pending{t,Clock::now()+std::chrono::seconds(15)};status_="Waiting: "+t;return true;
}
void Controller::process(const Json& j){
    if(!j.is_object()||!j.contains("type")||!j["type"].is_string())throw std::runtime_error("Invalid envelope");
    auto t=j["type"].get<std::string>();
    if(is_event(t)){
        auto old=model_.gid;model_.event(j);if(old!=model_.gid||t=="game_finished")premove_.reset();return;
    }
    if(!pending_||(t!=pending_->type&&t!="error")||!j.contains("success")||!j["success"].is_boolean())throw std::runtime_error("Unexpected ACK");
    auto kind=pending_->type;pending_.reset();ack_=j;model_.ack(j);
    status_=j.value("success",false)?kind+": OK":kind+": "+j.value("error",std::string("failed"));
    if(kind=="logout"||kind=="leave_room"||kind=="leave_seat"||kind=="undo_move")premove_.reset();
    if(!j.value("success",false)&&(kind=="get_game_state"||kind=="get_game_history"))next_sync_=Clock::now()+std::chrono::seconds(1);
}
bool Controller::move(const std::string& u,bool allow){
    if(!syntax(u)||!model_.playing()||!model_.gid||!model_.game.value("result",Json(nullptr)).is_null()){status_="Not a playable move";return false;}
    if(!model_.my_turn()){
        if(!allow)return false;
        premove_=Premove{*model_.gid,u};status_="Premove: "+u;return true;
    }
    auto b=from_fen(model_.game.value("fen",std::string()));auto r=id(model_.game,"revision");
    if(!b||!r||!legal_uci(*b,u)){status_="Illegal move";return false;}
    return request({{"type","make_move"},{"gid",*model_.gid},{"revision",*r},{"uci",u}});
}
void Controller::sync(){
    if(pending_||!model_.gid||Clock::now()<next_sync_)return;
    if(!model_.game.is_object()){
        request({{"type","get_game_state"},{"gid",*model_.gid}});next_sync_=Clock::now()+std::chrono::milliseconds(300);
    }else if(!model_.synced()&&model_.game.value("result",Json(nullptr)).is_null()){
        auto r=id(model_.game,"revision");bool ahead=model_.history_rev&&r&&*model_.history_rev>*r;
        request({{"type",ahead?"get_game_state":"get_game_history"},{"gid",*model_.gid}});next_sync_=Clock::now()+std::chrono::milliseconds(300);
    }
}
void Controller::tick(){
    auto before=state();if(before==Transport::State::Closed)return;
    auto frames=transport_.pump();
    try{for(auto& f:frames)process(Json::parse(f));}
    catch(const std::exception&){fail("Invalid server message / unsafe ACK; connection closed");return;}
    if(state()==Transport::State::Closed){status_=transport_.error();reset();return;}
    if(before==Transport::State::Connecting&&state()==Transport::State::Connected)status_="Connected";
    if(state()==Transport::State::Connecting&&Clock::now()>=deadline_){fail("Connect timeout");return;}
    if(pending_&&Clock::now()>=pending_->deadline){fail("ACK timeout; outcome unknown; reconnect as new guest");return;}
    if(premove_&&premove_->gid!=model_.gid)premove_.reset();
    if(premove_&&model_.my_turn()&&!pending_){auto u=premove_->uci;premove_.reset();move(u,false);}
    sync();
}
}
