#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;

// Every good in the game, in the order the inventory lists them.
inline constexpr const char *kGoods[] = {"wood", "grain"};

struct FactoryType {
    const char *kind;  // as stored in the database
    const char *name;
    const char *produces;
};

inline constexpr FactoryType kFactoryTypes[] = {
    {"forestry", "Forestry", "wood"},
    {"farm", "Farm", "grain"},
};

// What a new player gets.
inline constexpr const char *kStartingFactories[] = {"forestry", "farm"};

// Land is in square metres. New players get one hectare.
inline constexpr std::int64_t kStartingLand = 10'000;

struct User {
    std::int64_t id = 0;
    std::string name;
    std::int64_t land = 0;
    std::vector<std::string> factories;  // one kind per factory, oldest first
    // Amount per good, as a decimal integer of any size. A good that is not
    // listed here is one the player has none of.
    std::map<std::string, std::string> inventory;
};

// All access to the database. Use from one thread only.
// Methods throw std::runtime_error if SQLite fails.
class Database {
public:
    explicit Database(const std::string &path);
    ~Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    // Returns nothing if the name is taken (ignoring case).
    std::optional<User> createUser(std::string_view name, std::string_view tokenKey);
    // Looks a player up by what tokenKey() made of their token.
    std::optional<User> findByToken(std::string_view tokenKey);

private:
    void exec(const char *sql);
    bool nameTaken(std::string_view name);

    sqlite3 *db_ = nullptr;
};
