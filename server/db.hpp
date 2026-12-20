#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;

inline constexpr const char *kGoods[] = {"wood", "bread", "iron"};

// Land is in square metres. New players get one hectare.
inline constexpr std::int64_t kStartingLand = 10'000;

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

struct User {
    std::int64_t id = 0;
    std::string name;
    std::string good;
    std::int64_t land = 0;
    std::vector<std::string> factories;  // one kind per factory, oldest first
};

// All access to the database. Use from one thread only.
// Methods throw std::runtime_error if SQLite fails.
class Database {
public:
    explicit Database(const std::string &path);
    ~Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    // Gives the new player the good that the fewest players produce.
    // Returns nothing if the name is taken (ignoring case).
    std::optional<User> createUser(std::string_view name, std::string_view tokenKey);
    // Looks a player up by what tokenKey() made of their token.
    std::optional<User> findByToken(std::string_view tokenKey);

private:
    void exec(const char *sql);
    bool nameTaken(std::string_view name);

    sqlite3 *db_ = nullptr;
};
