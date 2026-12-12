#include "database.hpp"
#include <sqlite3.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <sstream>
#include <utility>

namespace netchess::db {
namespace {
constexpr int iterations = 600000;
using Salt = std::array<unsigned char, 16>;
using Hash = std::array<unsigned char, 32>;

[[noreturn]] void fail(sqlite3 *db, const char *action) {
    // Never include SQL bindings, passwords or hashes in an error.
    throw Error(std::string(action) + " (sqlite code " + std::to_string(sqlite3_extended_errcode(db)) +
                ")");
}
void exec(sqlite3 *db, const char *sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        fail(db, "database operation failed");
}
class Stmt {
    sqlite3 *db_;
    sqlite3_stmt *s_ = nullptr;

  public:
    Stmt(sqlite3 *db, const char *sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &s_, nullptr) != SQLITE_OK) {
            sqlite3_finalize(s_);
            fail(db, "prepare failed");
        }
    }
    ~Stmt() {
        sqlite3_finalize(s_);
    }
    Stmt(const Stmt &) = delete;
    void i(int k, std::int64_t v) {
        if (sqlite3_bind_int64(s_, k, v) != SQLITE_OK)
            fail(db_, "bind failed");
    }
    void t(int k, const std::string &v) {
        if (sqlite3_bind_text(s_, k, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT) != SQLITE_OK)
            fail(db_, "bind failed");
    }
    void nullable(int k, std::optional<Id> v) {
        if (v)
            i(k, *v);
        else if (sqlite3_bind_null(s_, k) != SQLITE_OK)
            fail(db_, "bind failed");
    }
    void blob(int k, const void *v, int n) {
        if (sqlite3_bind_blob(s_, k, v, n, SQLITE_TRANSIENT) != SQLITE_OK)
            fail(db_, "bind failed");
    }
    bool row() {
        const int rc = sqlite3_step(s_);
        if (rc == SQLITE_ROW)
            return true;
        if (rc == SQLITE_DONE)
            return false;
        fail(db_, "statement failed");
    }
    void reset() {
        if (sqlite3_reset(s_) != SQLITE_OK)
            fail(db_, "reset failed");
    }
    void done() {
        if (row())
            throw Error("unexpected result row");
    }
    std::int64_t integer(int k) const {
        return sqlite3_column_int64(s_, k);
    }
    std::optional<Id> optional_id(int k) const {
        if (sqlite3_column_type(s_, k) == SQLITE_NULL)
            return std::nullopt;
        return integer(k);
    }
    std::string str(int k) const {
        const auto *p = sqlite3_column_text(s_, k);
        return p ? std::string(reinterpret_cast<const char *>(p), sqlite3_column_bytes(s_, k)) : "";
    }
    template <class A> A bytes(int k) const {
        A result{};
        if (sqlite3_column_bytes(s_, k) != static_cast<int>(result.size()))
            throw Error("invalid credential record");
        const auto *p = static_cast<const unsigned char *>(sqlite3_column_blob(s_, k));
        if (!p)
            throw Error("invalid credential record");
        std::copy(p, p + result.size(), result.begin());
        return result;
    }
};
class Transaction {
    sqlite3 *db_;
    bool done_ = false;

  public:
    explicit Transaction(sqlite3 *db) : db_(db) {
        exec(db_, "BEGIN IMMEDIATE");
    }
    ~Transaction() {
        if (!done_)
            sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit() {
        exec(db_, "COMMIT");
        done_ = true;
    }
};
bool valid_name(const std::string &s) {
    return s.size() >= 3 && s.size() <= 20 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '_';
           });
}
std::string normalized(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}
bool valid_password(const std::string &s) {
    return s.size() >= 8 && s.size() <= 256;
}
Hash derive(const std::string &password, const Salt &salt, int rounds) {
    Hash h{};
    if (rounds < iterations || rounds > 2000000 ||
        PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(),
                          static_cast<int>(salt.size()), rounds, EVP_sha256(), static_cast<int>(h.size()),
                          h.data()) != 1)
        throw Error("password derivation failed");
    return h;
}
bool valid_uci(const std::string &u) {
    if (u.size() != 4 && u.size() != 5)
        return false;
    for (int j : {0, 2})
        if (u[j] < 'a' || u[j] > 'h' || u[j + 1] < '1' || u[j + 1] > '8')
            return false;
    return u.size() == 4 || std::string("qrbn").find(u[4]) != std::string::npos;
}
void page(int limit, int offset) {
    if (limit < 1 || limit > 100 || offset < 0)
        throw Error("invalid pagination");
}
void validate(const GameRecord &g) {
    const bool pvp = g.kind == "pvp";
    if (g.idempotency_key.empty() || g.idempotency_key.size() > 128 || g.white.name.empty() ||
        g.black.name.empty() || g.white.name.size() > 256 || g.black.name.size() > 256 ||
        (!g.white.user && !g.black.user) || (g.white.user && *g.white.user <= 0) ||
        (g.black.user && *g.black.user <= 0) || (g.white.user && g.white.user == g.black.user) ||
        (!pvp && g.kind != "challenge" && g.kind != "assisted") ||
        (!category_for(g.minutes) && !(g.minutes == 0 && !pvp)) || (!pvp && g.white.user && g.black.user) ||
        (g.outcome != "white_win" && g.outcome != "black_win" && g.outcome != "draw") || g.reason.empty() ||
        g.reason.size() > 64 || g.initial_fen.empty() || g.initial_fen.size() > 256 ||
        g.moves.size() > 100000 || g.started_unix_ms < 0 || g.ended_unix_ms < g.started_unix_ms ||
        g.white_ms < 0 || g.black_ms < 0 || g.undos < 0 || g.hints < 0 || g.evaluations < 0 ||
        (g.kind != "assisted" && (g.undos || g.hints || g.evaluations)))
        throw Error("invalid completed game");
    for (const auto &m : g.moves)
        if (!valid_uci(m.uci) || m.white_ms < 0 || m.black_ms < 0)
            throw Error("invalid ply");
    if ((!g.room_mode.empty() && (!pvp || (g.room_mode != "casual" && g.room_mode != "manual" &&
                                           g.room_mode != "arena" && g.room_mode != "rotation"))) ||
        g.difficulty < -1 || g.difficulty > 20 || (pvp && g.difficulty != -1))
        throw Error("invalid game context");
    if (g.rated) {
        if (!pvp || !g.white.user || !g.black.user || g.rating_updates.size() != 2)
            throw Error("invalid rated game");
        const auto &a = g.rating_updates[0];
        const auto &b = g.rating_updates[1];
        if (a.user == b.user || !((a.user == *g.white.user && b.user == *g.black.user) ||
                                  (b.user == *g.white.user && a.user == *g.black.user)))
            throw Error("invalid rating participants");
        for (const auto &u : g.rating_updates)
            if (u.expected_version < 0 || u.expected_version == std::numeric_limits<std::int64_t>::max() ||
                u.new_rating < 100 || (u.new_games && u.new_games != u.expected_version + 1))
                throw Error("invalid rating update");
    } else if (!g.rating_updates.empty())
        throw Error("unrated game cannot update rating");
}
// Canonical length-prefixed serialization, including original expected versions;
// retained only to recognize exact retries, not as an authentication primitive.
std::string canonical(const GameRecord &g) {
    std::ostringstream out;
    auto put = [&](const std::string &s) { out << s.size() << ':' << s; };
    auto num = [&](std::int64_t n) { put(std::to_string(n)); };
    put(g.idempotency_key);
    num(g.white.user.value_or(0));
    put(g.white.name);
    num(g.black.user.value_or(0));
    put(g.black.name);
    put(g.kind);
    num(g.rated);
    num(g.minutes);
    put(g.initial_fen);
    put(g.outcome);
    put(g.reason);
    num(g.started_unix_ms);
    num(g.ended_unix_ms);
    num(g.white_ms);
    num(g.black_ms);
    num(g.undos);
    num(g.hints);
    num(g.evaluations);
    num(static_cast<std::int64_t>(g.moves.size()));
    for (const auto &m : g.moves) {
        put(m.uci);
        num(m.white_ms);
        num(m.black_ms);
    }
    auto updates = g.rating_updates;
    std::sort(updates.begin(), updates.end(), [](const auto &a, const auto &b) { return a.user < b.user; });
    num(static_cast<std::int64_t>(updates.size()));
    for (const auto &u : updates) {
        num(u.user);
        num(u.expected_version);
        num(u.new_rating);
    }
    // Keep v1 keys replayable when no new context was provided.
    if (!g.room_mode.empty() || !g.room_name.empty() || g.private_room || g.difficulty != -1) {
        put(g.room_mode);
        put(g.room_name);
        num(g.private_room);
        num(g.difficulty);
    }
    return out.str();
}
std::string fingerprint(const GameRecord &g) {
    const auto input = canonical(g);
    std::array<unsigned char, 32> h{};
    unsigned int n = 0;
    if (EVP_Digest(input.data(), input.size(), h.data(), &n, EVP_sha256(), nullptr) != 1 || n != h.size())
        throw Error("record digest failed");
    return std::string(reinterpret_cast<const char *>(h.data()), h.size());
}
} // namespace
std::optional<Category> category_for(int minutes) {
    if (minutes == 1)
        return Category::Bullet;
    if (minutes == 3 || minutes == 5)
        return Category::Blitz;
    if (minutes == 10)
        return Category::Rapid;
    return std::nullopt;
}
Database::Database(const std::string &filename) {
    if (sqlite3_open_v2(filename.c_str(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw Error("cannot open database");
    }
    try {
        sqlite3_extended_result_codes(db_, 1);
        sqlite3_busy_timeout(db_, 2000);
        exec(db_, "PRAGMA foreign_keys=ON");
        exec(db_, "PRAGMA journal_mode=WAL");
        exec(db_, "PRAGMA synchronous=FULL");
        Transaction tx(db_);
        int version = 0;
        {
            Stmt s(db_, "PRAGMA user_version");
            if (!s.row())
                throw Error("schema version unavailable");
            version = static_cast<int>(s.integer(0));
        }
        if (version < 0 || version > 2)
            throw Error("unsupported schema version");
        if (version == 0) {
            exec(db_, R"SQL(
CREATE TABLE users(
 id INTEGER PRIMARY KEY, username TEXT NOT NULL, username_key TEXT NOT NULL UNIQUE,
 salt BLOB NOT NULL CHECK(length(salt)=16), password_hash BLOB NOT NULL CHECK(length(password_hash)=32),
 rounds INTEGER NOT NULL CHECK(rounds>=600000));
CREATE TABLE ratings(
 user_id INTEGER NOT NULL REFERENCES users(id), category INTEGER NOT NULL CHECK(category BETWEEN 0 AND 2),
 rating INTEGER NOT NULL DEFAULT 1200 CHECK(rating>=100),
 games INTEGER NOT NULL DEFAULT 0 CHECK(games>=0), version INTEGER NOT NULL DEFAULT 0 CHECK(version>=0),
 PRIMARY KEY(user_id,category));
CREATE TABLE games(
 id INTEGER PRIMARY KEY, idem_key TEXT NOT NULL UNIQUE, digest BLOB NOT NULL CHECK(length(digest)=32),
 white_user INTEGER REFERENCES users(id), black_user INTEGER REFERENCES users(id),
 white_name TEXT NOT NULL, black_name TEXT NOT NULL, kind TEXT NOT NULL, rated INTEGER NOT NULL,
 minutes INTEGER NOT NULL, initial_fen TEXT NOT NULL, outcome TEXT NOT NULL, reason TEXT NOT NULL,
 started_ms INTEGER NOT NULL, ended_ms INTEGER NOT NULL, white_ms INTEGER NOT NULL, black_ms INTEGER NOT NULL,
 undos INTEGER NOT NULL, hints INTEGER NOT NULL, evaluations INTEGER NOT NULL,
 CHECK(white_user IS NOT NULL OR black_user IS NOT NULL),
 CHECK(white_user IS NULL OR black_user IS NULL OR white_user<>black_user));
CREATE TABLE plies(
 game_id INTEGER NOT NULL REFERENCES games(id) ON DELETE CASCADE, ply INTEGER NOT NULL CHECK(ply>0),
 uci TEXT NOT NULL, white_ms INTEGER NOT NULL CHECK(white_ms>=0), black_ms INTEGER NOT NULL CHECK(black_ms>=0),
 PRIMARY KEY(game_id,ply));
CREATE TABLE game_rating_updates(
 game_id INTEGER NOT NULL REFERENCES games(id) ON DELETE CASCADE, user_id INTEGER NOT NULL REFERENCES users(id),
 expected_version INTEGER NOT NULL, old_rating INTEGER NOT NULL, new_rating INTEGER NOT NULL,
 PRIMARY KEY(game_id,user_id));
CREATE INDEX games_white_idx ON games(white_user, ended_ms DESC, id DESC);
CREATE INDEX games_black_idx ON games(black_user, ended_ms DESC, id DESC);
CREATE INDEX ratings_rank_idx ON ratings(category, rating DESC, user_id);
PRAGMA user_version=1;
)SQL");
        }
        if (version < 2) {
            exec(db_, R"SQL(
ALTER TABLE games ADD COLUMN room_mode TEXT NOT NULL DEFAULT '';
ALTER TABLE games ADD COLUMN room_name TEXT NOT NULL DEFAULT '';
ALTER TABLE games ADD COLUMN private_room INTEGER NOT NULL DEFAULT 0 CHECK(private_room IN (0,1));
ALTER TABLE games ADD COLUMN difficulty INTEGER NOT NULL DEFAULT -1 CHECK(difficulty BETWEEN -1 AND 20);
PRAGMA user_version=2;
)SQL");
        }
        tx.commit();
    } catch (...) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}
Database::~Database() {
    sqlite3_close(db_);
}

std::optional<Id> Database::register_user(const std::string &name, const std::string &password) {
    if (!valid_name(name) || !valid_password(password))
        return std::nullopt;
    Salt salt{};
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1)
        throw Error("secure random failed");
    auto hash = derive(password, salt, iterations);
    Transaction tx(db_);
    Stmt s(db_, "INSERT INTO users(username,username_key,salt,password_hash,rounds) VALUES(?,?,?,?,?) ON "
                "CONFLICT(username_key) DO NOTHING");
    s.t(1, name);
    s.t(2, normalized(name));
    s.blob(3, salt.data(), salt.size());
    s.blob(4, hash.data(), hash.size());
    OPENSSL_cleanse(hash.data(), hash.size());
    s.i(5, iterations);
    s.done();
    if (sqlite3_changes(db_) == 0) {
        tx.commit();
        return std::nullopt;
    }
    Id id = sqlite3_last_insert_rowid(db_);
    for (int c = 0; c < 3; ++c) {
        Stmt r(db_, "INSERT INTO ratings(user_id,category) VALUES(?,?)");
        r.i(1, id);
        r.i(2, c);
        r.done();
    }
    tx.commit();
    return id;
}
std::optional<Profile> Database::authenticate(const std::string &name, const std::string &password) {
    if (!valid_name(name) || !valid_password(password))
        return std::nullopt;
    std::optional<Id> id;
    Salt salt{};
    Hash expected{};
    int rounds = iterations;
    {
        Stmt s(db_, "SELECT id,salt,password_hash,rounds FROM users WHERE username_key=?");
        s.t(1, normalized(name));
        if (s.row()) {
            id = s.integer(0);
            salt = s.bytes<Salt>(1);
            expected = s.bytes<Hash>(2);
            rounds = static_cast<int>(s.integer(3));
        }
    }
    auto actual = derive(password, salt, rounds);
    bool equal = CRYPTO_memcmp(actual.data(), expected.data(), actual.size()) == 0;
    OPENSSL_cleanse(actual.data(), actual.size());
    OPENSSL_cleanse(expected.data(), expected.size());
    if (!id || !equal)
        return std::nullopt;
    return profile(*id);
}
std::optional<Profile> Database::profile(Id user) {
    Profile p;
    p.id = user;
    {
        Stmt s(db_, "SELECT username FROM users WHERE id=?");
        s.i(1, user);
        if (!s.row())
            return std::nullopt;
        p.username = s.str(0);
    }
    Stmt s(db_, "SELECT category,rating,games,version FROM ratings WHERE user_id=? ORDER BY category");
    s.i(1, user);
    int n = 0;
    while (s.row()) {
        int c = static_cast<int>(s.integer(0));
        if (c != n || c > 2)
            throw Error("invalid rating profile");
        p.ratings[c] = {static_cast<int>(s.integer(1)), s.integer(2), s.integer(3)};
        ++n;
    }
    if (n != 3)
        throw Error("incomplete rating profile");
    return p;
}
Id Database::save_game(const GameRecord &g) {
    validate(g);
    const auto digest = fingerprint(g);
    Transaction tx(db_);
    {
        Stmt q(db_, "SELECT id,digest FROM games WHERE idem_key=?");
        q.t(1, g.idempotency_key);
        if (q.row()) {
            if (q.str(1) != digest)
                throw Error("idempotency key conflict");
            Id id = q.integer(0);
            tx.commit();
            return id;
        }
    }
    Stmt s(db_,
           "INSERT INTO "
           "games(idem_key,digest,white_user,black_user,white_name,black_name,kind,rated,minutes,initial_"
           "fen,outcome,reason,started_ms,ended_ms,white_ms,black_ms,undos,hints,evaluations,room_mode,"
           "room_name,private_room,difficulty) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    s.t(1, g.idempotency_key);
    s.blob(2, digest.data(), digest.size());
    s.nullable(3, g.white.user);
    s.nullable(4, g.black.user);
    s.t(5, g.white.name);
    s.t(6, g.black.name);
    s.t(7, g.kind);
    s.i(8, g.rated);
    s.i(9, g.minutes);
    s.t(10, g.initial_fen);
    s.t(11, g.outcome);
    s.t(12, g.reason);
    s.i(13, g.started_unix_ms);
    s.i(14, g.ended_unix_ms);
    s.i(15, g.white_ms);
    s.i(16, g.black_ms);
    s.i(17, g.undos);
    s.i(18, g.hints);
    s.i(19, g.evaluations);
    s.t(20, g.room_mode);
    s.t(21, g.room_name);
    s.i(22, g.private_room);
    s.i(23, g.difficulty);
    s.done();
    Id id = sqlite3_last_insert_rowid(db_);
    std::int64_t index = 0;
    Stmt p(db_, "INSERT INTO plies VALUES(?,?,?,?,?)");
    for (const auto &m : g.moves) {
        p.reset();
        p.i(1, id);
        p.i(2, ++index);
        p.t(3, m.uci);
        p.i(4, m.white_ms);
        p.i(5, m.black_ms);
        p.done();
    }
    if (g.rated) {
        auto c = static_cast<int>(*category_for(g.minutes));
        for (const auto &u : g.rating_updates) {
            int old = 0;
            {
                Stmt q(db_, "SELECT rating FROM ratings WHERE user_id=? AND category=? AND version=? AND "
                            "games=version");
                q.i(1, u.user);
                q.i(2, c);
                q.i(3, u.expected_version);
                if (!q.row())
                    throw Error("rating version conflict");
                old = static_cast<int>(q.integer(0));
            }
            if (u.old_rating && u.old_rating != old)
                throw Error("old rating mismatch");
            Stmt update(db_, "UPDATE ratings SET rating=?, games=games+1, version=version+1 WHERE "
                             "user_id=? AND category=? AND version=?");
            update.i(1, u.new_rating);
            update.i(2, u.user);
            update.i(3, c);
            update.i(4, u.expected_version);
            update.done();
            if (sqlite3_changes(db_) != 1)
                throw Error("rating version conflict");
            Stmt audit(db_, "INSERT INTO game_rating_updates VALUES(?,?,?,?,?)");
            audit.i(1, id);
            audit.i(2, u.user);
            audit.i(3, u.expected_version);
            audit.i(4, old);
            audit.i(5, u.new_rating);
            audit.done();
        }
    }
    tx.commit();
    return id;
}
std::vector<HistoryItem> Database::history(Id user, int limit, int offset, const std::string &kind) {
    page(limit, offset);
    Stmt s(db_, R"SQL(
        SELECT g.id,kind,outcome,reason,white_name,black_name,ended_ms,rated,
               white_user=?1,minutes,COALESCE(new_rating-old_rating,0),undos,hints,evaluations
        FROM games g LEFT JOIN game_rating_updates u ON u.game_id=g.id AND u.user_id=?1
        WHERE (white_user=?1 OR black_user=?1) AND (?2='' OR kind=?2)
        ORDER BY ended_ms DESC,g.id DESC LIMIT ?3 OFFSET ?4
    )SQL");
    s.i(1, user);
    s.t(2, kind);
    s.i(3, limit);
    s.i(4, offset);
    std::vector<HistoryItem> result;
    auto integer = [&](int i) { return static_cast<int>(s.integer(i)); };
    while (s.row())
        result.push_back({s.integer(0), s.str(1), s.str(2), s.str(3), s.str(4), s.str(5), s.integer(6),
                          integer(7) != 0, integer(8) != 0, integer(9), integer(10), integer(11),
                          integer(12), integer(13)});
    return result;
}
std::vector<Statistics> Database::statistics(Id user) {
    Stmt s(db_, R"SQL(
        SELECT kind, SUM((white_user IS ?1 AND outcome='white_win') OR
                         (black_user IS ?1 AND outcome='black_win')),
               SUM(outcome='draw'),COUNT(*)
        FROM games WHERE white_user=?1 OR black_user=?1 GROUP BY kind ORDER BY kind
    )SQL");
    s.i(1, user);
    std::vector<Statistics> result;
    while (s.row()) {
        int wins = s.integer(1), draws = s.integer(2);
        result.push_back({s.str(0), wins, draws, static_cast<int>(s.integer(3)) - wins - draws});
    }
    return result;
}
std::optional<GameRecord> Database::game(Id user, Id game_id) {
    GameRecord g;
    {
        Stmt s(
            db_,
            "SELECT "
            "idem_key,white_user,black_user,white_name,black_name,kind,rated,minutes,initial_fen,outcome,"
            "reason,started_ms,ended_ms,white_ms,black_ms,undos,hints,evaluations,room_mode,room_name,"
            "private_room,difficulty FROM games WHERE id=? AND (white_user=? OR black_user=?)");
        s.i(1, game_id);
        s.i(2, user);
        s.i(3, user);
        if (!s.row())
            return std::nullopt;
        g.idempotency_key = s.str(0);
        g.white = {s.optional_id(1), s.str(3)};
        g.black = {s.optional_id(2), s.str(4)};
        g.kind = s.str(5);
        g.rated = s.integer(6) != 0;
        g.minutes = static_cast<int>(s.integer(7));
        g.initial_fen = s.str(8);
        g.outcome = s.str(9);
        g.reason = s.str(10);
        g.started_unix_ms = s.integer(11);
        g.ended_unix_ms = s.integer(12);
        g.white_ms = s.integer(13);
        g.black_ms = s.integer(14);
        g.undos = static_cast<int>(s.integer(15));
        g.hints = static_cast<int>(s.integer(16));
        g.evaluations = static_cast<int>(s.integer(17));
        g.room_mode = s.str(18);
        g.room_name = s.str(19);
        g.private_room = s.integer(20) != 0;
        g.difficulty = s.integer(21);
    }
    {
        Stmt s(db_, "SELECT uci,white_ms,black_ms FROM plies WHERE game_id=? ORDER BY ply");
        s.i(1, game_id);
        while (s.row())
            g.moves.push_back({s.str(0), s.integer(1), s.integer(2)});
    }
    {
        Stmt s(db_, "SELECT user_id,expected_version,new_rating,old_rating FROM game_rating_updates WHERE "
                    "game_id=? ORDER BY user_id");
        s.i(1, game_id);
        while (s.row())
            g.rating_updates.push_back({s.integer(0), s.integer(1), static_cast<int>(s.integer(2)),
                                        static_cast<int>(s.integer(3)), s.integer(1) + 1});
    }
    return g;
}
std::vector<Profile> Database::leaderboard(Category category, int limit, int offset) {
    page(limit, offset);
    int c = static_cast<int>(category);
    if (c < 0 || c > 2)
        throw Error("invalid category");
    std::vector<Id> ids;
    {
        Stmt s(db_, "SELECT user_id FROM ratings WHERE category=? ORDER BY rating DESC,user_id ASC LIMIT ? "
                    "OFFSET ?");
        s.i(1, c);
        s.i(2, limit);
        s.i(3, offset);
        while (s.row())
            ids.push_back(s.integer(0));
    }
    std::vector<Profile> result;
    for (Id id : ids) {
        auto p = profile(id);
        if (p)
            result.push_back(*p);
    }
    return result;
}
} // namespace netchess::db
