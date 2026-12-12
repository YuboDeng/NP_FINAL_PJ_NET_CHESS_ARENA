#include "database.hpp"
#include <sqlite3.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
#include <unistd.h>
using namespace netchess::db;
// Downgrade only our disposable fixture. Dropping the v2 columns leaves a
// populated v1 database with a real password, rating audit and replay.
static void make_v1(const char *file) {
    sqlite3 *raw = nullptr;
    assert(sqlite3_open(file, &raw) == SQLITE_OK);
    assert(sqlite3_exec(raw, R"SQL(
        BEGIN;
        ALTER TABLE games DROP COLUMN room_mode;
        ALTER TABLE games DROP COLUMN room_name;
        ALTER TABLE games DROP COLUMN private_room;
        ALTER TABLE games DROP COLUMN difficulty;
        PRAGMA user_version=1;
        COMMIT;
    )SQL",
                        nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(sqlite3_close(raw) == SQLITE_OK);
}
int main() {
    char file[] = "/tmp/netchess-db-XXXXXX";
    int fd = mkstemp(file);
    assert(fd >= 0);
    close(fd);
    struct Cleanup {
        std::string p;
        ~Cleanup() {
            std::remove(p.c_str());
            std::remove((p + "-wal").c_str());
            std::remove((p + "-shm").c_str());
        }
    } cleanup{file};
    Id a = 0, b = 0, c = 0, gid = 0;
    {
        Database db(file);
        auto aa = db.register_user("Alice", "test-only-password-1");
        auto bb = db.register_user("Bob", "test-only-password-2");
        auto cc = db.register_user("Charlie", "test-only-password-3");
        assert(aa && bb && cc);
        a = *aa;
        b = *bb;
        c = *cc;
        assert(!db.register_user("ALICE", "test-only-password-4"));
        assert(!db.register_user("a' OR 1=1", "test-only-password"));
        assert(!db.authenticate("Alice", "wrong-password"));
        assert(!db.authenticate("Nobody", "wrong-password"));
        auto p = db.authenticate("aLiCe", "test-only-password-1");
        assert(p && p->id == a && p->username == "Alice" && p->ratings[1].value == 1200);
        GameRecord g;
        g.idempotency_key = "test-game-1";
        g.white = {a, "Alice"};
        g.black = {b, "Bob"};
        g.kind = "pvp";
        g.rated = true;
        g.minutes = 3;
        g.initial_fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
        g.outcome = "white_win";
        g.reason = "resignation";
        g.moves = {{"e2e4", 179000, 180000}};
        g.white_ms = 179000;
        g.black_ms = 180000;
        g.ended_unix_ms = 100;
        g.rating_updates = {{a, 0, 1220}, {b, 0, 1180}};
        gid = db.save_game(g);
        assert(db.save_game(g) == gid);
        assert(db.profile(a)->ratings[1].games == 1);
        assert(db.profile(a)->ratings[1].version == 1);
        assert(db.profile(a)->ratings[1].value == 1220);
        assert(db.profile(a)->ratings[0].value == 1200);
        auto stored = db.game(a, gid);
        assert(stored && stored->moves.size() == 1 && stored->moves[0].uci == "e2e4");
        assert(!db.game(c, gid));
        assert(db.history(c).empty());
        assert(db.history(a).size() == 1);
        assert(db.leaderboard(Category::Blitz, 1)[0].id == a);
        auto bad = g;
        bad.outcome = "draw";
        bool threw = false;
        try {
            db.save_game(bad);
        } catch (const Error &) {
            threw = true;
        }
        assert(threw);
        bad = g;
        bad.idempotency_key = "rollback";
        bad.rating_updates = {{a, 1, 1240}, {b, 0, 1160}};
        threw = false;
        try {
            db.save_game(bad);
        } catch (const Error &) {
            threw = true;
        }
        assert(threw);
        assert(db.profile(a)->ratings[1].value == 1220);
        assert(db.history(a).size() == 1);
        auto ai = g;
        ai.idempotency_key = "test-ai";
        ai.kind = "assisted";
        ai.rated = false;
        ai.minutes = 0;
        ai.black = {std::nullopt, "Stockfish"};
        ai.rating_updates.clear();
        ai.hints = 1;
        db.save_game(ai);
        assert(db.history(a).size() == 2);
        assert(db.profile(a)->ratings[1].games == 1);
    }
    if (sqlite3_libversion_number() >= 3035000)
        make_v1(file);
    {
        Database db(file);
        assert(db.authenticate("Alice", "test-only-password-1"));
        assert(db.game(b, gid));
        assert(db.history(a).size() == 2);
        assert(db.profile(b)->ratings[1].value == 1180);
        assert(db.history(a, 1, 1).size() == 1);
        auto original = db.game(a, gid).value();
        assert(original.room_mode.empty() && original.difficulty == -1);
        assert(original.moves.at(0).white_ms == 179000 && original.moves.at(0).black_ms == 180000);
        assert(db.save_game(original) == gid);
        assert(db.history(a, 10, 0, "pvp").at(0).delta == 20);
        assert(db.history(b, 10, 0, "pvp").at(0).delta == -20);
        assert(db.statistics(a).size() == 2 && db.statistics(b).at(0).losses == 1);
        assert(db.leaderboard(Category::Rapid, 1, 1).at(0).id == b);
        assert(db.history(a, 1, 0, "assisted").at(0).hints == 1);
        auto invalid = original;
        invalid.idempotency_key = "bad-update";
        invalid.rating_updates = {{a, 1, 1240, 1220, 2}, {b, 1, 1160, 1180, 3}};
        auto must_fail = [&](const GameRecord &g) {
            try {
                db.save_game(g);
                assert(false);
            } catch (const Error &) {
            }
            assert(db.history(a).size() == 2 && db.profile(a)->ratings[1].value == 1220);
        };
        must_fail(invalid);
        invalid.rating_updates[1].new_games = 2;
        invalid.rating_updates[1].old_rating = 1200;
        must_fail(invalid);
        invalid.black = {std::nullopt, "Visitor"};
        must_fail(invalid);
        invalid.rating_updates.clear();
        invalid.rated = false;
        invalid.white.user.reset();
        must_fail(invalid);
        auto room = original;
        room.idempotency_key = "mixed-room";
        room.rated = false;
        room.rating_updates.clear();
        room.white = {std::nullopt, "Visitor"};
        room.room_name = "Private room";
        room.private_room = true;
        room.room_mode = "manual";
        auto id = db.save_game(room);
        auto saved = db.game(b, id).value();
        assert(saved.room_mode == room.room_mode && saved.room_name == room.room_name &&
               saved.private_room);
        assert(!db.game(a, id) && !db.history(b).at(0).as_white);
        assert(db.history(b).at(0).id == id && db.history(b, 1, 1).at(0).id == gid);
        assert(db.profile(b)->ratings[1].games == 1);
        assert(db.save_game(room) == id);
        room.private_room = false;
        must_fail(room);
    }
    std::cout << "database tests passed\n";
}
