#include "net_client.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace ncc {

NetClient::~NetClient() { close(); }

void NetClient::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    rx_.clear();
    tx_.clear();
}

static bool set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool NetClient::connect(const std::string &host, std::uint16_t port, int timeout_ms) {
    close();
    error_.clear();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    std::string port_str = std::to_string(port);
    int rc = getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
    if (rc != 0) {
        error_ = std::string("getaddrinfo: ") + gai_strerror(rc);
        return false;
    }

    for (addrinfo *ai = res; ai; ai = ai->ai_next) {
        int fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        if (!set_nonblocking(fd)) { ::close(fd); continue; }

        rc = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc < 0 && errno == EINPROGRESS) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
            rc = ::select(fd + 1, nullptr, &wfds, nullptr, &tv);
            if (rc <= 0) {
                error_ = rc == 0 ? "connect timeout" : std::string("select: ") + strerror(errno);
                ::close(fd);
                continue;
            }
            int soerr = 0;
            socklen_t len = sizeof soerr;
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len);
            if (soerr != 0) {
                error_ = std::string("connect: ") + strerror(soerr);
                ::close(fd);
                continue;
            }
        } else if (rc < 0) {
            error_ = std::string("connect: ") + strerror(errno);
            ::close(fd);
            continue;
        }
        fd_ = fd;
        break;
    }
    freeaddrinfo(res);
    return fd_ >= 0;
}

bool NetClient::send(const json &msg) {
    if (fd_ < 0) {
        error_ = "not connected";
        return false;
    }
    tx_ += msg.dump();
    tx_ += '\n';
    return flush();
}

bool NetClient::flush() {
    while (!tx_.empty()) {
        ssize_t n = ::send(fd_, tx_.data(), tx_.size(), MSG_NOSIGNAL);
        if (n > 0) {
            tx_.erase(0, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        error_ = std::string("send: ") + strerror(errno);
        return false;
    }
    return true;
}

bool NetClient::on_writable() { return fd_ >= 0 && flush(); }

bool NetClient::on_readable(std::vector<json> &out, std::vector<std::string> *bad_lines) {
    if (fd_ < 0) return false;
    char buf[8192];
    bool alive = true;
    for (;;) {
        ssize_t n = ::recv(fd_, buf, sizeof buf, 0);
        if (n > 0) {
            rx_.append(buf, static_cast<std::size_t>(n));
            continue;
        }
        if (n == 0) {
            error_ = "server closed connection";
            alive = false;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        error_ = std::string("recv: ") + strerror(errno);
        alive = false;
        break;
    }

    std::size_t start = 0;
    for (;;) {
        std::size_t nl = rx_.find('\n', start);
        if (nl == std::string::npos) break;
        std::string line = rx_.substr(start, nl - start);
        start = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        try {
            out.push_back(json::parse(line));
        } catch (const json::exception &) {
            if (bad_lines) bad_lines->push_back(line);
        }
    }
    rx_.erase(0, start);
    if (rx_.size() > MAX_LINE) {
        error_ = "line too long";
        return false;
    }
    return alive;
}

}  // namespace ncc
