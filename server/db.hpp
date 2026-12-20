#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "game.hpp"

struct sqlite3;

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
    std::optional<User> findById(std::int64_t userId);
    void addFactory(std::int64_t userId, std::string_view kind);

    // Lets "change" alter every player's inventory, and saves what it altered.
    // All of it is saved, or none of it.
    void update(const std::function<void(World &)> &change);

private:
    void exec(const char *sql);
    bool nameTaken(std::string_view name);

    sqlite3 *db_ = nullptr;
};
