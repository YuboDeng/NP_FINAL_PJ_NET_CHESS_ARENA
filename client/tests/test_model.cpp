#include "chess_view.hpp"
#include <cassert>
#include <iostream>
using namespace netchess::client;
int main(){
    Model m;m.ack({{"type","guest_login"},{"success",true},{"pid",0}});assert(m.pid==0);
    m.ack({{"type","spectate_player"},{"success",true},{"pending",true},{"rid",2}});assert(m.room.is_null());
    m.event({{"type","room_state"},{"rid",2},{"current_game",7}});assert(m.gid==7&&!m.history_rev);
    m.event({{"type","game_state"},{"gid",7},{"revision",2},{"white",1},{"black",2},{"white_turn",true},{"result",nullptr}});
    assert(!m.playing()&&!m.synced());
    m.ack({{"type","get_game_history"},{"success",true},{"gid",7},{"revision",2},{"history",Json::array({{{"uci","e2e4"}},{{"uci","e7e5"}}})}});
    assert(m.synced()&&m.history.size()==2);
    Analysis a;assert(a.load(m.history,2));assert(a.move("g1f3"));assert(a.undo());assert(a.redo());assert(m.history.size()==2);
    m.event({{"type","move_made"},{"gid",7},{"revision",3},{"uci","g1f3"},{"white_time",1},{"black_time",2}});
    assert(m.history.size()==3&&!m.synced());
    m.event({{"type","game_state"},{"gid",7},{"revision",3},{"white",1},{"black",2},{"white_turn",false},{"result",nullptr}});
    assert(m.synced());
    m.event({{"type","game_finished"},{"gid",7},{"history",m.history},{"result",{{"outcome","draw"},{"reason","draw_agreement"}}}});
    assert(!m.gid&&m.finished(7));
    m.ack({{"type","get_game_state"},{"success",true},{"gid",7},{"revision",3}});assert(m.game.is_null());
    m.ack({{"type","leave_room"},{"success",true},{"rid",2}});assert(m.room.is_null()&&m.finished(7));
    m.event({{"type","game_started"},{"gid",8},{"rid",nullptr}});
    m.event({{"type","game_state"},{"gid",8},{"revision",0},{"white",0},{"black",nullptr},{"white_turn",true},{"training",{{"mode","assisted"}}},{"result",nullptr}});
    assert(m.my_turn()&&m.assisted());
    m.ack({{"type","request_hint"},{"success",true},{"gid",8},{"revision",0},{"job_id",9}});assert(m.jobs.count(9));
    m.event({{"type","hint_result"},{"gid",8},{"revision",0},{"job_id",9},{"success",true}});assert(!m.jobs.count(9)&&m.results.count(9));
    m.event({{"type","game_state"},{"gid",8},{"revision",1},{"white",0},{"black",nullptr},{"white_turn",false},{"result",nullptr}});
    m.event({{"type","hint_result"},{"gid",8},{"revision",0},{"job_id",10},{"success",true}});assert(!m.results.count(10));
    std::cout<<"Model tests passed\n";
}
