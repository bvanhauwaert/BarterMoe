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
    world[2].factories["goldmine"] = 2;
    simulate(world, 5);
    CHECK(world[2].inventory.at("gold") == 10);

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

    // Barter.
    CHECK(parseAmount("12") == mpz_class(12));
    CHECK(parseAmount("007") == mpz_class(7));
    for (const char *bad : {"", "0", "-1", "+1", "1.5", "1e3", " 1", "abc"})
        CHECK(!parseAmount(bad));
    CHECK(!parseAmount(std::string(kMaxDigits + 1, '1')));
    {
        Database market(":memory:");
        const auto ann = market.createUser("ann", "a")->id;
        const auto ben = market.createUser("ben", "b")->id;
        market.addFactory(ann, "forestry");
        market.addFactory(ben, "farm");
        market.update([](World &world) { simulate(world, 100); });
        const auto held = [&](std::int64_t id, const char *good) {
            const auto inventory = market.findById(id)->inventory;
            const auto it = inventory.find(good);
            return it == inventory.end() ? std::string("0") : it->second;
        };
        std::int64_t seller = 0;

        CHECK(market.postOffer(ann, "wood", 101, "grain", 1) == Trade::NotEnough);
        CHECK(market.postOffer(ann, "wood", 10, "grain", 5) == Trade::Done);
        CHECK(held(ann, "wood") == "90");  // set aside

        const auto offer = market.offersBy(ann).at(0).id;
        CHECK(market.cancelOffer(ben, offer) == Trade::NoSuchOffer);
        CHECK(market.acceptOffer(ann, offer, seller) == Trade::OwnOffer);
        CHECK(market.acceptOffer(ben, offer, seller) == Trade::Done);
        CHECK(seller == ann);
        CHECK(held(ann, "wood") == "90" && held(ann, "grain") == "5");
        CHECK(held(ben, "wood") == "10" && held(ben, "grain") == "95");
        CHECK(market.acceptOffer(ben, offer, seller) == Trade::NoSuchOffer);

        // Too poor to pay: nothing moves.
        CHECK(market.postOffer(ann, "wood", 1, "grain", 1000) == Trade::Done);
        const auto dear = market.offersBy(ann).at(0).id;
        CHECK(dear != offer);
        CHECK(market.acceptOffer(ben, dear, seller) == Trade::NotEnough);
        CHECK(held(ben, "grain") == "95" && held(ben, "wood") == "10");
        CHECK(market.cancelOffer(ann, dear) == Trade::Done);
        CHECK(held(ann, "wood") == "90");

        // Best price first, then oldest, compared exactly.
        CHECK(market.postOffer(ann, "wood", 2, "grain", 2) == Trade::Done);  // 1.0
        CHECK(market.postOffer(ann, "wood", 3, "grain", 2) == Trade::Done);  // 1.5
        CHECK(market.postOffer(ann, "wood", 1, "grain", 3) == Trade::Done);  // 0.33
        CHECK(market.postOffer(ann, "wood", 4, "grain", 4) == Trade::Done);  // 1.0
        const auto best = market.offersFor("wood", "grain");
        CHECK(best.size() == 4);
        CHECK(best[0].give == 3 && best[1].give == 2 && best[2].give == 4 && best[3].give == 1);
        CHECK(market.offersFor("grain", "wood").empty());

        for (int i = 4; i < kMaxOpenOffers; ++i)
            CHECK(market.postOffer(ann, "wood", 1, "grain", 1) == Trade::Done);
        CHECK(market.postOffer(ann, "wood", 1, "grain", 1) == Trade::TooManyOffers);
    }

    // Matching offers trade by themselves.
    {
        Database market(":memory:");
        const auto ann = market.createUser("ann", "a")->id;
        const auto ben = market.createUser("ben", "b")->id;
        const auto cat = market.createUser("cat", "c")->id;
        market.addFactory(ann, "forestry");
        market.addFactory(ben, "farm");
        market.addFactory(cat, "farm");
        market.update([](World &world) { simulate(world, 100); });
        const auto held = [&](std::int64_t id, const char *good) {
            const auto inventory = market.findById(id)->inventory;
            const auto it = inventory.find(good);
            return it == inventory.end() ? std::string("0") : it->second;
        };
        Matched got;

        // Ben asks too much for Ann's price: both offers stay.
        CHECK(market.postOffer(ann, "wood", 10, "grain", 20) == Trade::Done);
        CHECK(market.postOffer(ben, "grain", 10, "wood", 10, &got) == Trade::Done);
        CHECK(got.total.paid == 0 && market.offersBy(ben).size() == 1);
        CHECK(market.cancelOffer(ben, market.offersBy(ben)[0].id) == Trade::Done);

        // Part of Ann's offer is bought, at her price of 2 grain per wood.
        CHECK(market.postOffer(ben, "grain", 7, "wood", 3, &got) == Trade::Done);
        CHECK(got.total.paid == 6 && got.total.received == 3);
        CHECK(got.sellers == std::set<std::int64_t>{ann});
        CHECK(held(ben, "wood") == "3" && held(ann, "grain") == "6");
        CHECK(market.offersBy(ann)[0].give == 7 && market.offersBy(ann)[0].want == 14);
        // The grain that could not buy a whole wood waits, at Ben's price.
        CHECK(market.offersBy(ben)[0].give == 1 && market.offersBy(ben)[0].want == 1);
        CHECK(held(ben, "grain") == "93");

        // The cheapest offer is used first, and a better price goes to the buyer.
        CHECK(market.postOffer(cat, "grain", 30, "wood", 40) == Trade::Done);  // no match
        CHECK(market.postOffer(cat, "grain", 30, "wood", 10, &got) == Trade::Done);
        CHECK(got.total.paid == 14 && got.total.received == 7);
        CHECK(market.offersBy(ann).empty());
        CHECK(held(cat, "wood") == "7" && held(ann, "grain") == "20");

        // Nobody trades with themselves.
        CHECK(market.postOffer(ann, "wood", 5, "grain", 1, &got) == Trade::Done);
        const auto before = market.offersBy(ann).size();
        CHECK(market.postOffer(ann, "grain", 5, "wood", 1, &got) == Trade::Done);
        CHECK(market.offersBy(ann).size() == before + 1);

        // Nothing is created or lost: 100 of each was made per factory.
        for (const char *good : {"wood", "grain"}) {
            mpz_class total = 0;
            for (const auto id : {ann, ben, cat}) {
                total += mpz_class(held(id, good));
                for (const Offer &offer : market.offersBy(id))
                    if (offer.giveGood == good) total += offer.give;
            }
            CHECK(total == (std::string(good) == "wood" ? 100 : 200));
        }
    }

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
