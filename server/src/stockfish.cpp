#include "stockfish.hpp"

#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#include <signal.h>
#include <cstdio>
#include <stdexcept>
#include <iostream>

bool stockfish_manager::start_engine(engine_instance &engine) {
    if (engine.pid != -1 || engine.readfd != -1 || engine.writefd != -1) return false;

    // pipe fd rw
    int to_engine[2] = {-1, -1};
    int from_engine[2] = {-1, -1};

    // O_CLOSEXEC : automatically close those fds after exec
    if (pipe2(to_engine, O_CLOEXEC) < 0) return false;
    if (pipe2(from_engine, O_CLOEXEC) < 0) {
        close(to_engine[0]);
        close(to_engine[1]);
        return false;
    }

    auto cleanup = [&]() {
        close(to_engine[0]);
        close(to_engine[1]);
        close(from_engine[0]);
        close(from_engine[1]);
    };

    // ensure pipe fd do not overlap stdin/out/err
    if (to_engine[0] <= STDERR_FILENO || to_engine[1] <= STDERR_FILENO || 
        from_engine[0] <= STDERR_FILENO || from_engine[1] <= STDERR_FILENO) {
        cleanup();
        return false;
    }

    // non block par process 
    int flags;
    flags = fcntl(to_engine[1], F_GETFL, 0);

    if (flags < 0 || fcntl(to_engine[1], F_SETFL, flags | O_NONBLOCK) < 0) {
        cleanup();
        return false;
    }

    flags = fcntl(from_engine[0], F_GETFL, 0);

    if (flags < 0 || fcntl(from_engine[0], F_SETFL, flags | O_NONBLOCK) < 0) {
        cleanup();
        return false;
    }

    pid_t pid = fork();

    if (pid < 0) {
        cleanup();
        return false;
    }

    if (pid == 0) {
        if (dup2(to_engine[0], STDIN_FILENO) < 0) _exit(127);

        if (dup2(from_engine[1], STDOUT_FILENO) < 0) _exit(127);

        close(to_engine[0]);
        close(to_engine[1]);
        close(from_engine[0]);
        close(from_engine[1]);

        execl("/usr/games/stockfish", "stockfish", static_cast<char *>(nullptr));

        _exit(127);
    }

    close(to_engine[0]);
    close(from_engine[1]);

    engine.pid = pid;
    engine.readfd = from_engine[0];
    engine.writefd = to_engine[1];

    engine.rx_buffer.clear();
    engine.tx_buffer = "uci\n";

    engine.state = engine_state::WAIT_UCIOK;

    engine.state_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);

    return true;
}

void stockfish_manager::close_pipes(engine_instance &engine) {
    if (engine.readfd != -1) {
        close(engine.readfd);
        engine.readfd = -1;
    }

    if (engine.writefd != -1) {
        close(engine.writefd);
        engine.writefd = -1;
    }
}

void stockfish_manager::terminate_engine(engine_instance &engine) {
    close_pipes(engine);

    if (engine.pid > 0) {
        if (kill(engine.pid, SIGKILL) < 0) {
            if (errno != ESRCH) std::perror("kill");
        }
    }

    engine.state = engine_state::DEAD;

    engine.rx_buffer.clear();
    engine.tx_buffer.clear();

    engine.state_deadline = {};
}

void stockfish_manager::reap_engines() {
    for (auto &engine : engines) {

        if (engine.pid <= 0) continue;

        int status;

        pid_t ret = waitpid(engine.pid, &status, WNOHANG);

        if (ret == 0) continue;

        if (ret < 0) {
            if (errno == EINTR) continue;

            if (errno != ECHILD) {
                std::perror("waitpid");
                continue;
            }
        }

        engine.pid = -1;
        close_pipes(engine);
        engine.state = engine_state::DEAD;

        engine.rx_buffer.clear();
        engine.tx_buffer.clear();

        engine.state_deadline = {};
    }
}

stockfish_manager::stockfish_manager(std::size_t pool_size){

    if (pool_size == 0 || pool_size > 8) {
        throw std::invalid_argument("Invalid stockfish configuration");
    }

    engines.resize(pool_size);

    try {
        for (auto &engine : engines) {
            if (!start_engine(engine)) {
                throw std::runtime_error("Failed to create stockfish process");
            }
        }
    }
    catch (...) {
        shutdown();
        throw;
    }
}

stockfish_manager::~stockfish_manager() {
    shutdown();
}

void stockfish_manager::shutdown() {
    for (auto &engine : engines) {
        terminate_engine(engine);

        if (engine.pid <= 0) continue;

        pid_t ret;

        do {
            ret = waitpid(engine.pid, nullptr, 0);
        } while (ret < 0 && errno == EINTR);

        if (ret > 0 || (ret < 0 && errno == ECHILD)) engine.pid = -1;
        else if (ret < 0) std::perror("waitpid");
    }
}

void stockfish_manager::prepare_command(engine_instance &engine, const std::string &command) {
    engine.tx_buffer.append(command).push_back('\n');
}

bool stockfish_manager::handle_writable(engine_instance &engine) {
    if (engine.writefd == -1) return false;

    if (engine.tx_buffer.empty()) return true;

    ssize_t n = write(
        engine.writefd,
        engine.tx_buffer.data(),
        engine.tx_buffer.size()
    );

    if (n > 0) {
        engine.tx_buffer.erase(0, n);
        return true;
    }
    else if (n == 0) return false;
    else {
        if (errno == EINTR) return true;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;

        return false;
    }
}

bool stockfish_manager::handle_readable(engine_instance &engine) {
    if (engine.readfd == -1) return false;

    char buf[4096];

    ssize_t n = read(engine.readfd, buf, sizeof(buf));

    if (n > 0) {
        engine.rx_buffer.append(buf, n);

        process_buffer(engine);

        return true;
    }
    else if (n == 0) return false;
    else {
        if (errno == EINTR) return true;

        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;

        return false;
    }
}

void stockfish_manager::process_buffer(engine_instance &engine) {
    std::size_t pos;

    while (
        engine.state != engine_state::DEAD &&
        (pos = engine.rx_buffer.find('\n')) != std::string::npos
    ) {
        std::string line = engine.rx_buffer.substr(0, pos);

        engine.rx_buffer.erase(0, pos + 1);

        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (line.empty()) continue;

        handle_uci_line(engine, line);
    }
}

void stockfish_manager::handle_uci_line(engine_instance &engine, const std::string &line) {
    if (engine.state == engine_state::WAIT_UCIOK) {
        if (line != "uciok") return;

        prepare_command(engine, "setoption name Threads value 1");
        prepare_command(engine, "setoption name Hash value 16");
        prepare_command(engine, "setoption name Ponder value false");
        prepare_command(engine, "setoption name MultiPV value 1");

        prepare_command(engine, "isready");

        engine.state = engine_state::WAIT_READYOK;

        engine.state_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);

        return;
    }

    if (engine.state == engine_state::WAIT_READYOK) {
        if (line != "readyok") return;

        engine.state = engine_state::IDLE;

        engine.state_deadline = {};

        return;
    }
}

void stockfish_manager::prepare_fdsets(fd_set &rset, fd_set &wset, int &maxfdp1) const {
    for (const auto &engine : engines) {

        if (engine.state == engine_state::DEAD) continue;

        if (engine.readfd != -1) {
            FD_SET(engine.readfd, &rset);

            if (engine.readfd >= maxfdp1) maxfdp1 = engine.readfd + 1;
        }

        if (engine.writefd != -1 && !engine.tx_buffer.empty()) {

            FD_SET(engine.writefd, &wset);

            if (engine.writefd >= maxfdp1) maxfdp1 = engine.writefd + 1;
        }
    }
}

void stockfish_manager::process_events(const fd_set &rset, const fd_set &wset) {
    for (auto &engine : engines) {

        if (engine.state == engine_state::DEAD) continue;

        if (engine.readfd != -1 && FD_ISSET(engine.readfd, &rset)) {

            if (!handle_readable(engine)) {
                terminate_engine(engine);
                continue;
            }
        }

        if (engine.state == engine_state::DEAD) continue;

        if (engine.writefd != -1 && FD_ISSET(engine.writefd, &wset)) {

            if (!handle_writable(engine)) {
                terminate_engine(engine);
                continue;
            }
        }
    }
}

void stockfish_manager::tick() {
    reap_engines();

    const auto now = std::chrono::steady_clock::now();

    for (auto &engine : engines) {
        if (engine.state == engine_state::DEAD) continue;

        if (engine.state_deadline == std::chrono::steady_clock::time_point{}) continue;

        if (now >= engine.state_deadline) terminate_engine(engine);
    }
    
    restart_dead_engines();
}

void stockfish_manager::restart_dead_engines() {
    const auto now = std::chrono::steady_clock::now();

    for (auto &engine : engines) {
        if (engine.state != engine_state::DEAD) continue;

        if (engine.pid != -1 || engine.readfd != -1 || engine.writefd != -1) continue;

        if (engine.next_restart_at == std::chrono::steady_clock::time_point{}) {

            engine.next_restart_at = now + restart_cooldown;

            continue;
        }

        if (now < engine.next_restart_at) continue;

        if (start_engine(engine)) engine.next_restart_at = {};
        else engine.next_restart_at = now + restart_cooldown;
        
    }
}