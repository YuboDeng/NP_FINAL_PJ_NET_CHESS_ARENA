#include "session.hpp"


std::optional<login_result> session_manager::login(
    connid cid, userid uid, const std::string &username
) {

    // an existing connected cannot be occupied by two diff player
    session *existing = find_player_by_cid(cid);
    if (existing != nullptr && existing->uid != uid) return std::nullopt;

    // reconnection
    session *s = find_player_by_uid(uid);
    if (s != nullptr) {
        std::optional<connid> old_cid = s->cid;
        s->cid = cid;
        s->disconnected_at = std::nullopt;
        if (old_cid == cid) old_cid = std::nullopt;
        return login_result{s->pid, old_cid};
    }

    playerid pid = curr_pid++;
    sessions.emplace(pid, session{pid, uid, cid, username});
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

    if (username.empty())
        return std::nullopt;

    playerid pid = curr_pid++;

    sessions.emplace(
        pid,
        session{pid, std::nullopt, cid, username}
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

std::vector<playerid> session_manager::expire_sessions() {
    std::vector<playerid> expired;

    auto now = std::chrono::steady_clock::now();

    for (auto it = sessions.begin(); it != sessions.end();) {
        session &s = it->second;

        if (s.disconnected_at.has_value() &&
            now - s.disconnected_at.value() >= std::chrono::seconds(60)) {
            expired.emplace_back(s.pid);
            it = sessions.erase(it);
        }
        else it++;
    
    }

    return expired;
}