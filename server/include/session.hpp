#pragma once

#include "tcp_serv.hpp"

#include <optional>
#include <chrono>
#include <unordered_map>
#include <string>
#include <cstdint>
#include <vector>

using userid = uint64_t;
using playerid = uint64_t;
using timestamp = std::chrono::steady_clock::time_point;

// every player has a pid, but only registered one has uid stored in db
struct session {
    playerid pid;
    std::optional<userid> uid;
    std::optional<connid> cid;
    std::string username;
    std::optional<timestamp> disconnected_at = std::nullopt;

    std::string resume_token;
};

struct login_result {
    playerid pid;
    std::optional<connid> old_cid;
};

struct online_player {
    playerid pid;
    std::string username;
};

class session_manager {
    playerid curr_pid = 0;
    std::unordered_map<playerid, session> sessions;

    session *find_player_by_uid(userid uid);
    session *find_player_by_cid(connid cid);

public:
    std::optional<login_result> login(
        connid cid, userid uid, const std::string &username
    );

    std::optional<playerid> guest_login(
        connid cid, const std::string &username
    );

    std::optional<playerid> logout(connid cid);
    std::optional<playerid> disconnect(connid cid);
    
    std::optional<session> resume(
        connid cid,
        const std::string &token
    );
    
    std::vector<online_player> get_online_players() const;

    // A save may finish after logout and a new login under a different pid.
    std::optional<playerid> online_pid(userid uid) {
        const auto *s = find_player_by_uid(uid);
        if (!s || !s->cid) return std::nullopt;
        return s->pid;
    }
    
    // clean the remaining data (defer clean)
    static constexpr auto reconnect_timeout = std::chrono::seconds(60);
    std::vector<session> get_expired_sessions() const;
    bool remove_session(playerid pid);

    // app bridge 
    // cid->pid
    // tcp serv calls handle_msg(connid id, const std::string &msg);
    // game calls make_move(gid, pid, revision, uci);
    std::optional<session> get_session_by_cid(connid cid);

    // pid -> cid
    std::optional<session> get_session_by_pid(playerid pid) const;

};