# Independent integration prototype
Server baseline: 173335b578db0b1f3da118b87ac313ed36a3eabd (finalize the server).
The server directory remains identical to that baseline. Main and teammate
branches are not modified.

## Build
On Linux/WSL:
sudo apt install build-essential nlohmann-json3-dev libsqlite3-dev libssl-dev stockfish python3 python3-tk fonts-dejavu
make -C database test
make -C client test
make -C server build
Run ./server/server from root, then python3 gui/app.py in another terminal.
Open another GUI process for multiplayer or spectator testing.
Use only a private development network; existing Server uses plaintext TCP.

## Boundaries
Database is standalone and synchronous for a future DB worker. Registered
login, permanent game storage, rated matchmaking, history and leaderboard
cannot work through unchanged Server until Application connects that API.
No alternate account service or invented wire commands. No heartbeat or
resume token yet. Stockfish is the existing Server implementation.
Client is C++17; GUI is a Tkinter reference, not a native C++ GUI.
Prototype tests must be executed before acceptance; the user's Server
120 PASS / 1 SKIP is not evidence that new modules passed.
