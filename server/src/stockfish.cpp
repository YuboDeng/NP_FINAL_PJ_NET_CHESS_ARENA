#include "stockfish.hpp"

#include <unistd.h>
#include <cstdlib>
#include <fcntl.h>
#include <cerrno>
#include <signal.h>
#include <cstdio>
#include <stdexcept>
#include <iostream>
#include <sstream>
#include <charconv>
#include <system_error>
#include <utility>
#include <limits>
#include <sys/wait.h>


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
        from_engine[0] <= STDERR_FILENO || from_engine[1] <= STDERR_FILENO ||
        to_engine[1] >= FD_SETSIZE || from_engine[0] >= FD_SETSIZE) {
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

    const char *engine_path = std::getenv("NETCHESS_STOCKFISH");
    if (!engine_path || !*engine_path) engine_path="/usr/games/stockfish";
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

        execl(engine_path, "stockfish", static_cast<char *>(nullptr));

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

void stockfish_manager::terminate_engine(
    engine_instance &engine,
    search_status status,
    const std::string &error
) {
    fail_active_job(engine, status, error);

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

        terminate_engine(
            engine,
            search_status::FAILED,
            "Stockfish process exited"
        );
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
        engine.active_job.reset();
        engine.latest_info.reset();
        engine.cancel_requested = false;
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
    
        if (engine.state == engine_state::IDLE && engine.tx_buffer.empty()) {
    
            engine.state_deadline = {};
        }
    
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
    
        if (engine.rx_buffer.size() > 1024 * 1024) return false;
    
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

void stockfish_manager::handle_uci_line(
    engine_instance &engine,
    const std::string &line
) {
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

    if (engine.state == engine_state::PREPARING) {
        if (line != "readyok") return;

        if (engine.cancel_requested) finish_cancelled_search(engine);
        else begin_search(engine);

        return;
    }

    if (engine.state == engine_state::SEARCHING) {
        std::istringstream iss(line);
        std::string type;

        if (!(iss >> type)) return;

        if (type == "info") {
            auto info = parse_info(line);

            if (info.has_value()) engine.latest_info = std::move(info);

            return;
        }

        if (type == "bestmove") {
            finish_search(engine, line);
            return;
        }

        return;
    }

    if (engine.state == engine_state::STOPPING) {
        std::istringstream iss(line);
        std::string type;

        if (!(iss >> type)) return;

        if (type == "bestmove") {
            std::optional<std::string> bestmove;
            std::optional<std::string> ponder;

            bool valid = parse_bestmove(line, bestmove, ponder);

            finish_cancelled_search(engine);

            if (!valid) terminate_engine(engine);
        }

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

        if (now < engine.state_deadline) continue;

        terminate_engine(
            engine,
            search_status::TIMEOUT,
            "Engine state deadline exceeded"
        );
    }

    restart_dead_engines();

    schedule_jobs();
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

bool stockfish_manager::start_search(engine_instance &engine, const search_job &job) {
    if (engine.state != engine_state::IDLE) return false;

    if (engine.active_job.has_value()) return false;

    if (engine.pid <= 0 || engine.readfd == -1 || engine.writefd == -1) return false;

    if (!engine.tx_buffer.empty()) return false;

    if (job.movetime_ms <= 0 || job.movetime_ms > 10000) return false;

    if (job.skill_level < 0 || job.skill_level > 20) return false;

    engine.active_job = job;
    engine.latest_info.reset();
    engine.cancel_requested = false;

    int skill_level = 20;

    if (job.purpose == search_purpose::AI_MOVE) skill_level = job.skill_level;

    prepare_command(
        engine,
        "setoption name Skill Level value " +
        std::to_string(skill_level)
    );

    prepare_command(engine, "ucinewgame");
    prepare_command(engine, "isready");

    engine.state = engine_state::PREPARING;

    engine.state_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);

    return true;
}

void stockfish_manager::begin_search(engine_instance &engine) {
    if (engine.state != engine_state::PREPARING) return;

    if (!engine.active_job.has_value()) {
        terminate_engine(engine);
        return;
    }

    const search_job &job = *engine.active_job;

    std::string command = "position startpos";

    if (!job.moves.empty()) {
        command += " moves";

        for (const auto &move : job.moves) {
            command += " ";
            command += move;
        }
    }

    prepare_command(engine, command);

    prepare_command(
        engine,
        "go movetime " + std::to_string(job.movetime_ms)
    );

    engine.state = engine_state::SEARCHING;

    engine.state_deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(job.movetime_ms) + std::chrono::seconds(3);
}

std::optional<search_info> stockfish_manager::parse_info(const std::string &line) {
    std::istringstream iss(line);

    std::string token;

    if (!(iss >> token) || token != "info") return std::nullopt;

    search_info info;

    bool has_depth = false;

    // parse a numeric token
    auto read_number = [&](auto &value) -> bool {
        std::string number;

        if (!(iss >> number)) return false;

        const char *first = number.data();
        const char *last = first + number.size();

        auto result = std::from_chars(first, last, value);

        return result.ec == std::errc{} && result.ptr == last;
    };

    while (iss >> token) {

        if (token == "string") return std::nullopt;

        else if (token == "depth") {
            if (!read_number(info.depth) || info.depth < 0) return std::nullopt;

            has_depth = true;
        }

        else if (token == "seldepth") {
            if (!read_number(info.seldepth) || info.seldepth < 0) return std::nullopt;
        }

        else if (token == "nodes") {
            if (!read_number(info.nodes)) return std::nullopt;
        }

        else if (token == "nps") {
            if (!read_number(info.nps)) return std::nullopt;
        }

        else if (token == "time") {
            if (!read_number(info.time_ms) || info.time_ms < 0) return std::nullopt;
        }

        else if (token == "multipv") {
            int index;

            if (!read_number(index) || index != 1) return std::nullopt;
        }

        else if (token == "score") {
            std::string type;

            if (!(iss >> type)) return std::nullopt;

            search_score score{};

            if (type == "cp") score.type = score_type::CP;

            else if (type == "mate") score.type = score_type::MATE;

            else return std::nullopt;

            if (!read_number(score.value)) return std::nullopt;

            info.score = score;
        }

        else if (token == "lowerbound") {
            if (!info.score) return std::nullopt;

            info.score->bound = score_bound::LOWERBOUND;
        }

        else if (token == "upperbound") {
            if (!info.score) return std::nullopt;

            info.score->bound = score_bound::UPPERBOUND;
        }

        else if (token == "pv") {
            std::string move;

            while (iss >> move) info.pv.push_back(move);

            break;
        }
    }

    if (!has_depth || !info.score.has_value()) return std::nullopt;

    return info;
}

bool stockfish_manager::is_valid_uci_move(const std::string &move) {
    if (move.size() != 4 && move.size() != 5) return false;

    auto valid_file = [](char c) {
        return c >= 'a' && c <= 'h';
    };

    auto valid_rank = [](char c) {
        return c >= '1' && c <= '8';
    };

    if (!valid_file(move[0]) || !valid_rank(move[1]) ||
        !valid_file(move[2]) || !valid_rank(move[3]))
        return false;

    if (move.size() == 5) {
        char promotion = move[4];

        if (promotion != 'q' && promotion != 'r' &&
            promotion != 'b' && promotion != 'n')
            return false;
    }

    return true;
}

bool stockfish_manager::parse_bestmove(
    const std::string &line,
    std::optional<std::string> &bestmove,
    std::optional<std::string> &ponder
) {
    std::istringstream iss(line);

    std::string token;
    std::string move;

    std::optional<std::string> parsed_bestmove;
    std::optional<std::string> parsed_ponder;

    if (!(iss >> token) || token != "bestmove") return false;

    if (!(iss >> move)) return false;


    if (move != "(none)" && move != "0000") {
        if (!is_valid_uci_move(move)) return false;

        parsed_bestmove = move;
    }

    if (iss >> token) {
        if (token != "ponder") return false;

        if (!(iss >> move)) return false;

        if (!parsed_bestmove.has_value()) return false;

        if (!is_valid_uci_move(move)) return false;

        parsed_ponder = move;
    }

    if (iss >> token) return false;

    bestmove = parsed_bestmove;
    ponder = parsed_ponder;

    return true;
}

std::optional<search_result> stockfish_manager::pop_result() {
    if (completed_results.empty()) return std::nullopt;

    search_result result = std::move(completed_results.front());

    completed_results.pop_front();

    return result;
}

void stockfish_manager::finish_search(engine_instance &engine, const std::string &line) {
    if (engine.state != engine_state::SEARCHING) return;

    if (!engine.active_job.has_value()) {
        terminate_engine(engine);
        return;
    }

    search_result result{};

    if (!parse_bestmove(line, result.bestmove, result.ponder)) {
        terminate_engine(
            engine,
            search_status::FAILED,
            "Invalid bestmove response"
        );
    
        return;
    }

    result.job = std::move(*engine.active_job);
    result.info = std::move(engine.latest_info);

    result.status = search_status::SUCCESS;

    completed_results.push_back(std::move(result));

    engine.active_job.reset();
    engine.latest_info.reset();

    engine.state_deadline = {};
    engine.state = engine_state::IDLE;
}

bool stockfish_manager::cancel_job(jobid id) {

    // cancel pending job
    for (auto it = pending_jobs.begin(); it != pending_jobs.end(); it++) {

        if (it->job.id != id) continue;

        search_result result{};

        result.job = std::move(it->job);
        result.status = search_status::CANCELLED;
        result.error = "Pending job cancelled";

        completed_results.push_back(std::move(result));

        pending_jobs.erase(it);

        return true;
    }

    // cancel active job
    for (auto &engine : engines) {

        if (!engine.active_job.has_value()) continue;

        if (engine.active_job->id != id) continue;

        if (engine.cancel_requested) return true;

        if (engine.state == engine_state::PREPARING) {
            engine.cancel_requested = true;
            return true;
        }

        if (engine.state == engine_state::SEARCHING) {
            prepare_command(engine, "stop");

            engine.cancel_requested = true;
            engine.state = engine_state::STOPPING;

            engine.state_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);

            return true;
        }

        return false;
    }

    return false;
}

void stockfish_manager::finish_cancelled_search(engine_instance &engine) {
    if (!engine.active_job.has_value() ||
        !engine.cancel_requested) {
        terminate_engine(engine);
        return;
    }

    search_result result{};

    result.job = std::move(*engine.active_job);
    result.status = search_status::CANCELLED;

    result.error = "Search cancelled";

    completed_results.push_back(std::move(result));

    engine.active_job.reset();
    engine.latest_info.reset();

    engine.cancel_requested = false;

    engine.state = engine_state::IDLE;

    engine.state_deadline = engine.tx_buffer.empty()? 
        std::chrono::steady_clock::time_point{} : 
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
}

void stockfish_manager::fail_active_job(
    engine_instance &engine,
    search_status status,
    const std::string &error
) {
    if (engine.active_job.has_value()) {

        search_result result{};

        result.job = std::move(*engine.active_job);

        if (engine.cancel_requested) result.status = search_status::CANCELLED;
        else result.status = status;

        result.error = error;

        completed_results.push_back(std::move(result));
    }

    engine.active_job.reset();
    engine.latest_info.reset();

    engine.cancel_requested = false;
}

std::optional<jobid> stockfish_manager::submit_job(search_job job) {

    if (job.movetime_ms <= 0 || job.movetime_ms > 10000) return std::nullopt;

    if (job.skill_level < 0 || job.skill_level > 20) return std::nullopt;

    if (job.moves.size() > 2048) return std::nullopt;

    for (const auto &move : job.moves) {
        if (!is_valid_uci_move(move)) return std::nullopt;
    }

    std::size_t outstanding = pending_jobs.size() + completed_results.size();

    for (const auto &engine : engines) {
        if (engine.active_job.has_value()) outstanding++;
    }

    if (outstanding >= max_outstanding_jobs) return std::nullopt;

    if (next_job_id == std::numeric_limits<jobid>::max()) return std::nullopt;

    jobid id = next_job_id;

    job.id = id;

    pending_jobs.emplace_back(pending_job{
        std::move(job),
        std::chrono::steady_clock::now() + queue_timeout
    });

    next_job_id++;

    return id;
}

void stockfish_manager::schedule_jobs() {
    const auto now = std::chrono::steady_clock::now();

    while (!pending_jobs.empty()) {
        auto &pending = pending_jobs.front();

        if (now < pending.deadline) break;

        search_result result{};

        result.job = std::move(pending.job);
        result.status = search_status::TIMEOUT;
        result.error = "Job queue deadline exceeded";

        completed_results.emplace_back(std::move(result));

        pending_jobs.pop_front();
    }

    for (auto &engine : engines) {
        if (pending_jobs.empty()) break;

        if (engine.state != engine_state::IDLE) continue;

        const search_job &job = pending_jobs.front().job;

        if (start_search(engine, job)) pending_jobs.pop_front();
    }
}
