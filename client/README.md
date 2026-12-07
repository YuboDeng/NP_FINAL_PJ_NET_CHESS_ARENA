# Reference client
C++17 nonblocking POSIX TCP core using the existing Server protocol and vendored chess library. Build with make -C client. Run make -C client test for model and mock TCP tests. Dependencies: g++, make, nlohmann-json3-dev, Python 3 for tests.

The client_cli executable accepts one compact JSON command per line on stdin and emits complete JSON view states on stdout. A single ACK may be pending at once. Server events are applied before ACK dispatch. The GUI can run the executable as a child process; it does not own the network socket. Local-only commands: local_move (uci), local_cancel_premove, local_quit. Other requests follow docs/PROTOCOL.md. On ACK timeout the connection closes to avoid pairing a late response to another request.

Game snapshots, revision-aware history, late spectator synchronization, legal move preview, revalidated premove, engine job tracking and local analysis board are implemented. Completed games are kept in a bounded connection-local cache. No invented registered-login, resume or DB wire API. Account secrets must not be transmitted using the current plaintext guest protocol. IPv4 numeric address / localhost only. No server code modified.

Tests provided; see prototype status for verification.