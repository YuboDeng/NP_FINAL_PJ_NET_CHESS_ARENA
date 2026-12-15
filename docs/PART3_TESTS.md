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

## Other regression suites

The original client library and Stockfish wrapper can be tested with `make -C client test`. Set `STOCKFISH` for that legacy suite when the executable is outside `/usr/games/stockfish`. The integrated server uses `NETCHESS_STOCKFISH` instead.

For the original server suite use a dedicated local process with a separate port and database. For example, in one terminal run `NETCHESS_DB=:memory: ./server/server 18080` and in a second run `python3 server/tests/test_application.py --port 18080 -v --slow`. It is separate from `make test`. The suite has optional local PID tests for engine recovery and FD capacity and a time-gated UTC+8 midnight check. Follow the original server test instructions only on a disposable development process. Some Linux runtimes omit `/proc/<pid>/task/<pid>/children`, which that engine test reads.

## Manual demo and acceptance

1. Run `make demo PLAYERS=3`. Register two throwaway accounts and enter a third name as a guest. Start a public, rated 5-minute Casual room, take seats and ready the two registered players. Join or watch with the guest. Check messages in Chat, board orientation and clocks.
2. Play `e2e4`, `e7e5`, `g1f3` and `b8c6`. Try a local line from the spectator window while a real move arrives. Verify live players never see that local line. Try dragging and two-click input, flip, premove and cancellation.
3. Resign with one registered player. Wait for Saved. Leave the room, select Blitz in Rankings and open History on both accounts. For two brand-new accounts the winner should have 1220 and the loser 1180. The other categories stay at 1200.
4. Replay to a middle ply, check both clocks, try and undo a variation, cancel a search and start another. Compare Practice to Challenge and check that neither changes a rating. Reopen the same database after a normal restart and verify the same history.
5. Repeat with a real desktop, WSLg and a separate physical client over the intended classroom network. Verify LAN address, display and firewall settings in advance. Offscreen tests exercise Qt and real sockets on one machine. They do not validate those deployment conditions.
