// Windows implementation of the same nonblocking NDJSON transport.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "net_client.hpp"
#include <algorithm>
#include <climits>

namespace ncc {
namespace {
struct Winsock {
    int status;
    Winsock() {
        WSADATA data{};
        status = WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~Winsock() { if (status == 0) WSACleanup(); }
};

int startup() {
    static Winsock context;
    return context.status;
}

std::string describe(const char *operation, int code) {
    return std::string(operation) + ": Winsock error " + std::to_string(code);
}

bool nonblocking(SOCKET socket) {
    u_long mode = 1;
    return ioctlsocket(socket, FIONBIO, &mode) == 0;
}
} // namespace

NetClient::~NetClient() { close(); }

void NetClient::close() {
    if (connected()) ::closesocket(static_cast<SOCKET>(fd_));
    fd_ = INVALID_HANDLE;
    rx_.clear();
    tx_.clear();
}

bool NetClient::connect(const std::string &host, std::uint16_t port, int timeout_ms) {
    close();
    error_.clear();
    if (const int rc = startup(); rc != 0) {
        error_ = describe("WSAStartup", rc);
        return false;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    const auto port_str = std::to_string(port);
    int rc = ::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
    if (rc != 0) {
        error_ = describe("getaddrinfo", rc);
        return false;
    }

    for (addrinfo *ai = res; ai; ai = ai->ai_next) {
        SOCKET sock = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock == INVALID_SOCKET) {
            error_ = describe("socket", WSAGetLastError());
            continue;
        }
        if (!nonblocking(sock)) {
            error_ = describe("ioctlsocket", WSAGetLastError());
            ::closesocket(sock);
            continue;
        }

        rc = ::connect(sock, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        if (rc == SOCKET_ERROR) {
            const int err = WSAGetLastError();
            if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS && err != WSAEALREADY) {
                error_ = describe("connect", err);
                ::closesocket(sock);
                continue;
            }

            fd_set writable, exceptional;
            FD_ZERO(&writable);
            FD_ZERO(&exceptional);
            FD_SET(sock, &writable);
            FD_SET(sock, &exceptional);
            const int ms = std::max(timeout_ms, 0);
            timeval tv{ms / 1000, (ms % 1000) * 1000};
            rc = ::select(0, nullptr, &writable, &exceptional, &tv);
            if (rc <= 0) {
                error_ = rc == 0 ? "connect timeout" : describe("select", WSAGetLastError());
                ::closesocket(sock);
                continue;
            }
            int soerr = 0;
            int len = sizeof soerr;
            if (::getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soerr), &len) == SOCKET_ERROR) {
                error_ = describe("getsockopt", WSAGetLastError());
                ::closesocket(sock);
                continue;
            }
            if (soerr != 0 || FD_ISSET(sock, &exceptional)) {
                error_ = soerr != 0 ? describe("connect", soerr) : "connect failed";
                ::closesocket(sock);
                continue;
            }
        }
        fd_ = static_cast<SocketHandle>(sock);
        error_.clear();
        break;
    }
    ::freeaddrinfo(res);
    if (!connected() && error_.empty()) error_ = "no usable address";
    return connected();
}

bool NetClient::send(const json &msg) {
    if (!connected()) {
        error_ = "not connected";
        return false;
    }
    tx_ += msg.dump();
    tx_ += '\n';
    return flush();
}

bool NetClient::flush() {
    while (!tx_.empty()) {
        const int count = static_cast<int>(std::min<std::size_t>(tx_.size(), INT_MAX));
        const int n = ::send(static_cast<SOCKET>(fd_), tx_.data(), count, 0);
        if (n > 0) {
            tx_.erase(0, static_cast<std::size_t>(n));
            continue;
        }
        if (n == SOCKET_ERROR) {
            const int err = WSAGetLastError();
            if (err == WSAEINTR) continue;
            if (err == WSAEWOULDBLOCK) return true;
            error_ = describe("send", err);
        } else {
            error_ = "send returned zero";
        }
        return false;
    }
    return true;
}

bool NetClient::on_writable() { return connected() && flush(); }

bool NetClient::on_readable(std::vector<json> &out, std::vector<std::string> *bad_lines) {
    if (!connected()) return false;
    char buf[8192];
    bool alive = true;
    for (;;) {
        const int n = ::recv(static_cast<SOCKET>(fd_), buf, sizeof buf, 0);
        if (n > 0) {
            rx_.append(buf, static_cast<std::size_t>(n));
            continue;
        }
        if (n == 0) {
            error_ = "server closed connection";
            alive = false;
            break;
        }
        const int err = WSAGetLastError();
        if (err == WSAEINTR) continue;
        if (err == WSAEWOULDBLOCK) break;
        error_ = describe("recv", err);
        alive = false;
        break;
    }

    std::size_t start = 0;
    for (;;) {
        const std::size_t nl = rx_.find('\n', start);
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
} // namespace ncc
