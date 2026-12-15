#include "tcp_serv.hpp"

#include <cstdint>
#include <sys/socket.h>
#include <cerrno>
#include <system_error>
#include <unistd.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/select.h>
#include <stdexcept>
#include <csignal>

namespace {
volatile std::sig_atomic_t stopped = 0;
void request_stop(int) { stopped = 1; }
}

using SA = sockaddr;

tcp_serv::tcp_serv(std::uint16_t port) {
    if ((listenfd = socket(AF_INET, SOCK_STREAM, 0)) == -1)
        throw std::system_error(
            errno, std::generic_category(), "socket"
        );

    if (listenfd >= FD_SETSIZE) {
        close(listenfd);
        
        throw std::runtime_error(
            "Listener exceeds FD_SETSIZE"
        );
    }    

    int opt = 1;

    if (setsockopt(listenfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) {
        int err = errno;
        close(listenfd);

        throw std::system_error(
            err, std::generic_category(), "setsockopt"
        );
    }

    sockaddr_in servaddr;
    bzero(&servaddr, sizeof(servaddr));
    servaddr.sin_family = AF_INET;
    servaddr.sin_addr.s_addr = htonl(INADDR_ANY);
    servaddr.sin_port = htons(port);

    if (bind(listenfd, (SA *) &servaddr, sizeof(servaddr)) == -1) {
        int err = errno;
        close(listenfd);

        throw std::system_error(
            err, std::generic_category(), "bind"
        );
    }

    if (listen(listenfd, SOMAXCONN) == -1) {
        int err = errno;
        close(listenfd);

        throw std::system_error(
            err, std::generic_category(), "listen"
        );
    }

    int flags;

    if ((flags = fcntl(listenfd, F_GETFL, 0)) == -1) {
        int err = errno;
        close(listenfd);

        throw std::system_error(
            err, std::generic_category(), "fcntl F_GETFL"
        );
    }

    if (fcntl(listenfd, F_SETFL, flags | O_NONBLOCK) == -1) {
        int err = errno;
        close(listenfd);

        throw std::system_error(
            err, std::generic_category(), "fcntl F_SETFL"
        );
    }

    if ((flags = fcntl(listenfd, F_GETFD, 0)) == -1) {
        int err = errno;
        close(listenfd);
    
        throw std::system_error(
            err, std::generic_category(), "fcntl F_GETFD"
        );
    }
    
    if (fcntl(listenfd, F_SETFD, flags | FD_CLOEXEC) == -1) {
        int err = errno;
        close(listenfd);
    
        throw std::system_error(
            err, std::generic_category(), "fcntl F_SETFD"
        );
    }
}


tcp_serv::~tcp_serv() {
    for (auto &[id, conn] : connections) close(conn.connfd);

    close(listenfd);
}

void tcp_serv::run() {
    fd_set rset, wset;

    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    while (!stopped) {
        cleanup_connections();

        FD_ZERO(&rset);
        FD_ZERO(&wset);

        FD_SET(listenfd, &rset);

        int n, maxfdp1 = listenfd + 1;

        for (auto &[id, conn] : connections) {
            if (conn.closing) continue;

            FD_SET(conn.connfd, &rset);

            if (!conn.tx_buffer.empty()) FD_SET(conn.connfd, &wset);

            if (conn.connfd >= maxfdp1) maxfdp1 = conn.connfd + 1;
        }

        prepare_extra_fdsets(rset, wset, maxfdp1);

        timeval timeout{1, 0};

        if ((n = select(maxfdp1, &rset, &wset, nullptr, &timeout)) < 0) {

            if (errno == EINTR) continue;

            throw std::system_error(
                errno, std::generic_category(), "select"
            );
        }

        if (n > 0) process_extra_events(rset, wset);

        handle_tick();

        if (n == 0) {
            check_heartbeat_timeout();
            continue;
        }

        for (auto &[id, conn] : connections) {
            if (conn.closing) continue;

            if (FD_ISSET(conn.connfd, &rset)) {
                if (!handle_readable(conn)) conn.closing = true;
            }

            if (conn.closing) continue;

            if (FD_ISSET(conn.connfd, &wset)) {
                if (!handle_writable(conn)) conn.closing = true;
            }
        }

        if (FD_ISSET(listenfd, &rset)) accept_connections();
        
        check_heartbeat_timeout();
    }
}

void tcp_serv::accept_connections() {
    sockaddr_in cliaddr;
    socklen_t clilen = sizeof(cliaddr);

    int connfd;

    if ((connfd = accept(listenfd, (SA *) &cliaddr, &clilen)) < 0) {
        if (errno == EINTR) return;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        if (errno == ECONNABORTED) return;

        throw std::system_error(
            errno, std::generic_category(), "accept"
        );
    }

    if (connfd >= FD_SETSIZE) {
        close(connfd);
        return;
    }
    
    int flags;

    if ((flags = fcntl(connfd, F_GETFL, 0)) == -1) {
        int err = errno;
        close(connfd);

        throw std::system_error(
            err, std::generic_category(), "fcntl F_GETFL"
        );
    }

    if (fcntl(connfd, F_SETFL, flags | O_NONBLOCK) == -1) {
        int err = errno;
        close(connfd);

        throw std::system_error(
            err, std::generic_category(), "fcntl F_SETFL"
        );
    }

    if ((flags = fcntl(connfd, F_GETFD, 0)) == -1) {
        int err = errno;
        close(connfd);

        throw std::system_error(
            err, std::generic_category(), "fcntl F_GETFD"
        );
    }

    if (fcntl(connfd, F_SETFD, flags | FD_CLOEXEC) == -1) {
        int err = errno;
        close(connfd);

        throw std::system_error(
            err, std::generic_category(), "fcntl F_SETFD"
        );
    }

    connid id = curr_id++;

    connections.emplace(id, connection{id, connfd, "", ""});
}

bool tcp_serv::handle_readable(connection &conn) {
    char buf[4096];

    int n = read(conn.connfd, buf, sizeof(buf));

    if (n > 0) {
        conn.rx_buffer.append(buf, n);
        
        // limit size of buf
        if (conn.rx_buffer.size() > 1024 * 1024) return false;
        
        process_buf(conn);

        return true;
    }
    else if (n == 0) return false;
    else {
        if (errno == EINTR) return true;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;

        return false;
    }
}

void tcp_serv::process_buf(connection &conn) {
    std::size_t pos;

    while (!conn.closing && (pos = conn.rx_buffer.find('\n')) != std::string::npos) {

        std::string msg = conn.rx_buffer.substr(0, pos + 1);
        conn.rx_buffer.erase(0, pos + 1);

        handle_msg(conn.id, msg);
    }
}

bool tcp_serv::handle_writable(connection &conn) {
    if (conn.tx_buffer.empty()) return true;

    int n = send(
        conn.connfd,
        conn.tx_buffer.data(),
        conn.tx_buffer.size(),
        MSG_NOSIGNAL
    );

    if (n > 0) {
        conn.tx_buffer.erase(0, n);

        return true;
    }
    else if (n == 0) return false;
    else {
        if (errno == EINTR) return true;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;

        return false;
    }
}

bool tcp_serv::prepare_msg(connid id, const std::string &msg) {
    auto it = connections.find(id);

    if (it == connections.end()) return false;

    connection &conn = it->second;

    if (conn.closing) return false;

    constexpr std::size_t max_tx_bytes = 4 * 1024 * 1024;

    if (msg.size() > max_tx_bytes - conn.tx_buffer.size()) {

        conn.closing = true;

        return false;
    }

    conn.tx_buffer.append(msg);

    return true;
}

bool tcp_serv::request_disconnect(connid id) {
    auto it = connections.find(id);

    if (it == connections.end()) return false;

    it->second.closing = true;

    return true;
}

void tcp_serv::cleanup_connections() {
    for (auto it = connections.begin(); it != connections.end();) {

        auto &conn = it->second;

        if (!conn.closing) {
            it++;
            continue;
        }

        connid id = conn.id;

        close(conn.connfd);

        it = connections.erase(it);

        handle_disconnect(id);
    }
}

void tcp_serv::mark_activity(connid id) {
    auto it = connections.find(id);

    if (it == connections.end()) return;

    if (it->second.closing) return;

    it->second.last_seen = std::chrono::steady_clock::now();
}

void tcp_serv::check_heartbeat_timeout() {
    auto now = std::chrono::steady_clock::now();

    for (auto &[id, conn] : connections) {
        if (conn.closing) continue;

        if (now - conn.last_seen >= heartbeat_timeout) request_disconnect(id);
    }
}