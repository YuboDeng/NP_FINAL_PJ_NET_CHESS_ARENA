# Part 3 integration notes

Part 3 was developed against `29b6fdcb57e0a1f2a8507ebb8fb7f04c396d56f4` and merged into main as `cd3195c`. This is the account/session/persistence extension of PROTOCOL.md, not an alternative wire contract. The public interface for SQLite is in [database.hpp](../database/include/database.hpp). Read the [DB contract](../database/README.md), [GUI guide](../gui/README.md) and [test map](PART3_TESTS.md) alongside the earlier [protocol](PROTOCOL.md).

## Source ownership and merge order

1. `database/` extends the shared prototype from `prototype-client-db` (`3c2ee357`) and `prototype-full-app` (`545bda6f`). It builds without Qt, the server or the client.
2. The server adapter links this library to the existing event loop, session manager, rating manager and Stockfish queue. The original move rules, rating formula, random colors and room policies remain with the server team. An updated server is required for registration, saved history and session snapshots.
3. The merged legacy client baseline is `02da3f92`. The newer `f87fa8d` heartbeat/resume/player-list update was validated in local RC `9e25911` (build, unit, DB and Qt integration) and is now integrated in main; CLI online acceptance remains pending. Qt implements these features independently. Preserve both contributors' changes when integrating.
4. `gui/` adds a separate Qt 6 desktop executable. It links the three client sources above. The older SFML executable and prototype Python/web interfaces are separate experiments. The default target uses the Qt frontend. The GUI neither starts a local engine nor links SQLite.
5. The root Makefile, `scripts/demo.py` and `tests/` build, launch and verify the integration. Changes to the existing root README refer to this version. The Part 3 test map distinguishes automated coverage from desktop and two-machine acceptance.

## Transport additions

The original UTF-8 NDJSON framing and events remain in effect. Each request is one JSON object followed by LF. Send the next database-backed request only after the corresponding ACK. A broadcast can precede an ACK. Continue to process unrelated events while waiting. The server derives the account from the authenticated connection, even if a request includes a different uid.

| Request type | Request fields | Success payload |
| --- | --- | --- |
| `register` | `username`, `password` | Creates one account. Call `login` separately. |
| `login` | `username`, `password` | `pid`, `uid`, `username`, `resume_token`, `ratings` and `pending`. The previous connection receives `force_logout` on takeover. |
| `get_session_state` | none | `pid`, `username`, `registered`, `queued` and nullable `room` and `game` snapshots in the original event formats. Includes direct and training games. |
| `get_profile` | none | `username`, `ratings`, `pending` and `stats` grouped by kind. Each category contains `rating` and `games`. Missing stats mean zero games. |
| `get_leaderboard` | `category`, `limit`, `offset` | `rows` of rank, username, rating and games. Accepts `bullet`, `blitz` (default), `rapid`. Guests may read it. |
| `get_history` | `kind`, `limit`, `offset` | Personal `rows` with record ID, names, side, outcome, reason, end time, rating delta, kind, counters, minutes and rated flag. Kinds are `pvp`, `assisted` and `challenge`. Omit kind for all. |
| `get_record` | `record_id`, optional `from_ply` | Both participants, settings, initial FEN, timestamps, counters, terminal clocks, result, rating changes, total `ply`, `from_ply` and up to 256 history entries. Each entry contains `uci`, `white_time` and `black_time` in ms. |
| `analyze_record` | `record_id`, `ply` | `job_id`, `record_id` and `ply`. Uses the saved prefix even after a server restart. Requires a standard starting position and a prefix of 0–2048 plies. |
| `retry_storage` | none | Allows a participant in the stalled head item to restart the ordered save queue after three failed attempts. |

Each ACK carries `type` and `success`. A failure adds an error code. Names and passwords follow the [DB contract](../database/README.md). Registered users can review only games they played. Page requests default to `limit=20` and `offset=0`. The wire limit is 1–99 and the offset range is 0–10,000,000. Each page returns `offset` and `more`. For a record, increment `from_ply` by the number of returned entries until the accumulated count reaches `ply`. Ply 0 is the initial position. A final clock can differ from the clock after the last move.

```json
{"type":"register","username":"PlayerA","password":"demo-only-123"}
{"type":"login","username":"playera","password":"demo-only-123"}
{"type":"get_session_state"}
{"type":"get_profile"}
{"type":"get_leaderboard","category":"blitz","offset":0,"limit":15}
{"type":"get_history","kind":"pvp","offset":0,"limit":15}
{"type":"get_record","record_id":1,"from_ply":0}
{"type":"analyze_record","record_id":1,"ply":0}
```

Wait for each response and substitute an accessible record ID. Use the original `cancel_post_game_analysis` request with the returned `job_id`. Saved analysis reuses `post_game_analysis_result`, with the permanent ID in its `gid` field for compatibility. Match the job ID and selected ply before displaying the result. Live analysis uses runtime gid. The existing `get_game_history` reads active runtime games only.

A registered login or a guest login returns a token. Use `resume` with `resume_token` after interruption and replace the token on success. Synchronize via `get_session_state` and obtain `get_game_history` for the active position. Do not automatically retransmit unconfirmed moves. If a game finished while disconnected, a registered player can retrieve a committed result from History. The server keeps live sessions and rooms in memory. Leave a room or end a game and cancel matchmaking before logout.

## Persistence flow

- SQLite opens `NETCHESS_DB` at startup. The default is `netchess.sqlite3` relative to the server's working directory. Use one server and one local file. A normal shutdown drains accepted work and reports unresolved saves. Active games are not checkpointed.
- `DbWorker` takes up to 128 outstanding jobs including completed callbacks. A Linux eventfd wakes the existing `select` loop. Only the worker runs queries after startup. Callbacks recheck the submitting connection and player. A pending request can return `request_pending`, capacity exhaustion returns `db_busy` and database exceptions return `storage_error`.
- On completion the server calculates Elo once in memory, makes an immutable record and publishes `game_finished` with `storage="pending"` when saving. It queues registered games in order. The idempotency key combines a random server-run identifier and the runtime gid. Both ratings, both game counters and all moves commit together.
- `game_storage` sends `gid` and `status` to currently connected registered participants. `saved` includes `record_id`. `retrying` and `failed` include an error. The worker retries twice, after one and two seconds. After a third failure the head stays queued to protect rating order. Fix the I/O problem and use **Retry pending save** from a participant's History. At 128 queued records the server gates new play requests with `storage_backlog`. A crash before a successful commit may lose queued work.
- Profiles use the event loop's current ratings. History, statistics and leaderboard show committed data. A new login cannot overwrite a fresher rating with an older database result. Retry notifications use the current pid for each permanent account.
- A completed game with at least one registered participant is saved. Only rated PvP between distinct accounts changes ratings. Guest-only games and aborted games are excluded. An accepted assisted hint/evaluation job increments its counter, including if later cancelled. Undo counts successful undo operations. Only the final effective line is stored. The room mode and settings are archived, while daily champion and streak state remain scoped to the live Arena room pending team decision O-02.

## Deployment limits

Use temporary credentials and a trusted classroom network. The inherited TCP transport is plaintext and binds the server to IPv4 interfaces. The client masks passwords and the database stores a salted derived value. TLS, durable pending-write recovery, password reset and restoring active rooms after a process restart are outside this version. Stockfish defaults to `/usr/games/stockfish`. Supply its full executable path in `NETCHESS_STOCKFISH` if needed.
