
#include "session.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <sys/random.h>

namespace {
    std::optional<std::string> generate_token() {
        std::array<unsigned char, 32> bytes{};

        std::size_t offset = 0;

        while (offset < bytes.size()) {
            auto n = getrandom(
                bytes.data() + offset,
                bytes.size() - offset,
                GRND_NONBLOCK
            );

            if (n < 0 && errno == EINTR) continue;

            if (n <= 0) return std::nullopt;

            offset += static_cast<std::size_t>(n);
        }

        constexpr char hex[] = "0123456789abcdef";

        std::string token;
        token.reserve(64);

        for (auto b : bytes) {
            token.push_back(hex[b >> 4]);
            token.push_back(hex[b & 0x0F]);
        }

        return token;
    }
}

std::optional<login_result> session_manager::login(
    connid cid, userid uid, const std::string &username
) {
    // an existing connected cannot be occupied by two diff player
    session *existing = find_player_by_cid(cid);

    if (existing != nullptr && existing->uid != uid) return std::nullopt;

    // reconnection
    session *s = find_player_by_uid(uid);

    if (s != nullptr) {
        
        if (s->disconnected_at.has_value() &&
            std::chrono::steady_clock::now() - *s->disconnected_at >= reconnect_timeout)
                return std::nullopt;

        auto token = generate_token();

        if (!token.has_value()) return std::nullopt;
            
        std::optional<connid> old_cid = s->cid;

        s->cid = cid;
        s->disconnected_at = std::nullopt;
        s->resume_token = *token;

        if (old_cid == cid) old_cid = std::nullopt;

        return login_result{s->pid, old_cid};
    }

    auto token = generate_token();

    if (!token.has_value()) return std::nullopt;

    playerid pid = curr_pid++;
    sessions.emplace(
        pid,
        session{
            pid,
            uid,
            cid,
            username,
            std::nullopt,
            *token
        }
    );

    return login_result{pid, std::nullopt};
}

session *session_manager::find_player_by_uid(userid uid) {
    for (auto &[pid, s] : sessions) {
        if (s.uid == uid) return &s;
    }

    return nullptr;
}

std::optional<playerid> session_manager::guest_login(
    connid cid, const std::string &username
) {
    if (find_player_by_cid(cid) != nullptr) return std::nullopt;

    if (username.empty()) return std::nullopt;

    auto token = generate_token();

    if (!token.has_value()) return std::nullopt;

    playerid pid = curr_pid++;

    sessions.emplace(
        pid,
        session{
            pid,
            std::nullopt,
            cid,
            username,
            std::nullopt,
            *token
        }
    );

    return pid;
}

session *session_manager::find_player_by_cid(connid cid) {
    for (auto &[pid, s] : sessions) {
        if (s.cid == cid) return &s;
    }

    return nullptr;
}

std::optional<playerid> session_manager::logout(connid cid) {
    session *s = find_player_by_cid(cid);

    if (s == nullptr) return std::nullopt;

    playerid pid = s->pid;
    sessions.erase(pid);

    return pid;
}

std::optional<playerid> session_manager::disconnect(connid cid) {
    session *s = find_player_by_cid(cid);

    if (s == nullptr) return std::nullopt;

    s->cid = std::nullopt;
    s->disconnected_at = std::chrono::steady_clock::now();

    return s->pid;
}

std::vector<session>
session_manager::get_expired_sessions() const {
    std::vector<session> expired;

    auto now = std::chrono::steady_clock::now();

    for (const auto &[pid, s] : sessions) {
        if (s.disconnected_at.has_value() &&
            now - *s.disconnected_at >= reconnect_timeout) {

            expired.emplace_back(s);
        }
    }

    // eariest first 
    std::sort(
        expired.begin(),
        expired.end(),
        [](const session &a, const session &b) {
            if (a.disconnected_at != b.disconnected_at)
                return a.disconnected_at < b.disconnected_at;

            return a.pid < b.pid;
        }
    );

    return expired;
}

bool session_manager::remove_session(playerid pid) {
    return sessions.erase(pid) != 0;
}

std::optional<session>
session_manager::get_session_by_cid(connid cid) {
    auto *s = find_player_by_cid(cid);

    if (s == nullptr) return std::nullopt;

    return *s;
}

std::optional<session>
session_manager::get_session_by_pid(playerid pid) const {
    auto it = sessions.find(pid);

    if (it == sessions.end())
        return std::nullopt;

    return it->second;
}

std::optional<session> session_manager::resume(
    connid cid,
    const std::string &token
) {
    // connection already authenticated
    if (find_player_by_cid(cid) != nullptr) return std::nullopt;

    // verify the formation of a token
    if (token.size() != 64 ||
        token.find_first_not_of("0123456789abcdef") != std::string::npos)
        return std::nullopt;

    for (auto &[pid, s] : sessions) {

        if (s.resume_token != token) continue;

        // session is still online
        if (s.cid.has_value()) return std::nullopt;

        if (!s.disconnected_at.has_value()) return std::nullopt;

        // expired session
        if (std::chrono::steady_clock::now() - *s.disconnected_at >= reconnect_timeout)
            return std::nullopt;

        auto new_token = generate_token();

        if (!new_token.has_value()) return std::nullopt;

        // recover session
        s.cid = cid;
        s.disconnected_at = std::nullopt;
        s.resume_token = *new_token;

        return s;
    }

    return std::nullopt;
}

std::vector<online_player>
session_manager::get_online_players() const {
    std::vector<online_player> result;

    for (const auto &[pid, s] : sessions) {
        if (!s.cid.has_value()) continue;

        result.push_back({pid, s.username});
    }

    std::sort(
        result.begin(),
        result.end(),
        [](const online_player &a,
           const online_player &b) {
            return a.pid < b.pid;
        }
    );

    return result;
}