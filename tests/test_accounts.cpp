#include <sqlite3.h>

#include <cstdio>
#include <string>

#include "../server/auth.hpp"
#include "../server/db.hpp"

static int failures = 0;

static void oneSecond(World &world) { simulate(world, 1); }

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            ++failures;                                                         \
        }                                                                       \
    } while (false)

int main() {
    CHECK(initAuth());

    CHECK(validUsername("bart_1"));
    CHECK(!validUsername("ab"));
    CHECK(!validUsername("has space"));
    CHECK(!validUsername(std::string(21, 'a')));

    const std::string token = newToken();
    CHECK(token.size() == 64);
    CHECK(token != newToken());
    CHECK(tokenKey(token) != token);
    CHECK(tokenKey(token) == tokenKey(token));

    // The rules on their own, without a database.
    World world;
    world[1].factories["forestry"] = 3;
    world[2];
    simulate(world, 5);
    CHECK(world[1].inventory.at("wood") == 15);
    CHECK(!world[1].inventory.count("grain"));
    CHECK(world[2].inventory.empty());

    Database db(":memory:");
    const auto first = db.createUser("Alice", "key1");
    const auto second = db.createUser("bob", "key2");
    CHECK(first && second);
    CHECK(first->land == 10'000);
    CHECK(db.findByToken("key1")->land == 10'000);
    CHECK(first->factories.empty());
    CHECK(first->inventory.empty());
    db.addFactory(first->id, "forestry");
    db.addFactory(second->id, "farm");
    db.addFactory(second->id, "farm");

    // Every player advances, by one of each factory's good per second.
    db.update(oneSecond);
    db.update(oneSecond);
    db.update([](World &world) { simulate(world, 5); });
    CHECK(db.findById(first->id)->inventory.at("wood") == "7");
    CHECK(!db.findById(first->id)->inventory.count("grain"));
    CHECK(db.findById(second->id)->inventory.at("grain") == "14");

    CHECK(!db.createUser("ALICE", "key5"));
    CHECK(db.findByToken("key1") && db.findByToken("key1")->name == "Alice");
    CHECK(!db.findByToken("key5"));
    CHECK(!db.findByToken("' OR 1=1 --"));

    // A database from before factories, with a single good per player, still opens.
    const char *path = "/tmp/bartermoe-test-old.db";
    std::remove(path);
    sqlite3 *old = nullptr;
    CHECK(sqlite3_open(path, &old) == SQLITE_OK);
    CHECK(sqlite3_exec(old,
                       "CREATE TABLE users (id INTEGER PRIMARY KEY,"
                       " name TEXT NOT NULL UNIQUE COLLATE NOCASE,"
                       " token_key TEXT NOT NULL UNIQUE, good TEXT NOT NULL,"
                       " land INTEGER NOT NULL);"
                       "INSERT INTO users VALUES (1, 'old_player', 'oldkey', 'iron', 10000);",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    {
        Database upgraded(path);
        CHECK(upgraded.findByToken("oldkey") &&
              upgraded.findByToken("oldkey")->name == "old_player");
        CHECK(upgraded.createUser("new_player", "newkey"));

        // Amounts far beyond 64 bits come back exactly.
        const std::string huge = "123456789012345678901234567890";
        const std::string insert = "INSERT INTO inventory VALUES (1, 'wood', '" + huge + "')";
        CHECK(sqlite3_exec(old, insert.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
        CHECK(upgraded.findByToken("oldkey")->inventory.at("wood") == huge);

        // Adding to a huge amount stays exact.
        CHECK(sqlite3_exec(old, "INSERT INTO factories (user_id, kind) VALUES (1, 'forestry')",
                           nullptr, nullptr, nullptr) == SQLITE_OK);
        upgraded.update([](World &world) { simulate(world, 11); });
        CHECK(upgraded.findById(1)->inventory.at("wood") == "123456789012345678901234567901");
    }
    sqlite3_close(old);
    std::remove(path);

    if (failures == 0) std::printf("account tests passed\n");
    return failures == 0 ? 0 : 1;
}
