#pragma once

#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "chess_util.hpp"
#include "client_state.hpp"
#include "engine.hpp"
#include "net_client.hpp"

namespace ncc {

struct Options {
    std::string host = "127.0.0.1";
    std::uint16_t port = 8080;
    std::string name;
    std::string engine_path = "/usr/games/stockfish";
    bool use_engine = true;
    bool offline = false;
    bool print_json = false;
    bool reconnect = true;
    bool exit_on_eof = true;
    bool show_board = true;
};

struct LocalGame {  // offline game against Stockfish
    chess::Board board{START_FEN};
    std::vector<std::string> moves;
    bool human_white = true;
    int level = 3;
    std::uint64_t req = 0;
    bool active = false;
};

struct Replay {
    std::string start_fen = START_FEN;
    std::vector<std::string> moves;
    std::size_t ply = 0;
    bool loaded = false;
};

// Client core shared by the text client and the GUI: connection, reconnect,
// server message handling, premove, Stockfish, replay and analysis.
// Text commands (see help) are the single entry point for user actions.
class App {
public:
    explicit App(Options o) : opt(std::move(o)) {}

    // Output sink; default prints to stdout. note=true for status lines ("* ...").
    std::function<void(const std::string &, bool note)> sink;
    // Called for every server message after the state was updated (GUI bookkeeping).
    std::function<void(const json &)> on_message;

    void start();                         // connect (unless offline) and log in with --name
    void submit(const std::string &line) { commands.push_back(line); }
    // One event loop round: run queued commands, reconnect, select() on socket,
    // engine and optionally extra_fd (e.g. stdin). Returns false when the app should quit.
    bool step(int timeout_ms, int extra_fd = -1, bool *extra_ready = nullptr);
    void shutdown();

    bool idle() const;
    bool busy_engine() const {
        return analyzer.active() || local.req || bot_req || hint_req || eval_req || hint_pending() || srv_eval_job;
    }
    bool hint_pending() const { return hint_req || srv_hint_ack || srv_hint_job; }
    bool eval_pending() const { return eval_req || srv_eval_ack || srv_eval_job; }

    Options opt;
    NetClient net;
    ClientState st;
    Engine engine;
    Analyzer analyzer;
    LocalGame local;
    Replay replay;

    bool quit = false;
    std::deque<std::string> commands;

    // scripted waiting: "wait <type> [ms]"
    std::string wait_type;
    Clock::time_point wait_deadline{};
    Clock::time_point sleep_until{};

    // reconnect
    bool want_connected = false;
    int reconnect_attempt = 0;
    Clock::time_point next_reconnect{};
    std::optional<std::uint64_t> resume_gid;
    std::string resume_token;             // latest token from guest_login / resume (rotates)
    int resume_tries = 0;
    Clock::time_point resume_retry_at{};

    // heartbeat: the server drops connections that send nothing for 30 s
    static constexpr std::chrono::seconds ping_interval{10};
    Clock::time_point last_ping{};

    // engine use while online
    int bot_level = 0;  // 0 = off
    std::uint64_t bot_req = 0, bot_rev = 0;
    std::uint64_t hint_req = 0, hint_rev = 0;
    bool live_eval = false;
    std::uint64_t eval_req = 0;

    // server-side Stockfish jobs (training hints/evaluation, post-game analysis)
    std::optional<std::uint64_t> srv_hint_job, srv_eval_job, srv_analysis_job;
    bool srv_hint_ack = false, srv_eval_ack = false;   // request sent, waiting for the job id
    bool server_analysis = false;
    std::uint64_t srv_analysis_gid = 0;

    // last results, for the GUI
    std::string hint_move;            // UCI of the last hint
    std::string hint_fen;             // position the hint is for (shown only while it is current)
    std::string eval_text;            // last evaluation text (white POV)
    std::vector<Analyzer::MoveReport> analysis;

    Clock::time_point last_clock_print{};
    Clock::time_point last_cmd{};

    void out(const std::string &s);
    void note(const std::string &s);

    bool do_connect();
    void on_disconnect(const std::string &why);
    void send(const json &m);
    void login_or_resume();
    void clear_server_jobs();
    void handle_server(const json &m);
    void handle_line(const std::string &line);
    void handle_engine(const EngineResult &r);
    void after_update(const Update &u);
    void print_game();
    void print_help();
    void move_cmd(const std::string &uci);
    void local_move(const std::string &uci);
    void local_engine_turn();
    void maybe_bot();
    void maybe_eval();
    void load_replay();
    void show_replay();
    bool engine_ok();
    std::uint64_t parse_u64(const std::string &s, bool &ok);

    std::optional<chess::Board> current_board() const;
    bool training_assisted() const;
    bool local_view_active() const;
    void handle_server_ai(const json &m, const std::string &type);
    void next_server_analysis();
    void report_analysis();
};

}  // namespace ncc
