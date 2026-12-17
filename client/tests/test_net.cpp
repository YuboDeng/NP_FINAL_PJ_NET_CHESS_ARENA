// NetClient framing tests against a tiny in-process fake server (no real server needed).
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cstring>

#include "check.hpp"
#include "net_client.hpp"

using namespace ncc;

#ifdef _WIN32
using Handle = SOCKET;
using AddrLen = int;
constexpr Handle bad_socket = INVALID_SOCKET;
static int select_count(Handle) { return 0; }
static void close_socket(Handle fd) { ::closesocket(fd); }
#else
using Handle = int;
using AddrLen = socklen_t;
constexpr Handle bad_socket = -1;
static int select_count(Handle fd) { return fd + 1; }
static void close_socket(Handle fd) { ::close(fd); }
#endif

static void put(Handle fd, const char *p, std::size_t n) {
    while (n > 0) {
        auto k = ::send(fd, p, static_cast<int>(n), 0);
        if (k <= 0) return;
        p += k;
        n -= static_cast<std::size_t>(k);
    }
}

static std::vector<json> pump(NetClient &c, int ms, bool *alive = nullptr, std::vector<std::string> *bad = nullptr) {
    std::vector<json> out;
    fd_set r;
    FD_ZERO(&r);
    FD_SET(c.fd(), &r);
    timeval tv{0, ms * 1000};
    if (select(select_count(c.fd()), &r, nullptr, nullptr, &tv) > 0) {
        bool a = c.on_readable(out, bad);
        if (alive) *alive = a;
    }
    return out;
}

static std::string read_all(Handle fd, int ms) {
    std::string s;
    char buf[65536];
    for (;;) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(fd, &r);
        timeval tv{0, ms * 1000};
        if (select(select_count(fd), &r, nullptr, nullptr, &tv) <= 0) break;
        auto n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        s.append(buf, n);
    }
    return s;
}

int main() {
    #ifdef _WIN32
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    #endif
    Handle ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls == bad_socket) return 1;
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0 || listen(ls, 4) != 0) {
        close_socket(ls);
        return 1;
    }
    AddrLen len = sizeof addr;
    if (getsockname(ls, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
        close_socket(ls);
        return 1;
    }
    std::uint16_t port = ntohs(addr.sin_port);

    NetClient c;
    CHECK(c.connect("127.0.0.1", port));
    if (!c.connected()) { close_socket(ls); return 1; }
    Handle s = accept(ls, nullptr, nullptr);
    CHECK(s != bad_socket);
    if (s == bad_socket) { close_socket(ls); return 1; }

    // client -> server: one line per message
    CHECK(c.send({{"type", "guest_login"}, {"username", "alice"}}));
    std::string got = read_all(s, 200);
    CHECK(got == "{\"type\":\"guest_login\",\"username\":\"alice\"}\n");

    // server -> client: message split in the middle, two messages in one packet, CRLF, blank line
    std::string a = "{\"type\":\"guest_login\",\"succ";
    std::string b = "ess\":true,\"pid\":3}\n\n{\"type\":\"list_rooms\",\"rooms\":[]}\r\n{\"type\":\"par";
    put(s, a.data(), a.size());
    auto m1 = pump(c, 200);
    CHECK(m1.empty());  // incomplete line is buffered
    put(s, b.data(), b.size());
    auto m2 = pump(c, 200);
    CHECK(m2.size() == 2);
    if (m2.size() == 2) {
        CHECK(m2[0]["pid"] == 3);
        CHECK(m2[1]["type"] == "list_rooms");
    }
    std::string c3 = "tial\"}\nnot json\n";
    put(s, c3.data(), c3.size());
    std::vector<std::string> bad;
    auto m3 = pump(c, 200, nullptr, &bad);
    CHECK(m3.size() == 1 && m3[0]["type"] == "partial");
    CHECK(bad.size() == 1 && bad[0] == "not json");

    // large burst: many messages arrive in arbitrary chunks
    std::string big;
    for (int i = 0; i < 2000; ++i) big += json{{"type", "move_made"}, {"revision", i}}.dump() + "\n";
    std::size_t off = 0;
    std::vector<json> all;
    while (off < big.size()) {
        std::size_t n = std::min<std::size_t>(777, big.size() - off);
        put(s, big.data() + off, n);
        off += n;
        auto part = pump(c, 50);
        all.insert(all.end(), part.begin(), part.end());
    }
    for (int k = 0; k < 10 && all.size() < 2000; ++k) {
        auto part = pump(c, 50);
        all.insert(all.end(), part.begin(), part.end());
    }
    CHECK(all.size() == 2000);
    bool order = true;
    for (std::size_t i = 0; i < all.size(); ++i) if (all[i]["revision"] != i) order = false;
    CHECK(order);

    // big client burst is flushed completely (partial writes)
    std::string payload(200000, 'x');
    for (int i = 0; i < 20; ++i) c.send({{"type", "room_chat"}, {"message", payload}});
    std::string recv;
    for (int k = 0; k < 200 && recv.size() < 20 * (payload.size() + 40); ++k) {
        if (c.want_write()) {
            fd_set w;
            FD_ZERO(&w);
            FD_SET(c.fd(), &w);
            timeval tv{0, 1000};
            if (select(select_count(c.fd()), nullptr, &w, nullptr, &tv) > 0) c.on_writable();
        }
        recv += read_all(s, 20);
    }
    int lines = 0;
    for (char ch : recv) lines += ch == '\n';
    CHECK(lines == 20);
    CHECK(!c.want_write());

    // server closes: client reports it
    close_socket(s);
    bool alive = true;
    pump(c, 200, &alive);
    CHECK(!alive);
    c.close();

    // connection refused
    close_socket(ls);
    NetClient d;
    CHECK(!d.connect("127.0.0.1", port, 500));
    CHECK(!d.error().empty());

    TEST_DONE("test_net");
}
