#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <sys/select.h>
#include <chrono>

using connid = uint64_t;

struct connection {
    // maintain a unique id since os reuses fd
    connid id;
    int connfd;

    std::string rx_buffer;
    std::string tx_buffer;

    bool closing = false;

    std::chrono::steady_clock::time_point last_seen = std::chrono::steady_clock::now();
};

class tcp_serv {
    int listenfd;
    std::unordered_map<connid, connection> connections;
    connid curr_id = 0;

    void accept_connections();
    bool handle_readable(connection &conn); // false if a connection need to be closed
    void process_buf(connection &conn);
    bool handle_writable(connection &conn); // false if a connection need to be closed

    // deferred cleanup
    void cleanup_connections();

    static constexpr auto heartbeat_timeout = std::chrono::seconds(30);

    void check_heartbeat_timeout();

protected:
    bool prepare_msg(connid id, const std::string &msg); // true if succes else connid DNE

    virtual void handle_msg(connid id, const std::string &msg) = 0;
    virtual void handle_disconnect(connid id) = 0;
    virtual void handle_tick() = 0;

    bool request_disconnect(connid id);

    // virtual hook overrided in appcation 
    // making the serv does not depends on the app stockfish 
    virtual void prepare_extra_fdsets(fd_set &, fd_set &, int &) {}
    virtual void process_extra_events(const fd_set &, const fd_set &) {}

    void mark_activity(connid id);

public:
    tcp_serv(std::uint16_t port);
    virtual ~tcp_serv();

    tcp_serv(const tcp_serv &) = delete;
    tcp_serv &operator=(const tcp_serv &) = delete;
    tcp_serv(tcp_serv &&) = delete;
    tcp_serv &operator=(tcp_serv &&) = delete;

    void run();
};