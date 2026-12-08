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

## Immersive browser UI (experimental)
Build the same C++ client, then run:

    python3 gui/web_app.py --no-open

Open the exact printed localhost URL in a WebGL 2 browser (Chrome/Edge/Firefox).
The URL contains a local UI authorization token; do not share it. Use a
separate launcher process per player. The HTTP bridge is loopback-only; each
device runs its own bridge and C++ client and connects to the same remote
chess TCP server. Nothing is fetched from a CDN or the Internet.

The renderer generates all six chess piece meshes procedurally, with GLSL
lighting, shadow mapping, animated move transitions, camera orbit (right drag),
zoom (scroll), top view, flip and a 2D fallback. Both browser and Tkinter
clients share the existing controller and authoritative TCP protocol.
The browser UI is additional, not a replacement for the tested desktop fallback.
This is WebGL 2 / GLSL ES with JavaScript rendering code, not native C++ OpenGL.

Before the demo verify GPU/WebGL availability, mouse picking, promotion,
castling, captures, spectator synchronization, private room approvals and
the real server on two devices. Geometry and JS syntax checks alone do not
prove browser or end-to-end correctness.
