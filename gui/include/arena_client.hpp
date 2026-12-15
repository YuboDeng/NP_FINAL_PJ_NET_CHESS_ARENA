#pragma once
#include "client_state.hpp"
#include "chess_util.hpp"
#include <functional>
#include <memory>
#include <deque>
#include <future>
#include "net_client.hpp"

namespace arena {
using ncc::Clock;
using ncc::json;
using Id = std::uint64_t;

// GUI-facing interface. Tests inject a mock, live builds use B's POSIX client.
class Endpoint {
  public:
    std::function<void(const json &)> receive;
    virtual ~Endpoint() = default;
    virtual void open(std::string host, int port, json auth) = 0;
    virtual bool post(json msg) = 0;
    virtual void poll() = 0;
    virtual void reset() = 0;
};

class Online final : public Endpoint {
    std::string host, token, pending;
    int port = 8080, retries = 0;
    std::future<std::unique_ptr<ncc::NetClient>> opening;
    std::unique_ptr<ncc::NetClient> net;
    Clock::time_point retry_at{}, ping_at{}, deadline{};
    std::deque<json> queue;
    void dial();
    void lost();
    void flush();

  public:
    void open(std::string, int, json) override;
    bool post(json) override;
    void poll() override;
    void reset() override;
};

// A review copy cannot send moves. A new line replaces redo only after a legal move.
struct Study {
    chess::Board position;
    std::vector<std::string> line;
    std::size_t cursor = 0;
    std::vector<chess::Move> applied;
    bool play(const std::string &uci);
    void undo();
    void redo();
};

class Model {
    Endpoint &link;

  public:
    explicit Model(Endpoint &e) : link(e) {}
    ncc::ClientState state;
    bool registered = false;
    json players = json::array(), profile = nullptr, finished = nullptr, plies = json::array();
    json record = nullptr;
    std::optional<Study> study;
    bool reviewing = false;
    size_t ply = 0;
    bool running() const {
        return state.game && !state.game->finished();
    }
    bool participant() const {
        return state.my_role() == ncc::Role::WHITE || state.my_role() == ncc::Role::BLACK;
    }
    bool livePlayer() const {
        return running() && participant();
    }
    bool browsing() const {
        return reviewing || study.has_value();
    }
    void clear();
    void apply(const json &);
    std::string move(const std::string &);
    void review(json game);
    void seek(size_t target);
    void branch();
    void back();
    chess::Board board() const;
    size_t count() const;
    std::string lastMove() const;
    long long remaining(bool white) const;

  private:
    chess::Board replayBoard;
    std::string replayLast;
};
} // namespace arena
