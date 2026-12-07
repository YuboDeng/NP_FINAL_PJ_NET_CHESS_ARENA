#include "controller.hpp"
#include <iostream>
#include <poll.h>
#include <unistd.h>
using namespace netchess::client;
int main(int argc,char** argv){
    int port=8080;try{if(argc>2)port=std::stoi(argv[2]);}catch(...){return 2;}
    if(port<1||port>65535)return 2;
    Controller c;if(!c.connect(argc>1?argv[1]:"127.0.0.1",static_cast<std::uint16_t>(port))){std::cerr<<c.status()<<'\n';return 1;}
    std::string input;Json prev;Analysis analysis;bool analyzing=false;
    while(c.state()!=Transport::State::Closed){
        c.tick();const auto& m=c.model();if(m.playing()||!m.pid)analyzing=false;
        Json v={{"status",c.status()},{"connected",c.state()==Transport::State::Connected},{"busy",c.busy()},{"ack",c.ack()},{"pid",m.pid?Json(*m.pid):Json(nullptr)},{"room",m.room},{"rooms",m.rooms},{"game",m.game},{"history",m.history},{"synced",m.synced()},{"queued",m.queued},{"requests",m.requests},{"playing",m.playing()},{"my_turn",m.my_turn()},{"assisted",m.assisted()},{"premove",c.premove()},{"jobs",m.jobs},{"results",m.results},{"completed",m.completed},{"notices",m.notices}};
        if(analyzing){v["analysis_fen"]=analysis.board().getFen();v["legal_moves"]=legal_moves(analysis.board());}else if(m.my_turn()){auto b=from_fen(m.game.value("fen",std::string()));if(b)v["legal_moves"]=legal_moves(*b);}
        if(v!=prev){prev=v;std::cout<<v.dump()<<std::endl;}
        pollfd p{STDIN_FILENO,POLLIN,0};
        if(poll(&p,1,20)>0&&(p.revents&(POLLIN|POLLHUP))){
            char b[8192];auto n=read(STDIN_FILENO,b,sizeof(b));if(n<=0)break;
            input.append(b,n);if(input.size()>1024*1024)break;
            for(std::size_t e;(e=input.find('\n'))!=std::string::npos;){
                auto line=input.substr(0,e);input.erase(0,e+1);
                try{
                    auto j=Json::parse(line);auto t=j.at("type").get<std::string>();
                    if(t=="local_quit"){c.disconnect();return 0;}
                    else if(t=="local_move")c.move(j.at("uci").get<std::string>());
                    else if(t=="local_cancel_premove")c.cancel_premove();
                    else if(t=="local_analysis_open"&&!m.playing()&&m.pid){auto ply=j.at("ply").get<std::size_t>();auto g=id(j,"gid");if(g){auto f=m.finished(*g);analyzing=f&&analysis.load(f->at("history"),ply);}else analyzing=m.synced()&&analysis.load(m.history,ply);}
                    else if(t=="local_analysis_close")analyzing=false;
                    else if(t=="local_analysis_move"&&analyzing)analysis.move(j.at("uci").get<std::string>());
                    else if(t=="local_analysis_undo"&&analyzing)analysis.undo();
                    else if(t=="local_analysis_redo"&&analyzing)analysis.redo();
                    else c.request(j);
                }catch(const Json::exception&){std::cerr<<"Invalid input\n";}
            }
        }
    }
    std::cout<<Json{{"connected",false},{"status",c.status()}}.dump()<<std::endl;
    return 0;
}
