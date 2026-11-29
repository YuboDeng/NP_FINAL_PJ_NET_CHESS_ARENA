#include "session.hpp"

std::optional<login_result> session_manager::login(
    connid cid, userid uid, const std::string &username
) {

    session *s = find_player_by_uid(uid);

    if (s != nullptr) {
        std::optional<connid> old_cid = s->cid;
        s->cid = cid;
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