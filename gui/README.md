# NetChess desktop client

This is the integrated Part 3 frontend. It uses Qt 6 Widgets, C++17 and Make with the team's `client` sources and the chess header already in `server/third_party/chess`. It uses the system Qt libraries dynamically. The original SFML entry point under `client/` remains available separately. The integrated build requires neither SFML nor a local Stockfish executable on the client.

## Release scope

Qt is the official integrated frontend in main `cd3195c`. Its heartbeat, resume, login and player directory are independent of the legacy App update. Part 3 and RC Qt integration tests passed; visible WSLg startup and force logout were manually confirmed. See [release validation](../docs/PART3_TESTS.md) for pending physical LAN and compact-window acceptance.

## Windows x64 (native release candidate)

See [Windows deployment](WINDOWS.md) for the separate native build and portable ZIP workflow. No changes to the Linux server are required.

## Linux / WSLg

Run from the repository root in a Linux desktop or an Ubuntu WSL shell with a display.

```sh
sudo apt update
sudo apt install build-essential pkg-config qt6-base-dev qmake6 nlohmann-json3-dev fonts-dejavu-core
make -C gui qt-info
make -C gui -j2
./gui/build/arena --host 127.0.0.1 --port 8080
```

Start the **integrated server** from the same set of sources. You can change the server address in the login form. For a network demo enter the server's reachable IPv4 address. Stockfish and the database live on that machine.

## Finding Qt

The GUI Makefile first asks pkg-config for both Qt6Widgets and Qt6Test. On Ubuntu 22.04, Qt 6.2.4 ships with the required headers but can lack the pkg-config files. The Makefile then queries qmake6 for the headers and libraries. Run `make -C gui qt-info` to see the selected Qt version and discovery method. Both `via qmake6` and `via pkg-config` are supported. For an installation outside the Ubuntu package paths, set `QMAKE` to the absolute path of the Qt 6 qmake executable if pkg-config cannot find the Qt modules. Run `make -C gui clean` when switching between different Qt installations.

## What to try

1. Enter a name and password and click **Register**. Enter the same password again and click **Sign in**. Alternatively enter a display name and choose **Play as guest**. Use throwaway credentials on a trusted lab network. This TCP protocol has no TLS.
2. Pick the same minutes and rating setting on both clients for **Find match**. Click **Cancel search** to stop waiting. The **Players** tab can watch a player in a spectatable room.
3. In **Create room**, Casual uses open seats, Manual assigns two distinct players via **Host**, Rotation and Arena fill seats from a queue. Arena locks room settings. A private room's host can approve or decline requests. Transfer ownership from **Host**. Chat is room-wide.
4. Sit or join the queue, then both players press **Ready**. A rated game needs two registered players. Click two squares or drag. Choose a piece on promotion. An opponent-turn move queues a premove. Right-click to cancel. You can flip the board. An intended draw claim accepts a UCI move such as `e2e4` or an empty field for the current position.
5. **Resign** or leaving a playing seat/room asks for confirmation. A direct PvP result offers rematch. In a room return to Members and ready again. Leave the room or cancel matchmaking before logging out.
6. A spectator's live board is read-only. **Analyze a copy** opens an isolated board. Jump to a ply with the slider and choose **Try a line**. Undo and redo affect the copy. **Return to live** restores the latest server position. A live player cannot enter analysis.
7. **Training** supports Challenge and Assisted practice, a side, a level from 0 to 20 and timed or unlimited games. Assisted practice adds hint, evaluation and undo. Training never changes Elo.
8. **Rankings** selects a rating category. **History** shows your own results and statistics. Select a row and **Open replay**, then jump or step through the moves. **Evaluate this position** runs the server's Stockfish on the selected recorded position. Scores are in pawns from White's perspective or mate distance. PV shows the proposed continuation. You can cancel pending analysis.
9. A short connection loss starts automatic resume and a fresh room, game and history sync. The clock keeps running. The latest resume token lives in memory. Another successful login to this account signs out the older window. After a server restart sign in again and reopen saved games from History.

## Boundaries and tests

- `BoardWidget` uses original vector drawings and hit testing for either orientation. `Window` handles presentation and requests only. Dialogs open asynchronously.
- `Endpoint` separates the UI from transport. `Online` runs connection setup off the UI thread, then pumps B's nonblocking `NetClient` with Qt timers, one outstanding ACK at a time. It processes broadcasts while waiting and does not replay uncertain moves after reconnect. Heartbeats run every ten seconds.
- `Model` applies events through B's `ClientState`. Study and review use isolated copies. The server remains authoritative. Promotion, premove, clock interpolation and snapshot checks share B's chess helpers.
- `make -C gui test` runs the offscreen mock. `make test` at repository root adds real TCP clients, the server, SQLite and Stockfish. To capture screenshots from the live UI test after building, run `mkdir -p /tmp/arena-ui` then `ARENA_SCREENSHOTS=/tmp/arena-ui python3 tests/gui_live.py`. Add `ARENA_COMPACT=1` to exercise a 960 × 650 live window.
