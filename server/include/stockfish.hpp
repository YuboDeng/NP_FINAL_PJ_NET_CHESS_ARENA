#pragma once

#include <string>
#include <chrono>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <optional>
#include <deque>
#include <sys/types.h>
#include <sys/select.h>

enum class engine_state {
    STARTING,

    WAIT_UCIOK,
    WAIT_READYOK,

    IDLE,
    PREPARING,
    SEARCHING,
    STOPPING,

    DEAD
};


// search job

enum class search_purpose {
    AI_MOVE,
    HINT,
    EVALUATION,
    POST_GAME_ANALYSIS
};

using jobid = std::uint64_t;

struct search_job {
    jobid id;

    std::uint64_t gid;
    std::uint64_t revision;

    std::optional<std::uint64_t> requester;

    search_purpose purpose;

    std::vector<std::string> moves;

    int movetime_ms = 1000;
    int skill_level = 20;
};


// search information

enum class score_type {
    CP,
    MATE
};

enum class score_bound {
    EXACT,
    LOWERBOUND,
    UPPERBOUND
};

struct search_score {
    score_type type;
    int value;

    score_bound bound = score_bound::EXACT;
};

struct search_info {
    int depth = 0;
    int seldepth = 0;

    std::optional<search_score> score;

    std::uint64_t nodes = 0;
    std::uint64_t nps = 0;

    int time_ms = 0;

    std::vector<std::string> pv;
};


// search result

enum class search_status {
    SUCCESS,
    FAILED,
    CANCELLED,
    TIMEOUT
};

struct search_result {
    search_job job;

    search_status status = search_status::FAILED;

    std::optional<std::string> bestmove;
    std::optional<std::string> ponder;

    std::optional<search_info> info;

    std::string error;
};


// stockfish manager

class stockfish_manager {

    struct engine_instance {
        pid_t pid = -1;

        int readfd = -1;
        int writefd = -1;

        engine_state state = engine_state::DEAD;

        std::string rx_buffer;
        std::string tx_buffer;

        std::chrono::steady_clock::time_point state_deadline{};
        std::chrono::steady_clock::time_point next_restart_at{};

        std::optional<search_job> active_job;
        std::optional<search_info> latest_info;

        bool cancel_requested = false;
    };

    struct pending_job {
        search_job job;

        std::chrono::steady_clock::time_point deadline;
    };


    std::vector<engine_instance> engines;

    std::deque<pending_job> pending_jobs;
    std::deque<search_result> completed_results;

    jobid next_job_id = 1;

    static constexpr std::size_t max_outstanding_jobs = 64;
    static constexpr auto queue_timeout = std::chrono::seconds(30);
    static constexpr auto restart_cooldown = std::chrono::seconds(5);


    bool start_engine(engine_instance &engine);
    void close_pipes(engine_instance &engine);
    void terminate_engine(
        engine_instance &engine,
        search_status status = search_status::FAILED,
        const std::string &error = "Engine failure"
    );

    void reap_engines();
    void restart_dead_engines();

    void shutdown();


    // nonblocking IPC

    void prepare_command(
        engine_instance &engine,
        const std::string &command
    );

    bool handle_writable(engine_instance &engine);
    bool handle_readable(engine_instance &engine);


    // UCI message processing

    void process_buffer(engine_instance &engine);

    void handle_uci_line(
        engine_instance &engine,
        const std::string &line
    );


    // UCI parsing and validation

    static bool is_valid_uci_move(const std::string &move);

    std::optional<search_info> parse_info(const std::string &line);

    static bool parse_bestmove(
        const std::string &line,
        std::optional<std::string> &bestmove,
        std::optional<std::string> &ponder
    );


    void schedule_jobs();

    // search execution

    bool start_search(
        engine_instance &engine,
        const search_job &job
    );

    void begin_search(engine_instance &engine);

    void finish_search(
        engine_instance &engine,
        const std::string &line
    );

    void finish_cancelled_search(engine_instance &engine);

    void fail_active_job(
        engine_instance &engine,
        search_status status,
        const std::string &error
    );


public:

    stockfish_manager(std::size_t pool_size = 2);
    ~stockfish_manager();

    stockfish_manager(const stockfish_manager &) = delete;
    stockfish_manager &operator=(const stockfish_manager &) = delete;
    stockfish_manager(stockfish_manager &&) = delete;
    stockfish_manager &operator= (stockfish_manager &&) = delete;

    void prepare_fdsets(fd_set &rset, fd_set &wset, int &maxfdp1) const;

    void process_events(const fd_set &rset, const fd_set &wset);

    void tick();

    std::optional<jobid> submit_job(search_job job);

    bool cancel_job(jobid id);

    std::optional<search_result> pop_result();
};