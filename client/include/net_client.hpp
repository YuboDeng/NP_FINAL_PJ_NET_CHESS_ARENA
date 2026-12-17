#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace ncc {

using json = nlohmann::json;

// Nonblocking TCP client speaking NDJSON (one JSON object per line).
// The caller owns the event loop: put fd() in select() for reading, and also
// for writing when want_write() is true.
class NetClient {
public:
    NetClient() = default;
    ~NetClient();
    NetClient(const NetClient &) = delete;
    NetClient &operator=(const NetClient &) = delete;

    bool connect(const std::string &host, std::uint16_t port, int timeout_ms = 3000);
    void close();

#ifdef _WIN32
    // SOCKET is pointer-sized on Windows (including x64).
    using SocketHandle = std::uintptr_t;
    static constexpr SocketHandle INVALID_HANDLE = static_cast<SocketHandle>(-1);
#else
    using SocketHandle = int;
    static constexpr SocketHandle INVALID_HANDLE = -1;
#endif
    bool connected() const { return fd_ != INVALID_HANDLE; }
    SocketHandle fd() const { return fd_; }
    const std::string &error() const { return error_; }

    // Queue one message; tries to flush immediately.
    bool send(const json &msg);
    bool want_write() const { return !tx_.empty(); }

    // Call when fd() is writable. Returns false on a fatal error.
    bool on_writable();
    // Call when fd() is readable. Complete lines are parsed and appended to out.
    // Lines that are not valid JSON are skipped and reported in bad_lines.
    // Returns false when the peer closed the connection or on a fatal error.
    bool on_readable(std::vector<json> &out, std::vector<std::string> *bad_lines = nullptr);

    static constexpr std::size_t MAX_LINE = 1 << 20;

private:
    SocketHandle fd_ = INVALID_HANDLE;
    std::string rx_;
    std::string tx_;
    std::string error_;

    bool flush();
};

}  // namespace ncc
