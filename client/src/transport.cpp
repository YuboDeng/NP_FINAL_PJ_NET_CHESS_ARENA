#include "transport.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
namespace netchess::client {
namespace {
std::string err(const char* s){return std::string(s)+": "+std::strerror(errno);}
bool again(){return errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK;}
}
Transport::~Transport(){close();}
void Transport::close(const std::string& reason){
    if(fd_>=0)::close(fd_);
    fd_=-1;state_=State::Closed;rx_.clear();tx_.clear();offset_=bytes_=0;error_=reason;
}
bool Transport::connect(const std::string& host,std::uint16_t port){
    close();sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_port=htons(port);
    if(!port||inet_pton(AF_INET,(host=="localhost"?"127.0.0.1":host.c_str()),&addr.sin_addr)!=1){
        error_="Numeric IPv4 or localhost required";return false;
    }
    fd_=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd_<0){close(err("socket"));return false;}
    if(::connect(fd_,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0)state_=State::Connected;
    else if(errno==EINPROGRESS||errno==EINTR)state_=State::Connecting;
    else{close(err("connect"));return false;}
    return true;
}
bool Transport::queue(const std::string& f){
    if(state_!=State::Connected||f.empty()||f.back()!='\n'||f.size()>tx_max-bytes_)return false;
    tx_.push_back(f);bytes_+=f.size();return true;
}
std::vector<std::string> Transport::pump(){
    std::vector<std::string> out;
    if(fd_<0)return out;
    pollfd p{fd_,static_cast<short>(POLLIN|(state_==State::Connecting||!tx_.empty()?POLLOUT:0)),0};
    if(poll(&p,1,0)<0){if(errno!=EINTR)close(err("poll"));return out;}
    if(p.revents&POLLNVAL){close("invalid descriptor");return out;}
    if(state_==State::Connecting&&p.revents){
        int e=0;socklen_t n=sizeof(e);
        if(getsockopt(fd_,SOL_SOCKET,SO_ERROR,&e,&n)<0){close(err("connect"));return out;}
        if(e){errno=e;close(err("connect"));return out;}
        state_=State::Connected;
    }
    if(state_!=State::Connected)return out;
    std::size_t budget=65536;
    if(p.revents&POLLOUT){
        while(!tx_.empty()&&budget){
            auto& f=tx_.front();auto n=send(fd_,f.data()+offset_,std::min(budget,f.size()-offset_),MSG_NOSIGNAL);
            if(n>0){auto k=static_cast<std::size_t>(n);budget-=k;offset_+=k;bytes_-=k;
                if(offset_==f.size()){tx_.pop_front();offset_=0;}}
            else if(n<0&&again())break;
            else{close(n==0?"send returned zero":err("send"));return out;}
        }
    }
    std::string ending;budget=65536;
    if(p.revents&(POLLIN|POLLHUP|POLLERR)){
        char buf[8192];
        while(budget){
            auto n=recv(fd_,buf,std::min(budget,sizeof(buf)),0);
            if(n>0){auto k=static_cast<std::size_t>(n);budget-=k;
                if(k>rx_max-rx_.size()){close("RX limit exceeded");return out;}rx_.append(buf,k);}
            else if(n==0){ending="Server disconnected";break;}
            else if(again())break;
            else{ending=err("recv");break;}
        }
    }
    std::size_t from=0;
    while(out.size()<128||!ending.empty()){
        auto e=rx_.find('\n',from);if(e==std::string::npos)break;
        auto f=rx_.substr(from,e-from);if(!f.empty()&&f.back()=='\r')f.pop_back();
        out.push_back(std::move(f));from=e+1;
    }
    if(from)rx_.erase(0,from);
    if(!ending.empty())close(ending);
    return out;
}
}
