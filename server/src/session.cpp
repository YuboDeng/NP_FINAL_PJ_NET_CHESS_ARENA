
#include "session.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <sys/random.h>

namespace {
std::optional<std::string> secure_token() {
    std::array<unsigned char,32> bytes{};
    std::size_t done=0;
    while(done<bytes.size()) {
        auto n=getrandom(bytes.data()+done,bytes.size()-done,GRND_NONBLOCK);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) return std::nullopt;
        done+=static_cast<std::size_t>(n);
    }
    static constexpr char hex[]="0123456789abcdef";
    std::string out;
    out.reserve(64);
    for(auto b:bytes) {
        out.push_back(hex[b>>4]); out.push_back(hex[b&15]);
    }
    return out;
}
bool equal_token(const std::string &a,const std::string &b) {
    if(a.size()!=64 || b.size()!=64) return false;
    unsigned diff=0;
    for(std::size_t i=0;i<64;++i)
        diff|=static_cast<unsigned char>(a[i])^static_cast<unsigned char>(b[i]);
    return diff==0;
}
}
std::optional<std::string> session_manager::enable_resume(connid cid) {
    auto *s=find_player_by_cid(cid);
    if(!s) return std::nullopt;
    auto token=secure_token();
    if(!token) return std::nullopt;
    s->resume_token=*token;
    s->last_seen=std::chrono::steady_clock::now();
    return token;
}
std::optional<session> session_manager::resume(connid cid,const std::string &token,std::string &error) {
    error="invalid_resume_token";
    if(find_player_by_cid(cid)) {
        error="already_logged_in"; return std::nullopt;
    }
    if(token.size()!=64 || token.find_first_not_of("0123456789abcdef")!=std::string::npos)
        return std::nullopt;
    auto now=std::chrono::steady_clock::now();
    for(auto &[pid,s]:sessions) {
        if(!s.resume_token || !equal_token(*s.resume_token,token)) continue;
        if(s.cid) { error="session_online"; return std::nullopt; }
        if(!s.disconnected_at || now-*s.disconnected_at>=reconnect_timeout) return std::nullopt;
        auto next=secure_token();
        if(!next) { error="token_unavailable"; return std::nullopt; }
        s.resume_token=*next; s.cid=cid; s.disconnected_at.reset(); s.last_seen=now;
        return s;
    }
    return std::nullopt;
}
void session_manager::touch(connid cid) {
    auto *s=find_player_by_cid(cid);
    if(s && s->resume_token) s->last_seen=std::chrono::steady_clock::now();
}
std::vector<connid> session_manager::get_idle_connections() const {
    std::vector<connid> idle;
    auto now=std::chrono::steady_clock::now();
    for(const auto &[pid,s]:sessions)
        if(s.cid && s.resume_token && now-s.last_seen>=heartbeat_timeout) idle.push_back(*s.cid);
    return idle;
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
    if (username.empty()) return std::nullopt;

    playerid pid = curr_pid++;

    sessions.emplace(
        pid, session{pid, std::nullopt, cid, username}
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
