#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "../server/auth.hpp"
#include "../server/backup.hpp"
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
    for (int i = 0; i < 3; ++i) world[1].factories.push_back({i, "forestry"});
    world[2];
    simulate(world, 5);
    CHECK(world[1].inventory.at("wood") == 30);
    CHECK(!world[1].inventory.count("grain"));
    CHECK(world[2].inventory.empty());
    for (int i = 3; i < 5; ++i) world[2].factories.push_back({i, "goldmine"});
    simulate(world, 5);
    CHECK(world[2].inventory.at("gold") == 20);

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
    CHECK(db.findById(first->id)->inventory.at("wood") == "14");
    CHECK(!db.findById(first->id)->inventory.count("grain"));
    CHECK(db.findById(second->id)->inventory.at("grain") == "28");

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
        market.update([](World &world) { simulate(world, 50); });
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

        // With too little for all of it, the accepter takes what they can pay for.
        CHECK(acceptWith(10, 5, 100).received == 10 && acceptWith(10, 5, 100).paid == 5);
        CHECK(acceptWith(100, 99, 50).received == 50 && acceptWith(100, 99, 50).paid == 50);
        CHECK(acceptWith(3, 10, 9).received == 2 && acceptWith(3, 10, 9).paid == 7);
        CHECK(acceptWith(100, 1, 0).received == 0);
        CHECK(market.postOffer(ann, "wood", 40, "grain", 190) == Trade::Done);
        const auto big = market.offersBy(ann).at(0).id;
        Fill filled;
        CHECK(market.acceptOffer(ben, big, seller, &filled) == Trade::Done);
        CHECK(filled.paid == 95 && filled.received == 20);
        CHECK(held(ben, "grain") == "0" && held(ben, "wood") == "30");
        CHECK(held(ann, "grain") == "100" && held(ann, "wood") == "50");
        CHECK(market.offersBy(ann).at(0).give == 20 && market.offersBy(ann).at(0).want == 95);
        CHECK(market.cancelOffer(ann, big) == Trade::Done);
        // Back to where the next checks start.
        market.update([&](World &world) {
            world[ann].inventory["wood"] = 90;
            world[ann].inventory["grain"] = 5;
            world[ben].inventory["wood"] = 10;
            world[ben].inventory["grain"] = 95;
        });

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
        market.update([](World &world) { simulate(world, 50); });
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

    // Upgrading factories.
    {
        // Half as much again per level, and what is left over is lost.
        CHECK(production(1, 1) == 2 && production(2, 1) == 3 && production(3, 1) == 4);
        CHECK(production(2, 5) == 15);

        Database works(":memory:");
        const auto id = works.createUser("uma", "u")->id;
        const auto other = works.createUser("vic", "v")->id;
        works.addFactory(id, "goldmine");
        const auto mine = works.findById(id)->factories[0].id;
        // A gold mine takes planks and stone.
        const auto give = [&](int planks, int stone) {
            works.update([&](World &world) {
                world[id].inventory["planks"] = planks;
                world[id].inventory["stone"] = stone;
                world[id].inventory["wood"] = 7;
            });
        };
        const auto held = [&](const char *good) { return works.findById(id)->inventory.at(good); };

        give(100, 99);  // not enough stone, so no planks are taken either
        CHECK(works.upgradeFactory(id, mine) == Upgrade::NotEnough);
        CHECK(held("planks") == "100" && held("stone") == "99");
        give(150, 100);
        CHECK(works.upgradeFactory(other, mine) == Upgrade::NoSuchFactory);
        CHECK(works.upgradeFactory(id, mine) == Upgrade::Done);
        CHECK(held("planks") == "50" && held("stone") == "0" && held("wood") == "7");
        CHECK(works.findById(id)->factories[0].level == 2);

        give(5000, 4999);  // the gold mine's next level takes 50 times more
        CHECK(works.upgradeFactory(id, mine) == Upgrade::NotEnough);
        give(5000, 5000);
        CHECK(works.upgradeFactory(id, mine) == Upgrade::Done);
        works.update([](World &world) { simulate(world, 10); });
        CHECK(held("gold") == "45");  // 4.5 a second

        // Every factory asks for goods that exist, and never for gold.
        for (const FactoryType &type : kFactoryTypes) {
            CHECK(isGood(type.produces) && type.upgradeGoods[0]);
            for (const char *good : type.upgradeGoods)
                CHECK(!good || (isGood(good) && std::string(good) != "gold"));
            CHECK(isGood(type.laterGood) && std::string(type.laterGood) != "gold");
        }

        // The sawmill works like the bakery, on wood.
        World yard;
        yard[1].factories = {{1, "sawmill"}};
        yard[1].inventory["wood"] = 5;
        simulate(yard, 1);
        CHECK(yard[1].inventory.at("planks") == 2 && yard[1].inventory.at("wood") == 1);

        CHECK(upgradeCost(*findFactoryType("farm"), 4) == 800);
        CHECK(upgradeGoodsAt(*findFactoryType("farm"), 3).size() == 2);
        CHECK(upgradeGoodsAt(*findFactoryType("farm"), 4).back() == "tools");
        CHECK(upgradeGoodsAt(*findFactoryType("oremine"), 4).size() == 4);
    }

    // A bakery turns two grain into one bread.
    {
        World kitchen;
        kitchen[1].factories.push_back({1, "bakery"});
        simulate(kitchen, 10);
        CHECK(kitchen[1].inventory.empty());  // no grain, no bread

        kitchen[1].inventory["grain"] = 7;
        simulate(kitchen, 1);
        CHECK(kitchen[1].inventory.at("grain") == 3 && kitchen[1].inventory.at("bread") == 2);
        simulate(kitchen, 10);  // only enough for one more
        CHECK(kitchen[1].inventory.at("grain") == 1 && kitchen[1].inventory.at("bread") == 3);

        // A higher level uses and makes more: 4 bread from 8 grain at level 3.
        kitchen[1].factories[0].level = 3;
        kitchen[1].inventory["grain"] = 10;
        simulate(kitchen, 1);
        CHECK(kitchen[1].inventory.at("grain") == 2 && kitchen[1].inventory.at("bread") == 7);

        // A farm's grain can be baked in the same tick.
        kitchen[2].factories = {{2, "bakery"}, {3, "farm"}, {4, "farm"}};
        simulate(kitchen, 1);
        CHECK(kitchen[2].inventory.at("bread") == 2 && kitchen[2].inventory.at("grain") == 0);
    }

    // Closing a factory.
    {
        Database town(":memory:");
        const auto id = town.createUser("bea", "b")->id;
        town.addFactory(id, "bakery");
        CHECK(town.findById(id)->inventory.empty());
        const auto first = town.findById(id)->factories[0].id;
        CHECK(!town.closeFactory(id + 1, first));  // not theirs
        CHECK(town.closeFactory(id, first));
        CHECK(!town.closeFactory(id, first));
        CHECK(town.findById(id)->factories.empty());
    }

    // A smelter needs both ore and wood, and the scarcer one sets the limit.
    {
        World forge;
        forge[1].factories = {{1, "smelter"}};
        forge[1].inventory["ore"] = 10;
        simulate(forge, 1);
        CHECK(forge[1].inventory.at("ore") == 10 && !forge[1].inventory.count("steel"));

        forge[1].inventory["wood"] = 4;  // enough for one steel
        simulate(forge, 1);
        CHECK(forge[1].inventory.at("steel") == 1);
        CHECK(forge[1].inventory.at("ore") == 8 && forge[1].inventory.at("wood") == 1);

        CHECK(upgradeCost(*findFactoryType("oremine"), 3) == 900);
        CHECK(upgradeCost(*findFactoryType("smelter"), 3) == 1600);
    }

    // Clay and wood make bricks; steel and planks make tools.
    {
        World works;
        works[1].factories = {{1, "kiln"}, {2, "workshop"}};
        works[1].inventory = {{"clay", 5}, {"wood", 5}, {"steel", 5}, {"planks", 5}};
        simulate(works, 1);
        CHECK(works[1].inventory.at("bricks") == 2 && works[1].inventory.at("tools") == 2);
        CHECK(works[1].inventory.at("clay") == 1 && works[1].inventory.at("wood") == 3);
        CHECK(works[1].inventory.at("steel") == 3 && works[1].inventory.at("planks") == 1);
    }

    // A worker adds half, takes no more ingredients, and eats bread.
    {
        World shop;
        shop[1].factories = {{1, "sawmill", 1, true}};
        shop[1].inventory = {{"wood", 20}};
        simulate(shop, 1);  // no bread, no extra
        CHECK(shop[1].inventory.at("planks") == 2 && shop[1].inventory.at("wood") == 16);
        shop[1].inventory["bread"] = 1;
        simulate(shop, 1);
        CHECK(shop[1].inventory.at("planks") == 5 && shop[1].inventory.at("wood") == 12);
        CHECK(shop[1].inventory.at("bread") == 0);
        shop[1].inventory = {{"bread", 5}};  // nothing to work on, nothing eaten
        simulate(shop, 1);
        CHECK(shop[1].inventory.at("bread") == 5);

        Database firm(":memory:");
        const auto id = firm.createUser("cat", "c")->id;
        firm.addFactory(id, "farm");
        const auto farm = firm.findById(id)->factories[0].id;
        CHECK(!firm.findById(id)->factories[0].worker);
        CHECK(!firm.setWorker(id + 1, farm, true));
        CHECK(firm.setWorker(id, farm, true) && firm.findById(id)->factories[0].worker);
        firm.update([&](World &world) { world[id].inventory["bread"] = 1; simulate(world, 1); });
        CHECK(firm.findById(id)->inventory.at("grain") == "3");
    }

    // Workers eat bread or meat, whichever there is more of; bakers eat meat and
    // butchers bread.
    {
        World town;
        town[1].factories = {{1, "farm", 1, true}};
        town[1].inventory = {{"bread", 2}, {"meat", 5}};
        simulate(town, 1);
        CHECK(town[1].inventory.at("meat") == 4 && town[1].inventory.at("bread") == 2);

        town[1].factories = {{1, "bakery", 1, true}};
        town[1].inventory = {{"grain", 4}, {"bread", 9}};
        simulate(town, 1);  // no meat, so no help
        CHECK(town[1].inventory.at("bread") == 11);
        town[1].inventory = {{"grain", 4}, {"meat", 1}};
        simulate(town, 1);
        CHECK(town[1].inventory.at("bread") == 3 && town[1].inventory.at("meat") == 0);

        town[1].factories = {{1, "butcher", 1, true}};
        town[1].inventory = {{"cows", 4}, {"bread", 1}, {"meat", 9}};
        simulate(town, 1);
        CHECK(town[1].inventory.at("meat") == 12 && town[1].inventory.at("cows") == 0);
        CHECK(town[1].inventory.at("bread") == 0);
    }

    // Backups: complete copies, and only the newest are kept.
    {
        namespace fs = std::filesystem;
        const fs::path dir = "/tmp/bartermoe-test-backups";
        fs::remove_all(dir);
        fs::create_directories(dir);
        for (const char *name : {"bartermoe-20000101-000000.db", "bartermoe-20000102-000000.db",
                                 "notes.txt"})
            std::ofstream(dir / name) << "old";

        Database live(":memory:");
        const auto id = live.createUser("bo", "k")->id;
        live.addFactory(id, "farm");
        live.update([](World &world) { simulate(world, 3); });
        takeBackup(live, dir, 2);

        CHECK(!fs::exists(dir / "bartermoe-20000101-000000.db"));
        CHECK(fs::exists(dir / "bartermoe-20000102-000000.db"));
        CHECK(fs::exists(dir / "notes.txt") && !fs::exists(dir / "backup.tmp"));

        fs::path newest;
        for (const auto &entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() == ".db" && entry.path() > newest) newest = entry.path();
        }
        Database restored(newest.string());
        CHECK(restored.findByToken("k") && restored.findByToken("k")->inventory.at("grain") == "6");
        fs::remove_all(dir);
    }

    // Offers are remembered between requests, until any of them changes.
    {
        Database fair(":memory:");
        const auto ann = fair.createUser("ann", "a")->id;
        const auto ben = fair.createUser("ben", "b")->id;
        fair.update([&](World &world) {
            world[ann].inventory["wood"] = 10;
            world[ben].inventory["grain"] = 10;
        });
        auto seen = fair.marketVersion();
        const auto changed = [&] {
            const bool result = fair.marketVersion() > seen;
            seen = fair.marketVersion();
            return result;
        };
        CHECK(fair.offersFor("wood", "grain").empty() && !changed());
        CHECK(fair.postOffer(ann, "wood", 4, "grain", 4) == Trade::Done && changed());
        CHECK(fair.offersFor("wood", "grain").size() == 1);
        std::int64_t seller = 0;
        CHECK(fair.acceptOffer(ben, 99, seller) == Trade::NoSuchOffer);
        CHECK(!changed());  // nothing happened
        CHECK(fair.postOffer(ben, "grain", 2, "wood", 2) == Trade::Done && changed());
        CHECK(fair.offersFor("wood", "grain")[0].give == 2);  // partly taken
        CHECK(fair.cancelOffer(ann, fair.offersBy(ann)[0].id) == Trade::Done && changed());
        CHECK(fair.offersFor("wood", "grain").empty());
    }

    // The land auction.
    {
        // More land is never had for less than smaller groups bid, now or last time.
        CHECK(bidFloor({{1, 80}, {2, 150}}, {}, 1) == 100);
        CHECK(bidFloor({{1, 80}}, {}, 2) == 100);  // a low bid below changes nothing
        CHECK(bidFloor({{1, 80}, {2, 150}}, {}, 3) == 150);
        CHECK(bidFloor({{1, 80}}, {{2, 200}}, 3) == 200);  // group 2 was quiet

        Database land(":memory:");
        const auto ann = land.createUser("ann", "a")->id;
        const auto ben = land.createUser("ben", "b")->id;
        const auto cat = land.createUser("cat", "c")->id;
        land.update([&](World &world) {
            for (const auto id : {ann, ben, cat}) world[id].inventory["gold"] = 1000;
        });
        const auto gold = [&](std::int64_t id) { return land.findById(id)->inventory.at("gold"); };
        // Runs one whole round of 5 ticks.
        const auto round = [&] {
            std::vector<std::int64_t> winners;
            for (int i = 0; i < 5; ++i) {
                for (const auto id : land.advanceAuction(5)) winners.push_back(id);
            }
            return winners;
        };
        mpz_class least;

        CHECK(land.placeBid(ann, 2000, least) == BidResult::NotEnough);
        CHECK(land.placeBid(ann, 99, least) == BidResult::TooLow && least == 100);
        CHECK(land.placeBid(ann, 100, least) == BidResult::Done && gold(ann) == "900");
        CHECK(land.placeBid(ben, 100, least) == BidResult::TooLow && least == 101);
        CHECK(land.placeBid(ben, 150, least) == BidResult::Done);
        CHECK(land.placeBid(ann, 200, least) == BidResult::Done);  // only the raise is taken
        CHECK(gold(ann) == "800" && gold(ben) == "850");
        CHECK(round() == std::vector<std::int64_t>{ann});
        CHECK(land.findById(ann)->land == 20'000 && land.findById(ben)->land == 10'000);
        CHECK(gold(ann) == "800" && gold(ben) == "1000");  // the loser gets it back
        CHECK(land.auction(5).coffers == 200 && land.auction(5).bids.empty());

        // Ann, now with 2 ha, must match what 1 ha bid last round, though it is quiet.
        CHECK(land.placeBid(ann, 199, least) == BidResult::TooLow && least == 200);
        CHECK(land.placeBid(ann, 200, least) == BidResult::Done);
        // A smaller player bids more, so Ann's bid no longer wins.
        CHECK(land.placeBid(ben, 300, least) == BidResult::Done);
        CHECK(round() == std::vector<std::int64_t>{ben});
        // The tenth tick has also paid each of the three 1 gold by now.
        CHECK(gold(ann) == "801" && land.findById(ann)->land == 20'000);
        CHECK(land.auction(5).coffers == 497);

        // The state pays everyone 1 gold every 10 ticks, while it can pay all.
        const mpz_class before = land.auction(5).coffers;
        const mpz_class cats = mpz_class(gold(cat));
        for (int i = 0; i < 10; ++i) land.advanceAuction(1000);
        CHECK(mpz_class(gold(cat)) == cats + 1 && land.auction(5).coffers == before - 3);
        for (int i = 0; i < 3000; ++i) land.advanceAuction(100000);
        CHECK(land.auction(5).coffers < 3);
        // Nothing was made or lost on the way.
        mpz_class total = land.auction(5).coffers;
        for (const auto id : {ann, ben, cat}) total += mpz_class(gold(id));
        CHECK(total == 3000);
    }

    // Storage and warehouses.
    {
        CHECK(storageCapacity(0) == 50'000 && storageCapacity(1) == 125'000);
        CHECK(storageCapacity(3) == 575'000);
        CHECK(warehousePrice(0) == 1000 && warehousePrice(2) == 4000);

        World full;
        full[1].factories = {{1, "forestry"}, {2, "goldmine"}};
        full[1].inventory["wood"] = 49'999;
        simulate(full, 5);  // only one more wood fits, gold always does
        CHECK(full[1].inventory.at("wood") == 50'000 && full[1].inventory.at("gold") == 10);
        full[1].offered = 20;  // goods in offers take room, surplus is lost
        simulate(full, 1);
        CHECK(full[1].inventory.at("wood") == 49'980);

        Database depot(":memory:");
        const auto ann = depot.createUser("ann", "a")->id;
        const auto ben = depot.createUser("ben", "b")->id;
        const auto set = [&](std::int64_t id, const char *good, int amount) {
            depot.update([&](World &world) { world[id].inventory[good] = amount; });
        };
        const auto held = [&](std::int64_t id, const char *good) {
            return depot.findById(id)->inventory.at(good);
        };

        set(ann, "gold", 999);
        CHECK(depot.userCount() == 2);
        CHECK(depot.buyWarehouse(ann) == Purchase::NotEnough);
        set(ann, "gold", 5000);
        CHECK(depot.buyWarehouse(ann) == Purchase::Done);
        CHECK(held(ann, "gold") == "4000" && depot.auction(5).coffers == 1000);
        CHECK(depot.buyWarehouse(ann) == Purchase::NoLand);
        set(ann, "wood", 125'000);
        depot.update([](World &world) { simulate(world, 1); });
        CHECK(held(ann, "wood") == "125000");
        CHECK(depot.closeWarehouse(ann) && !depot.closeWarehouse(ann));
        depot.update([](World &world) { simulate(world, 1); });
        CHECK(held(ann, "wood") == "50000");

        // A trade that brings in more than fits loses the rest of what came in.
        set(ben, "grain", 100);
        set(ben, "stone", 49'900);
        CHECK(depot.postOffer(ann, "wood", 500, "grain", 100) == Trade::Done);
        CHECK(depot.acceptOffer(ben, depot.offersBy(ann)[0].id, *std::make_unique<std::int64_t>()) ==
              Trade::Done);
        CHECK(held(ben, "wood") == "100" && held(ben, "stone") == "49900");
        CHECK(held(ann, "grain") == "100");
        CHECK(depot.postOffer(ann, "wood", 10, "stone", 1) == Trade::Done);
        CHECK(depot.postOffer(ben, "stone", 1, "wood", 10) == Trade::Done);
        CHECK(held(ben, "wood") == "101" && held(ben, "stone") == "49899");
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
                       "CREATE TABLE factories (id INTEGER PRIMARY KEY,"
                       " user_id INTEGER NOT NULL, kind TEXT NOT NULL);"
                       "INSERT INTO users VALUES (1, 'old_player', 'oldkey', 'iron', 10000);",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    {
        Database upgraded(path);
        CHECK(upgraded.findByToken("oldkey") &&
              upgraded.findByToken("oldkey")->name == "old_player");
        CHECK(upgraded.createUser("new_player", "newkey"));

        // Amounts far beyond 64 bits come back exactly.
        const std::string huge = "123456789012345678901234567890";
        const std::string insert = "INSERT INTO inventory VALUES (1, 'gold', '" + huge + "')";
        CHECK(sqlite3_exec(old, insert.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
        CHECK(upgraded.findByToken("oldkey")->inventory.at("gold") == huge);

        // Adding to a huge amount stays exact.
        CHECK(sqlite3_exec(old, "INSERT INTO factories (user_id, kind) VALUES (1, 'goldmine')",
                           nullptr, nullptr, nullptr) == SQLITE_OK);
        upgraded.update([](World &world) { simulate(world, 11); });
        CHECK(upgraded.findById(1)->inventory.at("gold") == "123456789012345678901234567912");
    }
    sqlite3_close(old);
    std::remove(path);

    if (failures == 0) std::printf("account tests passed\n");
    return failures == 0 ? 0 : 1;
}
