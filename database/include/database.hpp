#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

struct sqlite3;

namespace netchess::db {
using Id = std::int64_t;
enum class Category : int { Bullet = 0, Blitz = 1, Rapid = 2 };
struct Rating {
    int value = 1200;
    std::int64_t games = 0;
    std::int64_t version = 0;
};
struct Profile {
    Id id = 0;
    std::string username;
    std::array<Rating, 3> ratings{};
};
struct Participant {
    std::optional<Id> user;
    std::string name;
};
struct Ply {
    std::string uci;
    std::int64_t white_ms = 0;
    std::int64_t black_ms = 0;
};
struct RatingUpdate {
    Id user = 0;
    std::int64_t expected_version = 0;
    int new_rating = 1200;
    int old_rating = 0;         // 0 if unspecified. Filled on reads.
    std::int64_t new_games = 0; // optional cross-check, version + 1
};
struct GameRecord {
    std::string idempotency_key;
    Participant white, black;
    std::string kind = "pvp"; // pvp, challenge, assisted
    bool rated = false;
    int minutes = 10;
    std::string initial_fen;
    std::string outcome, reason;
    std::int64_t started_unix_ms = 0, ended_unix_ms = 0;
    std::int64_t white_ms = 0, black_ms = 0;
    int undos = 0, hints = 0, evaluations = 0;
    std::string room_mode, room_name; // empty for direct matches and training
    bool private_room = false;
    int difficulty = -1; // -1 for PvP or legacy training data
    std::vector<Ply> moves;
    std::vector<RatingUpdate> rating_updates; // exact memory-first updates
};
struct HistoryItem {
    Id id = 0;
    std::string kind, outcome, reason, white_name, black_name;
    std::int64_t ended_unix_ms = 0;
    bool rated = false, as_white = false;
    int minutes = 0, delta = 0, undos = 0, hints = 0, evaluations = 0;
};
struct Statistics {
    std::string kind;
    int wins = 0, draws = 0, losses = 0;
};
class Error : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};
class Database {
    sqlite3 *db_ = nullptr;

  public:
    // One connection owned by one DB worker thread; not thread-safe.
    explicit Database(const std::string &filename);
    ~Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    std::optional<Id> register_user(const std::string &name, const std::string &password);
    std::optional<Profile> authenticate(const std::string &name, const std::string &password);
    std::optional<Profile> profile(Id user);
    // Returns permanent ID; exact retries return existing ID, conflicting retries throw.
    Id save_game(const GameRecord &game);
    // These methods enforce participant-only history access.
    std::vector<HistoryItem> history(Id user, int limit = 50, int offset = 0, const std::string &kind = "");
    std::vector<Statistics> statistics(Id user);
    std::optional<GameRecord> game(Id user, Id game_id);
    std::vector<Profile> leaderboard(Category category, int limit = 50, int offset = 0);
};
std::optional<Category> category_for(int minutes);
} // namespace netchess::db
