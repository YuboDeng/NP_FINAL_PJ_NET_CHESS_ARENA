#pragma once

#include "tcp_serv.hpp"
#include <optional>
#include <chrono>
#include <unordered_map>
#include <string>
#include <cstdint>

using userid = uint64_t;
using playerid = uint64_t;

// every player has a pid, but only registered one has uid stored id db 
struct session {
    playerid pid;
    std::optional<userid> uid;
    std::optional<connid> cid;
    std::string username;
};

struct login_result {
    playerid pid;
    std::optional<connid> old_cid;
};

class session_manager {
    playerid curr_pid = 0;
    std::unordered_map<playerid, session> sessions;
    session *find_player_by_uid(userid uid);
public:
    std::optional<login_result> login(connid cid, userid uid, const std::string &username);

};