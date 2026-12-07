#include "database.hpp"
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
#include <unistd.h>
using namespace netchess::db;
int main() {
    char file[]="/tmp/netchess-db-XXXXXX";
    int fd=mkstemp(file); assert(fd>=0); close(fd);
    struct Cleanup { std::string p; ~Cleanup(){ std::remove(p.c_str()); std::remove((p+"-wal").c_str()); std::remove((p+"-shm").c_str()); } } cleanup{file};
    Id a=0,b=0,c=0,gid=0;
    {
        Database db(file);
        auto aa=db.register_user("Alice","test-only-password-1");
        auto bb=db.register_user("Bob","test-only-password-2");
        auto cc=db.register_user("Charlie","test-only-password-3");
        assert(aa&&bb&&cc); a=*aa;b=*bb;c=*cc;
        assert(!db.register_user("ALICE","test-only-password-4"));
        assert(!db.register_user("a' OR 1=1","test-only-password"));
        assert(!db.authenticate("Alice","wrong-password"));
        assert(!db.authenticate("Nobody","wrong-password"));
        auto p=db.authenticate("aLiCe","test-only-password-1");
        assert(p&&p->id==a&&p->username=="Alice"&&p->ratings[1].value==1200);
        GameRecord g; g.idempotency_key="test-game-1"; g.white={a,"Alice"}; g.black={b,"Bob"};
        g.kind="pvp";g.rated=true;g.minutes=3;
        g.initial_fen="rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
        g.outcome="white_win";g.reason="resignation";g.moves={{"e2e4",179000,180000}};
        g.white_ms=179000;g.black_ms=180000;g.ended_unix_ms=100;
        g.rating_updates={{a,0,1220},{b,0,1180}};
        gid=db.save_game(g);assert(db.save_game(g)==gid);
        assert(db.profile(a)->ratings[1].games==1);
        assert(db.profile(a)->ratings[1].version==1);
        assert(db.profile(a)->ratings[1].value==1220);
        assert(db.profile(a)->ratings[0].value==1200);
        auto stored=db.game(a,gid);assert(stored&&stored->moves.size()==1&&stored->moves[0].uci=="e2e4");
        assert(!db.game(c,gid));assert(db.history(c).empty());
        assert(db.history(a).size()==1);assert(db.leaderboard(Category::Blitz,1)[0].id==a);
        auto bad=g;bad.outcome="draw";
        bool threw=false;try{db.save_game(bad);}catch(const Error&){threw=true;}assert(threw);
        bad=g;bad.idempotency_key="rollback";bad.rating_updates={{a,1,1240},{b,0,1160}};
        threw=false;try{db.save_game(bad);}catch(const Error&){threw=true;}assert(threw);
        assert(db.profile(a)->ratings[1].value==1220);assert(db.history(a).size()==1);
        auto ai=g;ai.idempotency_key="test-ai";ai.kind="assisted";ai.rated=false;ai.minutes=0;
        ai.black={std::nullopt,"Stockfish"};ai.rating_updates.clear();ai.hints=1;
        db.save_game(ai);assert(db.history(a).size()==2);assert(db.profile(a)->ratings[1].games==1);
    }
    {
        Database db(file);
        assert(db.authenticate("Alice","test-only-password-1"));
        assert(db.game(b,gid));assert(db.history(a).size()==2);
        assert(db.profile(b)->ratings[1].value==1180);
        assert(db.history(a,1,1).size()==1);
    }
    std::cout<<"database tests passed\n";
}
