#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

#include "chess.hpp"

namespace ncc {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

enum class Role { NONE, WHITE, BLACK, SPECTATOR };
const char *role_name(Role r);

// Local mirror of one game. The server is authoritative: game_state always wins,
// move_made is applied optimistically only when it is the next revision and legal.
struct GameView {
    std::uint64_t gid = 0;
    std::optional<std::uint64_t> rid;
    std::optional<std::uint64_t> white, black;
    int minutes = 0;
    bool rated = false;

    chess::Board board;
    std::uint64_t revision = 0;
    long long white_ms = 0, black_ms = 0;
    Clock::time_point stamp{};  // when white_ms/black_ms were received
    json result = nullptr;      // null while ongoing
    json draw_offer = nullptr;
    json training = nullptr;

    std::string start_fen;
    std::vector<std::string> moves;   // UCI from start_fen
    bool moves_complete = false;      // moves reproduce the current board
    std::string last_move;

    bool white_turn() const { return board.sideToMove() == chess::Color::WHITE; }
    bool finished() const { return !result.is_null(); }
};

// What the UI / network layer should do after a server message was applied.
struct Update {
    std::vector<std::string> notes;            // human readable lines
    bool board_changed = false;
    bool game_started = false;
    bool game_over = false;
    std::vector<json> requests;                // messages the client should send now
    std::optional<std::string> premove_sent;   // premove that was converted to a move
    std::optional<std::string> premove_dropped;
};

class ClientState {
public:
    // ---- identity / session
    std::optional<std::uint64_t> pid;
    std::string username;

    // ---- room / lobby
    std::optional<std::uint64_t> rid;
    json room = nullptr;
    json rooms = json::array();
    json players = json::array();   // last list_players snapshot
    bool in_matchmaking = false;

    // ---- game
    std::optional<GameView> game;
    std::optional<std::uint64_t> last_finished_gid;
    std::optional<GameView> last_finished;   // kept for replay / analysis after the server forgets it

    // ---- premove (one queued move, like lichess default)
    std::optional<std::string> premove;

    Update apply(const json &msg, Clock::time_point now = Clock::now());

    Role my_role() const;
    bool my_turn() const;
    long long remaining_ms(bool white, Clock::time_point now = Clock::now()) const;

    // Checks a move against the local board before it is sent; returns the request.
    std::optional<json> make_move_request(const std::string &uci, std::string &why) const;
    bool set_premove(const std::string &uci, std::string &why);
    void cancel_premove() { premove.reset(); }

    // Pending make_move we sent (for optimistic UI and stale handling).
    std::optional<std::string> pending_move;

    // Clears game related state when the connection is lost (session is gone on the server).
    void reset_session();

private:
    void on_game_state(const json &m, Clock::time_point now, Update &u, bool finished_event);
    void on_move_made(const json &m, Clock::time_point now, Update &u);
    void on_history(const json &m, Update &u);
    void try_premove(Update &u);
};

// Rebuild the board after `ply` moves from a move list (for replay).
std::optional<chess::Board> board_at(const std::string &start_fen,
                                     const std::vector<std::string> &moves, std::size_t ply);

}  // namespace ncc
