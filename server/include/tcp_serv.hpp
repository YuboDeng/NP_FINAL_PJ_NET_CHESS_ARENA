#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

using connid = uint64_t;

struct connection {
    // maintain a unique id since os reuses fd
    connid id;
    int connfd;

    std::string rx_buffer;
    std::string tx_buffer;
};

class tcp_serv {
    int listenfd;
    std::unordered_map<connid, connection> connections;
    connid curr_id = 0;

    void accept_connections();
    bool handle_readable(connection &conn); // false if a connection need to be closed
    void process_buf(connection &conn);
    bool handle_writable(connection &conn); // false if a connection need to be closed

protected:
    bool prepare_msg(connid id, const std::string &msg); // true if succes else connid DNE

    virtual void handle_msg(connid id, const std::string &msg) = 0;
    virtual void handle_disconnect(connid id) = 0;
    virtual void handle_tick() = 0;

public:
    tcp_serv(std::uint16_t port);
    ~tcp_serv();

    void run();
};