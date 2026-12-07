#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>
namespace netchess::client {
class Transport {
public:
    enum class State { Closed, Connecting, Connected };
    Transport()=default;
    ~Transport();
    Transport(const Transport&)=delete;
    Transport& operator=(const Transport&)=delete;
    bool connect(const std::string&,std::uint16_t);
    void close(const std::string& reason="");
    bool queue(const std::string&);
    std::vector<std::string> pump();
    State state() const{return state_;}
    const std::string& error() const{return error_;}
private:
    int fd_=-1;
    State state_=State::Closed;
    std::string rx_,error_;
    std::deque<std::string> tx_;
    std::size_t offset_=0,bytes_=0;
    static constexpr std::size_t rx_max=4*1024*1024+65536,tx_max=1024*1024;
};
}
