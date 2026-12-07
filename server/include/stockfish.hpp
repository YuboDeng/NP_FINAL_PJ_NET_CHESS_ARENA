#pragma once

#include <string>
#include <chrono>
#include <sys/types.h>
#include <vector>
#include <sys/wait.h>
#include <sys/select.h>

enum class engine_state {
    STARTING,
    WAIT_UCIOK,
    WAIT_READYOK,
    IDLE,
    SEARCHING,
    STOPPING,
    DEAD
};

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
    };

    bool start_engine(engine_instance &engine);
    void close_pipes(engine_instance &engine);
    void terminate_engine(engine_instance &engine);

    std::vector<engine_instance> engines;
    void reap_engines();

    void shutdown();

    void prepare_command(engine_instance &engine, const std::string &command);
    bool handle_writable(engine_instance &engine);
    bool handle_readable(engine_instance &engine);
    void process_buffer(engine_instance &engine);
    void handle_uci_line(engine_instance &engine, const std::string &line);

    // prevent app crash
    static constexpr auto restart_cooldown = std::chrono::seconds(5);
    void restart_dead_engines();

public:
    stockfish_manager(std::size_t pool_size = 2);
    ~stockfish_manager();

    void prepare_fdsets(fd_set &rset, fd_set &wset, int &maxfdp1) const;
    void process_events(const fd_set &rset, const fd_set &wset);

    void tick();
};