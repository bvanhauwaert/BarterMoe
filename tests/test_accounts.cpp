#include <cstdio>
#include <string>

#include "../server/auth.hpp"
#include "../server/db.hpp"

static int failures = 0;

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

    Database db(":memory:");
    const auto first = db.createUser("Alice", "key1");
    const auto second = db.createUser("bob", "key2");
    const auto third = db.createUser("carol", "key3");
    const auto fourth = db.createUser("dave", "key4");
    CHECK(first && second && third && fourth);
    CHECK(first->land == 10'000);
    CHECK(db.findByToken("key1")->land == 10'000);
    const std::vector<std::string> starting = {"forestry", "farm"};
    CHECK(first->factories == starting);
    CHECK(db.findByToken("key2")->factories == starting);
    CHECK(first->good == "wood");
    CHECK(second->good == "bread");
    CHECK(third->good == "iron");
    CHECK(fourth->good == "wood");

    CHECK(!db.createUser("ALICE", "key5"));
    CHECK(db.findByToken("key1") && db.findByToken("key1")->name == "Alice");
    CHECK(!db.findByToken("key5"));
    CHECK(!db.findByToken("' OR 1=1 --"));

    if (failures == 0) std::printf("account tests passed\n");
    return failures == 0 ? 0 : 1;
}
