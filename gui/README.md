# NetChess Arena — desktop client

Full-app branch presentation redesign, based on the project's proposed dark
green chess interface. Python 3 / Tkinter UI over the existing C++17 POSIX
client subprocess. The GUI does not open a network socket, access SQLite,
or launch Stockfish. No new runtime packages beyond the existing Tkinter and
DejaVu font dependencies.

## Run (Linux/WSL with graphical display)
    make -C client
    python3 gui/app.py

Start the existing Server separately. Enter a guest display name, IPv4
address (or localhost), and port. The UI connects then logs in automatically.
For the offline LAN demo, prepare all build/runtime dependencies beforehand.

## User workflow
- Lobby: quick unrated match, room browser/filter, private applications, room
  creation, and Stockfish setup. Refresh automatically while idle in the lobby.
- Room: member names, seats, ready state, queue, host controls, approvals and
  chat. Mode-specific controls are shown according to the authoritative state.
- Game: auto-orient by color, player cards and clocks, click/drag input, promotion,
  move history, premove, draw/resign, spectator view and assisted engine controls.
- Review: select a connection-local completed game or review a spectator's
  synchronized live history. Local variations never modify the official game.
  Post-game evaluation is labeled as evaluation of the recorded ply.
- Guest login only. No fake registered accounts, ratings, permanent history,
  leaderboard, or automatic session recovery. Full-app Server supports an
  optional resume extension, but the current client core does not yet opt in.
- The existing list_rooms response contains room names/counts but no game status
  or global player directory. Join a room to discover/observe its game; advanced
  watch-by-ID remains optional. Move history displays UCI coordinate notation.
  Direct matchmaking has no remote username field; use generic opponent labels.

## Tests
    python3 -m unittest discover -s gui/tests -v
    make -C client test

Presentation tests cover board parsing, room policy, player names, result,
clock and evaluation formatting; they do not establish live GUI correctness.
Manually verify two guests, private approval, room modes, match, assisted
training, spectator, replay, and disconnect. The full-app branch remains a
prototype until real-server integration is verified.
