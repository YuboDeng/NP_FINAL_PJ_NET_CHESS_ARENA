# NetChess reference database (prototype)

Independent C++17 synchronous API. No Server file is changed. Link src/database.cpp
with SQLite3 and OpenSSL libcrypto in the future DB worker; never invoke password
hashing or disk operations from the networking event loop.

## Build

On Linux/WSL: sudo apt install build-essential libsqlite3-dev libssl-dev
Then run make -C database test. Tests use a temporary DB and deliberately fake
test passwords, not production credentials.

## Contract

- register_user: ASCII 3–20 letters/digits/underscore; case-insensitive unique
  key; original spelling retained. Passwords 8–256 bytes; unique 128-bit random
  salt, PBKDF2-HMAC-SHA256 (600,000 iterations), constant-time comparison.
  Return nullopt for invalid/duplicate registration or invalid authentication.
- profile/authenticate: permanent signed 64-bit positive user ID, three rating
  records initially 1200 and zero games/version. Runtime pid/gid are NOT DB IDs.
- save_game: server supplies trusted validated completed record with a unique
  idempotency key (not runtime gid alone), participant user IDs, initial FEN,
  UCI plies, per-ply/final clocks, Unix timestamps, result, mode and assistance
  counts. At least one participant must be registered. Aborted excluded.
- Rating Manager remains authoritative. For rated PvP, provide both participants'
  exact memory-first new rating and expected previous DB version. The DB does
  not recompute Elo; both updates, game and all plies commit in one transaction.
  Retries of the same semantic record return the original permanent game ID.
  Conflicting keys/versions fail and roll back. Training/casual never update Elo.
- history/game enforce participant access using the already authenticated user ID
  supplied by the future Application. Leaderboard returns public profiles and
  rating records only. Pagination max 100, stable ordering for unchanged data.
- Business errors return optional where indicated; storage failures throw db::Error.
  Do not expose exception internals to clients. One DB worker owns a connection.
  Preserve pending records on failure; durable retry queue belongs to the future
  Server integration, not this API.

## Deliberate limitations

No registered login/DB network API exists on current Server. No separate DB
network service or credentials sent by the client. No TLS, migrations beyond
schema v1, password change/recovery, account lockout/rate limit, full PGN
validation, or durable server crash recovery. Application must enforce those
policies, validate chess, generate keys and coordinate versions. A local DB file
must be private and backed up securely; WAL files are also sensitive. Never
commit a real DB. Use a restrictive umask and private storage directory.

Prototype tests are supplied; do not infer that they have been executed against
the author's local Server. Review against teammate API before adoption.
