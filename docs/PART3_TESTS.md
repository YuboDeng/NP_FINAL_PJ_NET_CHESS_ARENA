# Part 3 test map

Run `make -j2` and then `make test` at the project root. The test suite needs the server dependencies, Qt 6 Widgets and Test, Python 3 and a working Stockfish executable. Qt runs with the offscreen platform during automated tests. No external accounts or manually running server are required.

| Checklist | Implementation | Automated verification |
| --- | --- | --- |
| C-DB-01 to 03 | Schema migration, case-insensitive accounts and salted credentials | `make -C database test` covers a disposable database, migration of populated v1 data on SQLite 3.35+, duplicate accounts, malformed input, wrong passwords and reopen. |
| C-DB-04 to 05 | Reuse `server/src/rating.cpp`, with category-scoped persistence | `python3 server/tests/test_rating.py` covers 10 groups including K thresholds, limits and invalid settlements. TCP tests cover registered, guest and training policies. |
| C-DB-06 to 09 | Permanent IDs, participant-only history, atomic saves, clock and room metadata | Database unit tests verify rollback, retry, stale versions, mixed games, category isolation, ordering and page offsets. TCP tests read full saved games after process restart. |
| C-DB-10 to 12 | Worker, version checks, ordered retries, assistance counts and statistics | `python3 tests/test_part3.py` covers five integration cases including two rated games during a real write lock and logout/login, then manual retry. |
| C-GUI-01 to 03 | Qt navigation, authentication, room search, matchmaking and private approval | `make -C gui test` checks the mock model and password mask. `python3 tests/gui_live.py` drives three Qt windows over TCP after building the GUI test binary. |
| C-GUI-04 to 06 | Room controls, board, clocks, premove, draw and promotion | Live chat, seating, ready, six plies, accepted draw and confirmed resignation. Mock tests cover promotion to a knight, premove cancellation and submission. |
| C-GUI-07 to 09 | History, ratings, replay, engine jobs and responsiveness | Live history, stepping, saved Stockfish analysis with PV, leaderboard and interrupted TCP recovery. SQLite lock tests also check that ping remains available. |
| C-GUI-10 to 12 | Spectator isolation, training and host actions | Local line with undo/redo, incoming live move, restored history after dropping all three client connections, practice hint, hidden Challenge controls, ownership transfer, Manual assignment and Rotation/Arena queues. |

The integration cases create random loopback ports and temporary databases. Two tests deliberately hold a SQLite write lock. Diagnostic `sqlite code 5` and failed save attempts are expected in these cases. They assert successful recovery and exact saved counts. Offscreen Qt may warn about popup keyboard grabs or size hints. Check process status and test assertions.

## Release validation — 2026-12-15

| Version | Test | Result |
| --- | --- | --- |
| Part 3 `94df9c3` (merged as `cd3195c`) | DB unit, Server/Qt build, Part 3 TCP integration | PASS; 5/5 (20.548s) |
| Part 3 `94df9c3` | Original server slow/PID regression | 132 PASS / 0 FAIL / 1 SKIP; 133 cases, 545.141s |
| Part 3 / merged main | Visible WSLg startup and manual force logout (Part 3); integrated main build/demo | PASS |
| Local RC `9e25911` (main + `f87fa8d`; tested locally before integration) | Clean Server, Qt, CLI build | PASS |
| Local RC `9e25911` | TCP / Session / Room / Game / Matchmaking / Rating | 12/12, 11/11, 11/11, 17/17, 11/11, 10/10 groups (72/72) |
| Local RC `9e25911` | Client state / network / engine | 46/46, 17/17, 30/30 checks (93/93; Stockfish 17.1) |
| Local RC `9e25911` | DB unit and Part 3 TCP integration | PASS; 5/5 (20.779s) |
| Local RC `9e25911` | Qt mock and three-client TCP live integration | PASS; dropped connections, token rotation, live state recovery |

These are local WSL terminal results, not CI. Groups, checks and cases are distinct counts. The identity of the original Server skip is not confirmed by the supplied summary (expected midnight A92). SQLite code 5 in deliberate write-lock tests and Qt offscreen warnings are expected. The RC 133-case regression, CLI online suite including 35-second idle heartbeat, optional SFML build, compact Qt window and physical LAN acceptance are still pending. A wrong-directory invocation of the CLI suite did not execute tests.

## Final release commands (Linux / WSL, repository root)

Install dependencies from the root README. For optional SFML use libsfml-dev. Use Windows Git for worktrees created by Windows Git; build/test in WSL. Start in the actual project root.

```sh
make -j2
make -C client -j2 build
make -C client test
make test
python3 server/tests/test_tcpserv.py
python3 server/tests/test_room.py
python3 server/tests/test_game.py --slow
python3 server/tests/test_matchmaking.py --slow
g++ -std=c++17 -Wall -Wextra -Iserver/include server/tests/test_session.cpp server/src/session.cpp -o /tmp/netchess-session-test
/tmp/netchess-session-test --expiration
```

Dedicated disposable server, terminal A:
```sh
NETCHESS_DB=:memory: ./server/server 18081
```

Terminal B (same checkout):
```sh
pgrep -a -x server
SERVER_PID=$(pgrep -f '^./server/server 18081

The original client library and Stockfish wrapper can be tested with `make -C client test`. Set `STOCKFISH` for that legacy suite when the executable is outside `/usr/games/stockfish`. The integrated server uses `NETCHESS_STOCKFISH` instead.

For the original server suite use a dedicated local process with a separate port and database. For example, in one terminal run `NETCHESS_DB=:memory: ./server/server 18080` and in a second run `python3 server/tests/test_application.py --port 18080 -v --slow`. It is separate from `make test`. The suite has optional local PID tests for engine recovery and FD capacity and a time-gated UTC+8 midnight check. Follow the original server test instructions only on a disposable development process. Some Linux runtimes omit `/proc/<pid>/task/<pid>/children`, which that engine test reads.

## Manual demo and acceptance

1. Run `make demo PLAYERS=3`. Register two throwaway accounts and enter a third name as a guest. Start a public, rated 5-minute Casual room, take seats and ready the two registered players. Join or watch with the guest. Check messages in Chat, board orientation and clocks.
2. Play `e2e4`, `e7e5`, `g1f3` and `b8c6`. Try a local line from the spectator window while a real move arrives. Verify live players never see that local line. Try dragging and two-click input, flip, premove and cancellation.
3. Resign with one registered player. Wait for Saved. Leave the room, select Blitz in Rankings and open History on both accounts. For two brand-new accounts the winner should have 1220 and the loser 1180. The other categories stay at 1200.
4. Replay to a middle ply, check both clocks, try and undo a variation, cancel a search and start another. Compare Practice to Challenge and check that neither changes a rating. Reopen the same database after a normal restart and verify the same history.
5. Repeat with a real desktop, WSLg and a separate physical client over the intended classroom network. Verify LAN address, display and firewall settings in advance. Offscreen tests exercise Qt and real sockets on one machine. They do not validate those deployment conditions.
)
# Confirm exactly one PID belonging to the disposable server.
set -o pipefail
python3 server/tests/test_application.py --port 18081 --slow --server-pid "$SERVER_PID" -v 2>&1 | tee final-release-server-tests.log
```

Stop/restart that server before the CLI online test. Run the latter on the integrated main or the RC containing f87fa8d:
```sh
set -o pipefail
python3 client/tests/online_test.py --port 18081 2>&1 | tee final-release-client-tests.log
```

Do not run both suites concurrently on the same server. Optional: `make -C client gui` (SFML), `ARENA_COMPACT=1 python3 tests/gui_live.py` (compact Qt). Midnight A92 requires a separate time-gated run.

## Other regression suites

The original client library and Stockfish wrapper can be tested with `make -C client test`. Set `STOCKFISH` for that legacy suite when the executable is outside `/usr/games/stockfish`. The integrated server uses `NETCHESS_STOCKFISH` instead.

For the original server suite use a dedicated local process with a separate port and database. For example, in one terminal run `NETCHESS_DB=:memory: ./server/server 18080` and in a second run `python3 server/tests/test_application.py --port 18080 -v --slow`. It is separate from `make test`. The suite has optional local PID tests for engine recovery and FD capacity and a time-gated UTC+8 midnight check. Follow the original server test instructions only on a disposable development process. Some Linux runtimes omit `/proc/<pid>/task/<pid>/children`, which that engine test reads.

## Manual demo and acceptance

1. Run `make demo PLAYERS=3`. Register two throwaway accounts and enter a third name as a guest. Start a public, rated 5-minute Casual room, take seats and ready the two registered players. Join or watch with the guest. Check messages in Chat, board orientation and clocks.
2. Play `e2e4`, `e7e5`, `g1f3` and `b8c6`. Try a local line from the spectator window while a real move arrives. Verify live players never see that local line. Try dragging and two-click input, flip, premove and cancellation.
3. Resign with one registered player. Wait for Saved. Leave the room, select Blitz in Rankings and open History on both accounts. For two brand-new accounts the winner should have 1220 and the loser 1180. The other categories stay at 1200.
4. Replay to a middle ply, check both clocks, try and undo a variation, cancel a search and start another. Compare Practice to Challenge and check that neither changes a rating. Reopen the same database after a normal restart and verify the same history.
5. Repeat with a real desktop, WSLg and a separate physical client over the intended classroom network. Verify LAN address, display and firewall settings in advance. Offscreen tests exercise Qt and real sockets on one machine. They do not validate those deployment conditions.
