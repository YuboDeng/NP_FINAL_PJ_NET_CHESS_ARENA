#include "engine.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <sys/select.h>
#include <sys/wait.h>
#include <unistd.h>

#include "chess_util.hpp"

namespace ncc {

using SteadyClock = std::chrono::steady_clock;

Engine::~Engine() { quit(); }

bool Engine::start(const std::string &path, int timeout_ms) {
    quit();
    error_.clear();
    std::signal(SIGPIPE, SIG_IGN);

    int to_child[2], from_child[2];
    if (pipe(to_child) < 0) { error_ = strerror(errno); return false; }
    if (pipe(from_child) < 0) {
        error_ = strerror(errno);
        ::close(to_child[0]); ::close(to_child[1]);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        error_ = std::string("fork: ") + strerror(errno);
        ::close(to_child[0]); ::close(to_child[1]);
        ::close(from_child[0]); ::close(from_child[1]);
        return false;
    }
    if (pid == 0) {
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        ::close(to_child[0]); ::close(to_child[1]);
        ::close(from_child[0]); ::close(from_child[1]);
        execl(path.c_str(), path.c_str(), static_cast<char *>(nullptr));
        _exit(127);
    }
    ::close(to_child[0]);
    ::close(from_child[1]);
    pid_ = pid;
    in_fd_ = to_child[1];
    out_fd_ = from_child[0];
    fcntl(in_fd_, F_SETFD, FD_CLOEXEC);
    fcntl(out_fd_, F_SETFD, FD_CLOEXEC);
    int fl = fcntl(out_fd_, F_GETFL, 0);
    fcntl(out_fd_, F_SETFL, fl | O_NONBLOCK);

    std::vector<std::string> lines;
    if (!write_line("uci") || !read_until("uciok", timeout_ms, &lines)) {
        if (error_.empty()) error_ = "engine did not answer uci (is " + path + " installed?)";
        quit();
        return false;
    }
    for (const auto &l : lines) {
        if (l.rfind("id name ", 0) == 0) name_ = l.substr(8);
    }
    return sync(timeout_ms);
}

void Engine::quit() {
    if (pid_ > 0) {
        write_line("quit");
        ::close(in_fd_);
        in_fd_ = -1;
        // Give it a moment to exit by itself, then make sure.
        for (int i = 0; i < 50; ++i) {
            if (waitpid(pid_, nullptr, WNOHANG) == pid_) { pid_ = -1; break; }
            usleep(10000);
        }
        if (pid_ > 0) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
    }
    if (in_fd_ >= 0) ::close(in_fd_);
    if (out_fd_ >= 0) ::close(out_fd_);
    pid_ = -1;
    in_fd_ = out_fd_ = -1;
    rx_.clear();
    active_.reset();
    pending_.reset();
}

bool Engine::write_line(const std::string &line) {
    if (in_fd_ < 0) return false;
    std::string s = line + "\n";
    std::size_t off = 0;
    while (off < s.size()) {
        ssize_t n = ::write(in_fd_, s.data() + off, s.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { error_ = std::string("write to engine: ") + strerror(errno); return false; }
        off += static_cast<std::size_t>(n);
    }
    return true;
}

bool Engine::read_lines(std::vector<std::string> &lines, int timeout_ms) {
    if (out_fd_ < 0) return false;
    if (timeout_ms > 0) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(out_fd_, &r);
        timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        int rc = select(out_fd_ + 1, &r, nullptr, nullptr, &tv);
        if (rc < 0 && errno != EINTR) { error_ = strerror(errno); return false; }
        if (rc <= 0) return true;
    }
    char buf[4096];
    for (;;) {
        ssize_t n = ::read(out_fd_, buf, sizeof buf);
        if (n > 0) { rx_.append(buf, static_cast<std::size_t>(n)); continue; }
        if (n == 0) { error_ = "engine exited"; return false; }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        error_ = strerror(errno);
        return false;
    }
    std::size_t start = 0, nl;
    while ((nl = rx_.find('\n', start)) != std::string::npos) {
        std::string l = rx_.substr(start, nl - start);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
        start = nl + 1;
    }
    rx_.erase(0, start);
    return true;
}

bool Engine::read_until(const std::string &prefix, int timeout_ms, std::vector<std::string> *out) {
    auto deadline = SteadyClock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - SteadyClock::now()).count();
        if (left <= 0) { error_ = "timeout waiting for " + prefix; return false; }
        std::vector<std::string> lines;
        if (!read_lines(lines, static_cast<int>(left))) return false;
        for (const auto &l : lines) {
            if (out) out->push_back(l);
            if (l.rfind(prefix, 0) == 0) return true;
        }
    }
}

bool Engine::set_option(const std::string &name, const std::string &value) {
    return write_line("setoption name " + name + " value " + value);
}

bool Engine::set_level(int level) {
    level = std::clamp(level, 1, 8);
    // level 1 ~ beginner, level 8 = full strength with more time.
    static const int skill[9] = {0, 0, 3, 6, 9, 12, 15, 18, 20};
    static const int movetime[9] = {0, 50, 100, 150, 200, 300, 500, 800, 1000};
    level_movetime_ = movetime[level];
    return set_option("Skill Level", std::to_string(skill[level]));
}

bool Engine::new_game() { return write_line("ucinewgame") && sync(); }

bool Engine::sync(int timeout_ms) {
    if (busy()) return true;  // cannot interleave with a search; isready is answered anyway
    return write_line("isready") && read_until("readyok", timeout_ms);
}

void Engine::send_go(const Request &r) {
    std::string pos = "position fen " + r.fen;
    if (!r.moves.empty()) {
        pos += " moves";
        for (const auto &m : r.moves) pos += " " + m;
    }
    write_line(pos);
    std::string go = "go";
    if (r.lim.depth > 0) go += " depth " + std::to_string(r.lim.depth);
    if (r.lim.movetime_ms > 0) go += " movetime " + std::to_string(r.lim.movetime_ms);
    if (r.lim.nodes > 0) go += " nodes " + std::to_string(r.lim.nodes);
    if (r.lim.depth <= 0 && r.lim.movetime_ms <= 0 && r.lim.nodes <= 0) go += " movetime 500";
    cur_info_ = EngineInfo{};
    write_line(go);
}

std::uint64_t Engine::go(const std::string &fen, const std::vector<std::string> &moves, SearchLimit lim) {
    Request r{next_id_++, fen, moves, lim, false};
    if (!active_) {
        active_ = r;
        send_go(r);
    } else {
        if (!active_->cancelled) {
            active_->cancelled = true;
            write_line("stop");
        }
        pending_ = r;  // replaces an older queued request, which never ran
    }
    return r.id;
}

void Engine::cancel() {
    pending_.reset();
    if (active_ && !active_->cancelled) {
        active_->cancelled = true;
        write_line("stop");
    }
}

bool Engine::parse_info(const std::string &line, EngineInfo &info) {
    std::istringstream is(line);
    std::string tok;
    is >> tok;
    if (tok != "info") return false;
    EngineInfo tmp = info;
    bool scored = false;
    while (is >> tok) {
        if (tok == "string") return false;
        if (tok == "multipv") {
            int k = 1;
            is >> k;
            if (k != 1) return false;
        } else if (tok == "depth") {
            is >> tmp.depth;
        } else if (tok == "score") {
            std::string kind;
            int v = 0;
            is >> kind >> v;
            tmp.has_score = true;
            tmp.mate = kind == "mate";
            tmp.score = v;
            scored = true;
        } else if (tok == "pv") {
            tmp.pv.clear();
            while (is >> tok) tmp.pv.push_back(tok);
        }
    }
    if (!scored) return false;  // currmove / hashfull lines
    info = tmp;
    return true;
}

bool Engine::on_readable(std::vector<EngineResult> &out, EngineInfo *latest) {
    std::vector<std::string> lines;
    bool alive = read_lines(lines, 0);
    for (const auto &l : lines) {
        if (l.rfind("info", 0) == 0) {
            if (parse_info(l, cur_info_) && latest) *latest = cur_info_;
        } else if (l.rfind("bestmove", 0) == 0) {
            std::istringstream is(l);
            std::string tok, best;
            is >> tok >> best;
            if (active_ && !active_->cancelled) {
                out.push_back(EngineResult{active_->id, best, cur_info_});
            }
            active_.reset();
            if (pending_) {
                active_ = pending_;
                pending_.reset();
                send_go(*active_);
            }
        }
    }
    if (!alive) {
        active_.reset();
        pending_.reset();
    }
    return alive;
}

std::optional<EngineResult> Engine::wait(std::uint64_t id, int timeout_ms) {
    auto deadline = SteadyClock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - SteadyClock::now()).count();
        if (left <= 0) return std::nullopt;
        fd_set r;
        FD_ZERO(&r);
        FD_SET(out_fd_, &r);
        timeval tv{static_cast<long>(left / 1000), static_cast<long>((left % 1000) * 1000)};
        int rc = select(out_fd_ + 1, &r, nullptr, nullptr, &tv);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return std::nullopt;
        std::vector<EngineResult> res;
        if (!on_readable(res)) return std::nullopt;
        for (auto &x : res) if (x.id == id) return x;
    }
}

int white_cp(const EngineInfo &info, bool white_to_move) {
    int v;
    if (info.mate) v = info.score > 0 ? 10000 - info.score : -10000 - info.score;
    else v = info.score;
    return white_to_move ? v : -v;
}

std::string score_text(const EngineInfo &info, bool white_to_move) {
    if (!info.has_score) return "?";
    int s = white_to_move ? info.score : -info.score;
    char buf[32];
    if (info.mate) std::snprintf(buf, sizeof buf, "#%d", s);
    else std::snprintf(buf, sizeof buf, "%+.2f", s / 100.0);
    return buf;
}

// ---------------------------------------------------------------- Analyzer

bool Analyzer::begin(const std::string &start_fen, const std::vector<std::string> &moves) {
    chess::Board b;
    if (!b.setFen(start_fen)) return false;
    fens_.clear();
    fens_.push_back(b.getFen());
    for (const auto &m : moves) {
        if (!apply_uci(b, m)) return false;
        fens_.push_back(b.getFen());
    }
    start_fen_ = start_fen;
    moves_ = moves;
    evals_.clear();
    best_.clear();
    waiting_ = 0;
    active_ = true;
    skip_final();
    return true;
}

void Analyzer::skip_final() {
    while (evals_.size() < fens_.size()) {
        chess::Board b;
        b.setFen(fens_[evals_.size()]);
        auto over = local_game_over(b);
        if (over.first.empty()) return;
        evals_.push_back(over.first == "draw" ? 0 : (over.first == "white_win" ? 10000 : -10000));
        best_.push_back("");
    }
    active_ = false;
}

void Analyzer::feed(int white_cp, const std::string &best) {
    if (!active_) return;
    evals_.push_back(white_cp);
    best_.push_back(best);
    skip_final();
}

bool Analyzer::start(Engine &engine, const std::string &start_fen, const std::vector<std::string> &moves,
                     SearchLimit lim) {
    if (!begin(start_fen, moves)) return false;
    lim_ = lim;
    if (!engine.busy()) engine.new_game();
    next(engine);
    return true;
}

void Analyzer::next(Engine &engine) {
    if (!active_) return;
    waiting_ = engine.go(fens_[evals_.size()], {}, lim_);
}

bool Analyzer::on_result(Engine &engine, const EngineResult &r) {
    if (!active_ || r.id != waiting_) return false;
    chess::Board b;
    b.setFen(fens_[evals_.size()]);
    bool wtm = b.sideToMove() == chess::Color::WHITE;
    feed(white_cp(r.info, wtm), r.bestmove);
    next(engine);
    return !active_;
}

std::vector<Analyzer::MoveReport> Analyzer::report() const {
    std::vector<MoveReport> out;
    for (std::size_t i = 0; i < moves_.size() && i + 1 < evals_.size(); ++i) {
        MoveReport m;
        m.ply = static_cast<int>(i) + 1;
        m.uci = moves_[i];
        chess::Board b;
        b.setFen(fens_[i]);
        bool white_moved = b.sideToMove() == chess::Color::WHITE;
        m.san = to_san(b, moves_[i]);
        m.eval_before = evals_[i];
        m.eval_after = evals_[i + 1];
        auto clampcp = [](int v) { return std::clamp(v, -1000, 1000); };
        int before = clampcp(white_moved ? evals_[i] : -evals_[i]);
        int after = clampcp(white_moved ? evals_[i + 1] : -evals_[i + 1]);
        m.loss = std::max(0, before - after);
        m.best = best_[i];
        if (m.best == m.uci) m.loss = 0;
        if (m.loss >= 300) m.label = "blunder";
        else if (m.loss >= 100) m.label = "mistake";
        else if (m.loss >= 50) m.label = "inaccuracy";
        out.push_back(m);
    }
    return out;
}

std::string Analyzer::summary() const {
    int cnt[2][3] = {};
    long long loss[2] = {0, 0};
    int n[2] = {0, 0};
    for (const auto &m : report()) {
        int side = (m.ply % 2 == 1) ? 0 : 1;  // assumes white moves first in start_fen
        loss[side] += m.loss;
        n[side]++;
        if (m.label == "inaccuracy") cnt[side][0]++;
        if (m.label == "mistake") cnt[side][1]++;
        if (m.label == "blunder") cnt[side][2]++;
    }
    std::ostringstream os;
    const char *names[2] = {"white", "black"};
    for (int s = 0; s < 2; ++s) {
        os << names[s] << ": avg loss " << (n[s] ? loss[s] / n[s] : 0) << " cp, " << cnt[s][0]
           << " inaccuracies, " << cnt[s][1] << " mistakes, " << cnt[s][2] << " blunders\n";
    }
    return os.str();
}

}  // namespace ncc
