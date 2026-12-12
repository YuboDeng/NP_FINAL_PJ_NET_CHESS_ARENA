# NetChess SQLite module

This folder builds on its own with C++17, SQLite 3 and OpenSSL libcrypto. The production adapter in the full tree is in `server/src/persistence.cpp` and `server/src/db_worker.cpp`. The client never opens an account database.

```sh
sudo apt update
sudo apt install build-essential libsqlite3-dev libssl-dev
# Run from this directory
make test
```

The test creates a unique temporary file, closes and reopens it, then removes it. Its populated v1 migration fixture uses DROP COLUMN when SQLite is at least 3.35. The production migration uses ADD COLUMN. Build the library into a server with `-Idatabase/include database/src/database.cpp -lsqlite3 -lcrypto` and place libraries after objects.

## Public C++ API

Include `database.hpp` and use `netchess::db`. Construct `Database store(path)` once. After initialization give one worker exclusive access to this synchronous, noncopyable connection. The worker may block on file I/O, password derivation or a two-second SQLite busy timeout. Dispatch its results back to the event loop.

| Operation | Result and contract |
| --- | --- |
| `register_user(name, password)` | Optional permanent ID. Invalid input or duplicate key returns no value. The account and three ratings are created atomically. |
| `authenticate(name, password)` | Optional Profile. Invalid input, an unknown account and an incorrect password all return no value. |
| `profile(uid)` | Optional Profile with original display name and ratings in Bullet, Blitz, Rapid order. |
| `save_game(game)` | Returns a permanent record ID. Retry the same immutable payload and key to receive the original ID. |
| `game(uid, id)` | Optional GameRecord. Nonparticipants and missing records both return no value. |
| `history(uid, limit, offset, kind)` | Recent summaries ordered by end time and then ID, both descending. Empty kind means all. A delta of zero is possible in a rated draw. |
| `statistics(uid)` | Wins, draws and losses grouped by populated game kind. |
| `leaderboard(category, limit, offset)` | Profiles ordered by selected rating descending and then uid ascending, including new accounts. |
| `category_for(minutes)` | 1 → Bullet, 3 or 5 → Blitz, 10 → Rapid. Other values have no category. |

The C++ page size is 1–100 with nonnegative offset. Errors such as stale versions, conflicting duplicate keys, invalid settlement payloads, schema errors or I/O failures throw `netchess::db::Error`. The server chooses the uid from the authenticated session. Never accept a caller-supplied uid as authorization.

## Authentication and storage

- Names use 3–20 ASCII letters, digits or underscores. `username_key` stores the lowercase form for uniqueness. Passwords use 8–256 bytes. Each account has a 16-byte random salt, 600,000 PBKDF2-HMAC-SHA256 iterations and a 32-byte derived value. Verification uses OpenSSL's constant-time comparison. Session tokens and plaintext passwords are absent from the schema.
- Version 1 contains `users`, `ratings`, `games`, `plies` and `game_rating_updates`. Version 2 adds room mode, room name, privacy and difficulty. The constructor checks `PRAGMA user_version`, migrates old files in a transaction, and rejects newer versions. File-backed databases use WAL, full synchronization and foreign keys. Back up a stopped server's file before upgrading it.
- Use a single authoritative server process per file. The database path belongs to the server. Guests and AI use a missing participant uid. Store a finished game only with at least one registered participant. The server owns rule validation and supplies legal moves. The database checks UCI syntax, times, participants and other record invariants.
- Game kinds are `pvp`, `challenge` and `assisted`. An empty room mode represents a direct match or training. The final effective move list, both clocks after each ply, terminal clocks, initial FEN, result and reason, timestamps and counters are saved. Unlimited training uses zero minutes. Difficulty is 0–20 or -1 when unspecified. Only assisted games can have nonzero assistance counters.

## Memory-first Elo

The team rating manager is the source of the formula. For each color it computes `E = 1 / (1 + 10^((opponent - rating) / 400))` and rounds `max(100, rating + K × (S - E))` to the nearest integer. S is 1, 0.5 or 0. K is 40 for the first 30 rated games of that category, then 16 at rating 2400 or above and 32 otherwise. Scores start at 1200. Both colors use the pre-game ratings.

For a rated PvP game supply two updates containing the permanent uid, prior version, new rating, prior rating and new rated game count. The last two fields are optional cross-checks when nonzero. A first win between two new accounts would use the following updates.

```cpp
game.rating_updates = {
    {white_uid, 0, 1220, 1200, 1},
    {black_uid, 0, 1180, 1200, 1}
};
auto permanent_id = store.save_game(game);
```

Use a stable, unique `idempotency_key` for each game. A length-delimited payload digest covers the record and normalized settlement operations. The optional cross-checks are derived fields. Inside one immediate transaction the module checks the key before writing, inserts the game and ordered plies, compares both old versions, writes the audit rows and increments counts and versions. Failure rolls the entire transaction back. Preserve submission order when retrying. An unrated game carries an empty update vector.

The server adapter keeps pending items in memory. A committed row survives restart. A process crash before commit can lose an unsaved item. Keep the server running if it reports stalled saves and clear the storage problem before retrying.
