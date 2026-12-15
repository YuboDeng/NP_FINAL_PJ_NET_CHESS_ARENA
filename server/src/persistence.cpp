#include "application.hpp"
#include <algorithm>
#include <iostream>
#include <openssl/rand.h>
#include <limits>
#include <array>

namespace db = netchess::db;
namespace {
using namespace std::chrono;
const std::array<std::string, 3> categories = {"bullet", "blitz", "rapid"};
std::string unique_prefix() {
    unsigned char bytes[16];
    if (RAND_bytes(bytes, sizeof bytes) != 1)
        throw std::runtime_error("No random DB key");
    std::string out;
    for (auto b : bytes) {
        out += "0123456789abcdef"[b >> 4];
        out += "0123456789abcdef"[b & 15];
    }
    return out + "-";
}
json error(const std::string &code) {
    return {{"success", false}, {"error", code}};
}
json success() {
    return {{"success", true}};
}
json player(const db::Participant &p, bool training) {
    return {{"name", p.name}, {"type", p.user ? "registered" : (training ? "ai" : "guest")}};
}
json record_page(const db::GameRecord &g, db::Id id, size_t from) {
    if (from > g.moves.size())
        return error("invalid_ply");
    json plies = json::array();
    for (size_t i = from; i < g.moves.size() && i < from + 256; ++i) {
        const auto &p = g.moves[i];
        plies.push_back({{"uci", p.uci}, {"white_time", p.white_ms}, {"black_time", p.black_ms}});
    }
    json changes = nullptr;
    for (const auto &u : g.rating_updates) {
        changes[g.white.user == u.user ? "white" : "black"] = {{"old_rating", u.old_rating},
                                                               {"new_rating", u.new_rating}};
    }
    return {{"success", true},
            {"record_id", id},
            {"kind", g.kind},
            {"initial_fen", g.initial_fen},
            {"white_player", player(g.white, g.kind != "pvp")},
            {"black_player", player(g.black, g.kind != "pvp")},
            {"settings",
             {{"rated", g.rated},
              {"minutes", g.minutes},
              {"difficulty", g.difficulty},
              {"room_mode", g.room_mode},
              {"room_name", g.room_name},
              {"private", g.private_room}}},
            {"started_ms", g.started_unix_ms},
            {"ended_ms", g.ended_unix_ms},
            {"result", {{"outcome", g.outcome}, {"reason", g.reason}}},
            {"rating", changes},
            {"white_time", g.white_ms},
            {"black_time", g.black_ms},
            {"undos", g.undos},
            {"hints", g.hints},
            {"evaluations", g.evaluations},
            {"from_ply", from},
            {"ply", g.moves.size()},
            {"history", std::move(plies)}};
}
json query(db::Database &store, db::Id uid, const std::string &type, const json &request) {
    if (type == "register" || type == "login") {
        const auto &name = request.at("username").get_ref<const std::string &>();
        const auto &password = request.at("password").get_ref<const std::string &>();
        if (type == "register") {
            if (store.register_user(name, password))
                return success();
            return error("invalid_or_taken");
        }
        auto p = store.authenticate(name, password);
        if (!p)
            return error("invalid_credentials");
        json reply = {{"success", true}, {"uid", p->id}, {"username", p->username}};
        for (int i = 0; i < 3; ++i) {
            auto r = p->ratings[i];
            if (r.games != r.version)
                throw db::Error("invalid rating version");
            reply["ratings"][categories[i]] = {{"rating", r.value}, {"games", r.games}};
        }
        return reply;
    }
    if (type == "get_profile") {
        auto reply = success();
        reply["stats"] = json::object();
        for (const auto &s : store.statistics(uid))
            reply["stats"][s.kind] = {{"wins", s.wins}, {"losses", s.losses}, {"draws", s.draws}};
        return reply;
    }
    if (type == "get_history" || type == "get_leaderboard") {
        auto l = request.value("limit", json(20)), o = request.value("offset", json(0));
        if (!l.is_number_integer() || !o.is_number_integer() || l < 1 || l > 99 || o < 0 || o > 10000000)
            return error("invalid_page");
        int limit = l.get<int>(), offset = o.get<int>();
        json rows = json::array();
        if (type == "get_history") {
            auto kind = request.value("kind", std::string{});
            if (!kind.empty() && kind != "pvp" && kind != "assisted" && kind != "challenge")
                return error("invalid_kind");
            for (auto &h : store.history(uid, limit + 1, offset, kind)) {
                rows.push_back({{"record_id", h.id},
                                {"kind", h.kind},
                                {"white", h.white_name},
                                {"black", h.black_name},
                                {"outcome", h.outcome},
                                {"reason", h.reason},
                                {"ended_ms", h.ended_unix_ms},
                                {"rated", h.rated},
                                {"minutes", h.minutes},
                                {"as_white", h.as_white},
                                {"delta", h.delta},
                                {"undos", h.undos},
                                {"hints", h.hints},
                                {"evaluations", h.evaluations}});
            }
        } else {
            auto category = request.value("category", std::string("blitz"));
            auto it = std::find(categories.begin(), categories.end(), category);
            if (it == categories.end())
                return error("invalid_category");
            auto index = it - categories.begin();
            for (const auto &p : store.leaderboard(static_cast<db::Category>(index), limit + 1, offset)) {
                const auto &r = p.ratings[index];
                rows.push_back({{"rank", offset + rows.size() + 1},
                                {"username", p.username},
                                {"rating", r.value},
                                {"games", r.games}});
            }
        }
        bool more = rows.size() > static_cast<size_t>(limit);
        if (more)
            rows.erase(rows.end() - 1);
        return {{"success", true}, {"offset", offset}, {"more", more}, {"rows", std::move(rows)}};
    }
    const auto id = request.value("record_id", json(nullptr));
    if (!id.is_number_unsigned() || id == 0 || id.get<uint64_t>() > uint64_t(INT64_MAX))
        return error("invalid_record");
    auto rec = store.game(uid, id.get<db::Id>());
    if (!rec)
        return error("record_not_accessible");
    if (type == "get_record") {
        auto start = request.value("from_ply", json(0u));
        if (!start.is_number_unsigned())
            return error("invalid_ply");
        return record_page(*rec, id.get<db::Id>(), start.get<size_t>());
    }
    auto ply = request.value("ply", json(nullptr));
    if (!ply.is_number_unsigned() || ply.get<size_t>() > rec->moves.size() || ply.get<size_t>() > 2048)
        return error("invalid_ply");
    if (rec->initial_fen != chess::Board{}.getFen())
        return error("unsupported_position");
    auto reply = success();
    reply["prefix"] = json::array();
    for (size_t i = 0; i < ply.get<size_t>(); ++i)
        reply["prefix"].push_back(rec->moves[i].uci);
    return reply;
}
} // namespace
application::application(std::uint16_t port) : tcp_serv(port), stockfish(2), run_id(unique_prefix()) {}
application::~application() {
    // run() has returned. Do not block the live select loop on disk.
    database.flush();
    while (!pending_games.empty() && pending_games.front().attempts < 3) {
        next_save = {};
        pump_storage();
        database.flush();
    }
    if (!pending_games.empty())
        std::cerr << "Uncommitted games at shutdown: " << pending_games.size() << '\n';
}

json application::session_state(const session &s) {
    auto r = rooms.find_room_by_pid(s.pid);
    auto gid = games.find_game_by_pid(s.pid);
    if (r && r->current_game)
        gid = r->current_game;
    json result = {{"type", "get_session_state"},
                   {"success", true},
                   {"username", s.username},
                   {"registered", bool(s.uid)},
                   {"pid", s.pid},
                   {"room", nullptr},
                   {"game", nullptr},
                   {"queued", bool(matchmaking.get_request(s.pid))}};
    if (r)
        result["room"] = serialize_room_state(*rooms.get_room_snapshot(r->rid));
    if (gid) {
        if (auto g = games.get_game_snapshot(*gid))
            result["game"] = serialize_game_state(*g);
    }
    return result;
}
json application::database_request(connid cid, const std::string &type, const json &request) {
    auto fail = [&](const std::string &why) {
        auto r = error(why);
        r["type"] = type;
        return r;
    };
    auto s = sessions.get_session_by_cid(cid);
    const bool auth = type == "register" || type == "login";
    if (awaiting_db.count(cid))
        return fail("request_pending");
    if (auth) {
        if (s)
            return fail("already_logged_in");
        if (!request.at("username").is_string() || !request.at("password").is_string() ||
            request["username"].get_ref<const std::string &>().size() > 20 ||
            request["password"].get_ref<const std::string &>().size() > 256)
            return fail("invalid_credentials");
    } else {
        if (!s)
            return fail("not_logged_in");
        if (type == "get_session_state")
            return session_state(*s);
        if (type != "get_leaderboard" && !s->uid)
            return fail("registered_only");
        if (type == "retry_storage") {
            if (pending_games.empty() || pending_games.front().attempts < 3 || writing)
                return fail("nothing_to_retry");
            auto &head = pending_games.front();
            if (head.record->white.user != s->uid && head.record->black.user != s->uid)
                return fail("not_participant");
            head.attempts = 0;
            next_save = {};
            pump_storage();
            return {{"type", type}, {"success", true}};
        }
    }
    auto uid = s ? s->uid.value_or(0) : 0;
    auto pid = s ? std::optional<playerid>(s->pid) : std::nullopt;
    auto rid = request.value("record_id", json(nullptr));
    bool accepted = database.submit(
        [type, uid, request](db::Database &store) {
            try {
                return query(store, uid, type, request);
            } catch (const json::exception &) {
                return error("invalid_request");
            }
        },
        [this, type, cid, pid, rid](json result) {
            if (!awaiting_db.erase(cid))
                return; // disconnected, never bind an expired connection
            auto current = sessions.get_session_by_cid(cid);
            if ((pid && (!current || current->pid != *pid)) || (!pid && current))
                return;
            if (result.value("success", false)) {
                if (type == "login") {
                    auto id = result.at("uid").get<userid>();
                    auto name = result.at("username").get<std::string>();
                    auto login = sessions.login(cid, id, name);
                    if (!login)
                        result = error("login_failed");
                    else {
                        rating_profile profile{id};
                        for (int i = 0; i < 3; ++i) {
                            const auto &r = result["ratings"][categories[i]];
                            profile.records[i] = {r.at("rating").get<int>(), r.at("games").get<uint64_t>()};
                        }
                        // load_profile uses emplace. A late login never rewinds a pending settlement.
                        ratings.load_profile(profile);
                        current = sessions.get_session_by_pid(login->pid);
                        if (login->old_cid) {
                            auto old = *login->old_cid;
                            // A queued callback owns its slot until it sees the session change.
                            prepare_msg(old, protocol::format_msg(
                                                 {{"type", "force_logout"}, {"reason", "another_login"}}));
                        }
                        result["pid"] = login->pid;
                        result["resume_token"] = current->resume_token;
                        if (auto r = rooms.find_room_by_pid(login->pid))
                            broadcast_room_state(r->rid);
                    }
                }
                if (current && current->uid && (type == "login" || type == "get_profile")) {
                    result["username"] = current->username;
                    auto profile = ratings.get_profile(*current->uid);
                    if (profile)
                        for (int i = 0; i < 3; ++i) {
                            auto r = profile->records[i];
                            result["ratings"][categories[i]] = {{"rating", r.rating},
                                                                {"games", r.games_played}};
                        }
                    result["pending"] = false;
                    for (auto &p : pending_games)
                        if (p.record->white.user == current->uid || p.record->black.user == current->uid)
                            result["pending"] = true;
                }
                if (type == "analyze_record")
                    stored_analysis(*current, result, rid.get<db::Id>());
            }
            result["type"] = type;
            if (result.value("success", false))
                mark_activity(cid);
            prepare_msg(cid, protocol::format_msg(result));
        });
    if (!accepted)
        return fail("db_busy");
    awaiting_db.insert(cid);
    return nullptr;
}

void application::stored_analysis(const session &s, json &reply, size_t record_id) {
    if (games.find_game_by_pid(s.pid)) {
        reply = error("player_busy");
        return;
    }
    for (const auto &j : post_game_jobs)
        if (j.second.requester == s.pid) {
            reply = error("analysis_already_pending");
            return;
        }
    search_job job{};
    // Database and runtime IDs live in different namespaces. Match terminal results by job_id.
    job.gid = record_id;
    job.requester = s.pid;
    job.purpose = search_purpose::POST_GAME_ANALYSIS;
    job.movetime_ms = 1500;
    job.skill_level = 20;
    job.moves = reply.at("prefix").get<std::vector<std::string>>();
    const auto count = job.moves.size();
    auto id = stockfish.submit_job(std::move(job));
    if (!id) {
        reply = error("analysis_submission_failed");
        return;
    }
    post_game_jobs.emplace(*id, post_game_job_state{record_id, s.pid, 0, count});
    reply = {{"success", true}, {"job_id", *id}, {"record_id", record_id}, {"ply", count}};
}
void application::remember_game(const game_snapshot &g, const std::vector<move_record> &moves,
                                const std::optional<rating_result> &change, json &event) {
    auto uses = training_usage.extract(g.gid);
    if (g.result->outcome == game_outcome::ABORTED)
        return;
    auto who = [&](auto pid) -> db::Participant {
        if (!pid)
            return {std::nullopt, "Stockfish"};
        auto s = sessions.get_session_by_pid(*pid);
        if (!s)
            return {std::nullopt, "Guest"};
        std::string name = s->username;
        if (name.size() > 256) {
            // Preserve UTF-8 boundaries for oversized legacy guest names.
            size_t n = 256;
            while (n && (name[n] & 0xc0) == 0x80)
                --n;
            name.resize(n);
        }
        return {s->uid, name};
    };
    auto record = std::make_shared<db::GameRecord>();
    auto &r = *record;
    r.white = who(g.white);
    r.black = who(g.black);
    if (!r.white.user && !r.black.user)
        return;
    r.idempotency_key = run_id + std::to_string(g.gid);
    r.minutes = g.settings.minutes;
    r.rated = change.has_value();
    if (g.rid)
        if (auto room = rooms.get_room_snapshot(*g.rid)) {
            r.room_mode = room_mode_to_string(room->info.mode);
            r.room_name = room->info.name;
            r.private_room = room->info.is_private;
        }
    if (g.training) {
        r.kind = g.training->mode == training_mode::ASSISTED ? "assisted" : "challenge";
        r.difficulty = g.training->difficulty;
        if (uses) {
            r.undos = uses.mapped().undos;
            r.hints = uses.mapped().hints;
            r.evaluations = uses.mapped().evaluations;
        }
    }
    r.initial_fen = chess::Board{}.getFen();
    r.outcome = game_outcome_to_string(g.result->outcome);
    r.reason = game_end_reason_to_string(g.result->reason);
    r.ended_unix_ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    r.started_unix_ms =
        r.ended_unix_ms - duration_cast<milliseconds>(steady_clock::now() - g.started_at).count();
    r.white_ms = g.white_time.count();
    r.black_ms = g.black_time.count();
    for (auto &p : moves)
        r.moves.push_back({chess::uci::moveToUci(p.move), p.white_time.count(), p.black_time.count()});
    if (change)
        for (auto &u : {change->white, change->black}) {
            auto games_played =
                static_cast<db::Id>(ratings.get_rating(u.uid, change->category)->games_played);
            r.rating_updates.push_back(
                {static_cast<db::Id>(u.uid), games_played - 1, u.new_rating, u.old_rating, games_played});
        }
    event["storage"] = "pending";
    pending_games.push_back({g.gid, record});
    pump_storage();
}
void application::pump_storage() {
    if (writing || pending_games.empty() || next_save > steady_clock::now())
        return;
    auto &next = pending_games.front();
    if (next.attempts >= 3)
        return;
    writing = database.submit(
        [record = next.record](db::Database &store) {
            return json{{"success", true}, {"record_id", store.save_game(*record)}};
        },
        [this](json result) {
            writing = false;
            auto &p = pending_games.front();
            bool ok = result.at("success");
            if (!ok) {
                ++p.attempts;
                next_save = steady_clock::now() + seconds(p.attempts);
                std::cerr << "Pending game " << p.gid << ", save attempt " << p.attempts << " failed\n";
            }
            result["type"] = "game_storage";
            result["gid"] = p.gid;
            result["status"] = ok ? "saved" : (p.attempts < 3 ? "retrying" : "failed");
            for (auto uid : {p.record->white.user, p.record->black.user})
                if (uid) {
                    if (auto pid = sessions.online_pid(*uid))
                        send_to_player(*pid, result);
                }
            if (ok) {
                pending_games.pop_front();
                pump_storage();
            }
        });
}
