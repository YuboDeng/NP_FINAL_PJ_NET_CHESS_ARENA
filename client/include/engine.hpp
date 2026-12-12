#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

namespace ncc {

struct SearchLimit {
    int movetime_ms = 0;   // 0 = unused
    int depth = 0;         // 0 = unused
    long long nodes = 0;   // 0 = unused
};

struct EngineInfo {
    int depth = 0;
    bool has_score = false;
    bool mate = false;     // score is "mate in N" (N > 0: side to move mates)
    int score = 0;         // centipawns or mate distance, from the side to move
    std::vector<std::string> pv;
};

struct EngineResult {
    std::uint64_t id = 0;
    std::string bestmove;  // "(none)" when there is no legal move
    EngineInfo info;       // last info line of the search
};

// Stockfish (or any UCI engine) running as a child process connected by pipes.
// The engine stdout fd is nonblocking and can be added to the caller's select().
// Only one search runs at a time; a new go() while busy stops the old search and its
// result is dropped (stale), then the new search starts after the old bestmove.
class Engine {
public:
    Engine() = default;
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    bool start(const std::string &path = "/usr/games/stockfish", int timeout_ms = 5000);
    void quit();

    bool running() const { return pid_ > 0; }
    int fd() const { return out_fd_; }
    bool busy() const { return active_.has_value() || pending_.has_value(); }
    const std::string &name() const { return name_; }
    const std::string &error() const { return error_; }

    bool set_option(const std::string &name, const std::string &value);
    // 1..8 difficulty: maps to Skill Level and a default think time.
    bool set_level(int level);
    int level_movetime() const { return level_movetime_; }
    bool new_game();
    bool sync(int timeout_ms = 5000);  // isready / readyok, blocking

    std::uint64_t go(const std::string &fen, const std::vector<std::string> &moves, SearchLimit lim);
    void cancel();  // stop and drop whatever is running or queued

    // Call when fd() is readable. Finished searches are appended to out.
    // Returns false if the engine died.
    bool on_readable(std::vector<EngineResult> &out, EngineInfo *latest = nullptr);

    // Blocking helper for tests and tools.
    std::optional<EngineResult> wait(std::uint64_t id, int timeout_ms);

    static bool parse_info(const std::string &line, EngineInfo &info);

private:
    struct Request {
        std::uint64_t id;
        std::string fen;
        std::vector<std::string> moves;
        SearchLimit lim;
        bool cancelled = false;
    };

    pid_t pid_ = -1;
    int in_fd_ = -1;   // we write to engine stdin
    int out_fd_ = -1;  // we read engine stdout
    std::string rx_;
    std::string name_;
    std::string error_;
    std::uint64_t next_id_ = 1;
    int level_movetime_ = 500;
    std::optional<Request> active_;
    std::optional<Request> pending_;
    EngineInfo cur_info_;

    bool write_line(const std::string &line);
    bool read_until(const std::string &prefix, int timeout_ms, std::vector<std::string> *lines = nullptr);
    bool read_lines(std::vector<std::string> &lines, int timeout_ms);
    void send_go(const Request &r);
};

// Score from white's point of view in centipawns (mate mapped to +-(10000 - n)).
int white_cp(const EngineInfo &info, bool white_to_move);
std::string score_text(const EngineInfo &info, bool white_to_move);

// Post-game analysis: evaluates every position of a game one after another.
class Analyzer {
public:
    struct MoveReport {
        int ply = 0;
        std::string uci, san;
        int eval_before = 0;   // white POV, cp
        int eval_after = 0;
        int loss = 0;          // cp lost by the mover
        std::string best;      // engine best move in the position before
        std::string label;     // "", "inaccuracy", "mistake", "blunder"
    };

    bool start(Engine &engine, const std::string &start_fen, const std::vector<std::string> &moves,
               SearchLimit lim);
    // Feed engine results; returns true when the whole game is done.
    bool on_result(Engine &engine, const EngineResult &r);

    // External mode (evaluations come from the server): begin, then for each
    // next_index() position feed the white-POV score and best move until !active().
    bool begin(const std::string &start_fen, const std::vector<std::string> &moves);
    std::size_t next_index() const { return evals_.size(); }
    void feed(int white_cp, const std::string &best);
    void stop() { active_ = false; waiting_ = 0; }
    bool active() const { return active_; }
    int progress() const { return static_cast<int>(evals_.size()); }
    int total() const { return static_cast<int>(moves_.size()) + 1; }
    std::vector<MoveReport> report() const;
    std::string summary() const;

private:
    bool active_ = false;
    std::string start_fen_;
    std::vector<std::string> moves_;
    std::vector<std::string> fens_;
    std::vector<int> evals_;        // white POV per position
    std::vector<std::string> best_;
    SearchLimit lim_;
    std::uint64_t waiting_ = 0;
    void next(Engine &engine);
    void skip_final();   // positions that are already over need no search
};

}  // namespace ncc
