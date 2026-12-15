// Stockfish integration tests (needs /usr/games/stockfish or STOCKFISH env var).
#include <cstdlib>
#include <sys/select.h>

#include "check.hpp"
#include "chess_util.hpp"
#include "engine.hpp"

using namespace ncc;

int main() {
    // info line parsing
    EngineInfo info;
    CHECK(Engine::parse_info("info depth 12 seldepth 18 multipv 1 score cp -35 nodes 1000 pv e7e5 g1f3", info));
    CHECK(info.depth == 12 && !info.mate && info.score == -35 && info.pv.size() == 2);
    CHECK(Engine::parse_info("info depth 5 score mate 2 pv d8h4", info));
    CHECK(info.mate && info.score == 2);
    CHECK(!Engine::parse_info("info string NNUE enabled", info));
    CHECK(!Engine::parse_info("info depth 3 currmove e2e4 currmovenumber 1", info));
    CHECK(white_cp(info, false) < -9000);  // black mates
    CHECK(score_text(info, false) == "#-2");

    const char *env = std::getenv("STOCKFISH");
    Engine e;
    if (!e.start(env ? env : "/usr/games/stockfish")) {
        std::printf("cannot start stockfish: %s\n", e.error().c_str());
        return 1;
    }
    std::printf("engine: %s\n", e.name().c_str());

    // mate in one: white Qh5xf7#
    std::string fen = "r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4";
    SearchLimit lim;
    lim.depth = 8;
    auto id = e.go(fen, {}, lim);
    auto r = e.wait(id, 10000);
    CHECK(r && r->bestmove == "h5f7");
    CHECK(r && r->info.mate && r->info.score == 1);

    // a newer request supersedes the running one: only the new result is delivered
    lim = SearchLimit{};
    lim.movetime_ms = 2000;
    auto old_id = e.go(START_FEN, {}, lim);
    lim.movetime_ms = 100;
    auto new_id = e.go(fen, {}, lim);
    auto r2 = e.wait(new_id, 5000);
    CHECK(r2 && r2->id == new_id && r2->bestmove == "h5f7");
    CHECK(old_id != new_id);
    CHECK(!e.busy());

    // position given as start + moves
    lim = SearchLimit{};
    lim.depth = 6;
    id = e.go(START_FEN, {"f2f3", "e7e5", "g2g4"}, lim);
    r = e.wait(id, 10000);
    CHECK(r && r->bestmove == "d8h4");

    // difficulty levels return a legal move quickly
    for (int lvl : {1, 4, 8}) {
        CHECK(e.set_level(lvl));
        lim = SearchLimit{};
        lim.movetime_ms = e.level_movetime();
        id = e.go(START_FEN, {}, lim);
        r = e.wait(id, 5000);
        chess::Board b;
        CHECK(r && find_legal(b, r->bestmove).has_value());
    }
    e.set_option("Skill Level", "20");

    // cancel drops the result
    lim = SearchLimit{};
    lim.movetime_ms = 3000;
    id = e.go(START_FEN, {}, lim);
    e.cancel();
    CHECK(!e.wait(id, 1500));
    CHECK(!e.busy());

    // analysis of a short game with an obvious blunder (2. g4?? allows Qh4#)
    Analyzer an;
    lim = SearchLimit{};
    lim.depth = 10;
    CHECK(an.start(e, START_FEN, {"f2f3", "e7e5", "g2g4", "d8h4"}, lim));
    while (an.active()) {  // drive it like the client event loop does
        std::vector<EngineResult> res;
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(e.fd(), &fds);
        timeval tv{5, 0};
        if (select(e.fd() + 1, &fds, nullptr, nullptr, &tv) <= 0) break;
        e.on_readable(res);
        for (auto &x : res) an.on_result(e, x);
    }
    CHECK(!an.active());
    auto rep = an.report();
    CHECK(rep.size() == 4);
    if (rep.size() == 4) {
        CHECK(rep[2].san == "g4");
        CHECK(rep[2].label == "blunder");
        CHECK(rep[3].san == "Qh4#");
        CHECK(rep[3].eval_after < -9000);
    }
    std::printf("%s", an.summary().c_str());

    e.quit();
    CHECK(!e.running());
    TEST_DONE("test_engine");
}
