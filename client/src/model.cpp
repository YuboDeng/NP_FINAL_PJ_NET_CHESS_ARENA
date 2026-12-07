#include "model.hpp"
#include <algorithm>
#include <limits>
#include <set>
namespace netchess::client{
std::optional<Id> id(const Json& j,const char* k){
    if(!j.is_object()||!j.contains(k)||!j[k].is_number_integer())return {};
    if(j[k].is_number_unsigned())return j[k].get<Id>();
    auto x=j[k].get<std::int64_t>();if(x<0)return {};return static_cast<Id>(x);
}
bool is_event(const std::string& t){
    static const std::set<std::string> types={"room_state","player_joined","player_left","owner_changed","chat_message","join_request","join_request_approved","join_request_rejected","join_request_cancelled","game_started","game_state","move_made","game_finished","daily_arena_result","matchmaking_failed","rematch_request","rematch_rejected","rematch_cancelled","hint_result","evaluation_result","post_game_analysis_result"};
    return types.count(t)!=0;
}
void Model::reset(){*this=Model{};}
void Model::note(const Json& m){if(notices.size()>=150)notices.pop_front();notices.push_back(m);}
const Json* Model::finished(Id g)const{
    for(auto i=completed.rbegin();i!=completed.rend();++i)if(id(*i,"gid")==g)return &*i;return nullptr;
}
void Model::clear_game(){
    gid.reset();game=nullptr;history=Json::array();history_rev.reset();
    for(auto i=jobs.begin();i!=jobs.end();)if(i->second.value("type",std::string())!="request_post_game_analysis")i=jobs.erase(i);else ++i;
}
void Model::begin(Id g,bool initial){if(gid==g)return;clear_game();gid=g;queued=false;if(initial)history_rev=0;}
void Model::apply_room(Json m){
    auto r=id(m,"rid");if(!r)return;
    if(id(room,"rid")!=r||id(room,"owner")!=id(m,"owner"))requests=Json::array();
    auto current=id(m,"current_game");m["type"]="room_state";m.erase("success");room=std::move(m);
    if(current&&!finished(*current))begin(*current,false);
    else if(!current&&gid&&(!game.is_object()||id(game,"rid")==r))clear_game();
}
void Model::apply_game(Json m){
    auto g=id(m,"gid"),rev=id(m,"revision"),old=id(game,"revision");
    if(!g||!rev||gid!=g||finished(*g)||(old&&*rev<*old))return;
    m["type"]="game_state";m.erase("success");game=std::move(m);clock_at=Clock::now();
    for(auto i=jobs.begin();i!=jobs.end();)if(i->second.value("type",std::string())!="request_post_game_analysis"&&(id(i->second,"gid")!=gid||id(i->second,"revision")!=rev||!game.value("result",Json(nullptr)).is_null()))i=jobs.erase(i);else ++i;
}
void Model::event(const Json& m){
    auto t=m.at("type").get<std::string>();
    if(t=="room_state")apply_room(m);
    else if(t=="game_started"){auto g=id(m,"gid");if(g&&!finished(*g))begin(*g,true);}
    else if(t=="game_state")apply_game(m);
    else if(t=="move_made"){
        auto g=id(m,"gid"),r=id(m,"revision");
        if(g&&g==gid&&r){
            if(history_rev&&*history_rev!=std::numeric_limits<Id>::max()&&*r==*history_rev+1){
                history.push_back({{"uci",m.at("uci")},{"white_time",m.at("white_time")},{"black_time",m.at("black_time")}});history_rev=r;
            }else if(!history_rev||*r>*history_rev)history_rev.reset();
        }
    }else if(t=="game_finished"){
        auto g=id(m,"gid");
        if(g&&gid==g){if(!finished(*g)){completed.push_back(m);if(completed.size()>16)completed.pop_front();}clear_game();queued=false;}
        note({{"type",t},{"gid",m.at("gid")},{"result",m.at("result")}});
    }else if(t=="matchmaking_failed"){queued=false;note(m);}
    else if(t=="join_request"){
        auto p=id(m,"pid");if(p&&std::none_of(requests.begin(),requests.end(),[&](const Json& x){return id(x,"pid")==p;}))requests.push_back(m);note(m);
    }else if(t=="join_request_cancelled"){
        auto p=id(m,"pid");requests.erase(std::remove_if(requests.begin(),requests.end(),[&](const Json& x){return id(x,"pid")==p;}),requests.end());note(m);
    }else if(t=="hint_result"||t=="evaluation_result"||t=="post_game_analysis_result"){
        auto j=id(m,"job_id"),g=id(m,"gid"),r=id(m,"revision");
        if(j){jobs.erase(*j);if((t=="post_game_analysis_result"&&g)||(gid&&gid==g&&r&&r==id(game,"revision")&&game.value("result",Json(nullptr)).is_null())){
            results[*j]=m;while(results.size()>32)results.erase(results.begin());note(m);
        }}
    }else note(m);
}
void Model::ack(const Json& m){
    if(!m.value("success",false)){note(m);return;}
    auto t=m.at("type").get<std::string>();
    if(t=="guest_login")pid=id(m,"pid");
    else if(t=="logout")reset();
    else if(t=="list_rooms")rooms=m.at("rooms");
    else if(t=="get_room_state")apply_room(m);
    else if(t=="get_game_state")apply_game(m);
    else if(t=="get_game_history"){
        auto g=id(m,"gid"),r=id(m,"revision"),old=id(game,"revision");
        if(g&&g==gid&&r&&(!old||*r>=*old)&&(!history_rev||*r>=*history_rev)){history=m.at("history");history_rev=r;}
    }else if(t=="get_pending_requests")requests=m.at("requests");
    else if(t=="approve_join_request"||t=="reject_join_request"){
        auto p=id(m,"pid");requests.erase(std::remove_if(requests.begin(),requests.end(),[&](const Json& x){return id(x,"pid")==p;}),requests.end());
    }else if(t=="leave_room"){
        if(id(room,"rid")==id(m,"rid")){room=nullptr;requests=Json::array();clear_game();}
    }else if(t=="join_matchmaking"){if(!gid)queued=true;}
    else if(t=="leave_matchmaking")queued=false;
    else if(t=="get_matchmaking_state")queued=!gid&&m.value("queued",false);
    else if(t=="request_hint"||t=="request_evaluation"||t=="request_post_game_analysis"){
        auto j=id(m,"job_id");if(j&&!results.count(*j)&&(t=="request_post_game_analysis"||(gid&&id(m,"gid")==gid&&id(m,"revision")==id(game,"revision"))))jobs[*j]=m;
    }
}
bool Model::playing()const{return pid&&game.is_object()&&(id(game,"white")==pid||id(game,"black")==pid);}
bool Model::my_turn()const{return playing()&&game.value("result",Json(nullptr)).is_null()&&id(game,game.value("white_turn",false)?"white":"black")==pid;}
bool Model::assisted()const{return game.is_object()&&game.contains("training")&&game["training"].is_object()&&game["training"].value("mode",std::string())=="assisted";}
bool Model::synced()const{auto r=id(game,"revision");return gid&&r&&history_rev==r;}
std::int64_t Model::remaining(bool white,Clock::time_point now)const{
    if(!game.is_object())return 0;
    auto n=game.value(white?"white_time":"black_time",std::int64_t(0));
    if(game.value("result",Json(nullptr)).is_null()&&game.value("settings",Json::object()).value("minutes",0)!=0&&game.value("white_turn",false)==white)
        n-=std::max<std::int64_t>(0,std::chrono::duration_cast<std::chrono::milliseconds>(now-clock_at).count());
    return std::max<std::int64_t>(0,n);
}
}
