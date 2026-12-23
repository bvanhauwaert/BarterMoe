#pragma once

// The game itself: its rules, what happens each tick, and the clock that drives
// the ticks. Nothing here knows about the database or the network.

#include <gmpxx.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// How often the game advances.
inline constexpr std::int64_t kTickSeconds = 1;
// Factories only work on every so many ticks. Payouts and auctions count all.
inline constexpr long kProductionTicks = 2;

// Every good in the game, in the order the inventory lists them.
inline constexpr const char *kGoods[] = {"wood", "grain", "gold",   "bread",
                                         "stone", "planks", "ore", "steel",
                                         "clay", "bricks", "tools", "cows",
                                         "meat"};

struct FactoryType {
    const char *kind;  // as stored in the database
    const char *name;
    const char *produces;
    int hardness;  // how much dearer each level is than the one before
    // What an upgrade takes, the same amount of each. Unused places are null.
    // Gold is never needed.
    const char *upgradeGoods[3];
    // Taken as well, from kLaterGoodLevel on.
    const char *laterGood;
    // What it turns into its product, and how many of each for one. Unused
    // places are null; a factory that needs nothing has none.
    struct Ingredient {
        const char *good;
        int amount;
    } consumes[2] = {};
    // What its worker eats. Null means bread or meat, whichever there is more of.
    const char *food = nullptr;
};

inline constexpr FactoryType kFactoryTypes[] = {
    {"forestry", "Forestry", "wood", 2, {"grain", "stone"}, "tools"},
    {"farm", "Farm", "grain", 2, {"wood", "stone"}, "tools"},
    {"quarry", "Quarry", "stone", 2, {"wood", "grain"}, "tools"},
    {"goldmine", "Gold mine", "gold", 50, {"planks", "stone"}, "tools"},
    {"bakery", "Bakery", "bread", 2, {"planks", "stone"}, "bricks", {{"grain", 2}}, "meat"},
    {"sawmill", "Sawmill", "planks", 2, {"stone", "bread"}, "bricks", {{"wood", 2}}},
    {"oremine", "Ore mine", "ore", 3, {"planks", "stone", "steel"}, "tools"},
    {"smelter", "Smelter", "steel", 4, {"planks", "stone"}, "bricks", {{"ore", 2}, {"wood", 3}}},
    {"claypit", "Clay pit", "clay", 2, {"wood", "grain"}, "tools"},
    {"kiln", "Kiln", "bricks", 3, {"stone", "planks"}, "tools", {{"clay", 2}, {"wood", 1}}},
    {"workshop", "Workshop", "tools", 5, {"planks", "steel"}, "bricks", {{"steel", 1}, {"planks", 2}}},
    {"ranch", "Ranch", "cows", 2, {"wood", "grain"}, "tools"},
    {"butcher", "Butcher", "meat", 2, {"planks", "stone"}, "bricks", {{"cows", 2}}, "bread"},
};

// From this level on, an upgrade also takes the factory's later good.
inline constexpr int kLaterGoodLevel = 4;

// Upgrading to level 2 takes this much of each good the factory asks for, and
// every level after that takes "hardness" times more.
inline constexpr int kUpgradeBase = 100;

// Land is in square metres. A new player gets one hectare, and no factories.
inline constexpr std::int64_t kStartingLand = 10'000;
// Every factory takes up this much.
inline constexpr std::int64_t kFactoryLand = 10'000;

// Level 1 makes this many each time factories work, and each level half as much
// again.
inline constexpr int kBaseProduction = 2;

struct Factory {
    std::int64_t id = 0;
    std::string kind;
    int level = 1;
    bool worker = false;  // hired: more output, for food
};

inline const FactoryType *findFactoryType(std::string_view kind) {
    for (const FactoryType &type : kFactoryTypes) {
        if (kind == type.kind) return &type;
    }
    return nullptr;
}

// The amount of each upgrade good needed to leave this level.
inline mpz_class upgradeCost(const FactoryType &type, int level) {
    mpz_class cost;
    mpz_ui_pow_ui(cost.get_mpz_t(), type.hardness, level - 1);
    return cost * kUpgradeBase;
}

// The goods an upgrade from this level takes.
inline std::vector<std::string_view> upgradeGoodsAt(const FactoryType &type, int level) {
    std::vector<std::string_view> goods;
    for (const char *good : type.upgradeGoods) {
        if (good) goods.push_back(good);
    }
    if (level >= kLaterGoodLevel) goods.push_back(type.laterGood);
    return goods;
}

// What one factory makes in this many seconds, if it has what it needs. A part
// of a good is lost.
inline mpz_class production(int level, std::int64_t seconds) {
    mpz_class made;
    mpz_ui_pow_ui(made.get_mpz_t(), 3, level - 1);
    made *= static_cast<long>(kBaseProduction * seconds);
    made >>= level - 1;
    return made;
}

// A hired worker adds half to what a factory makes, without more ingredients,
// and eats this much food. A worker who cannot be fed adds nothing.
inline mpz_class wage(int level, std::int64_t seconds) { return production(level, seconds) / 2; }

// Everything but gold takes up storage, goods set aside in offers included.
// What does not fit is lost. A warehouse takes a hectare, like a factory.
inline constexpr int kFreeStorage = 50'000;
// The first warehouse holds this much, and each further one twice the previous.
inline constexpr int kFirstWarehouse = 75'000;
// The first warehouse costs this much gold, and each further one twice that.
inline constexpr int kWarehousePrice = 1'000;

inline bool takesStorage(std::string_view good) { return good != "gold"; }

inline mpz_class storageCapacity(int warehouses) {
    mpz_class all = 1;
    all <<= warehouses;
    return (all - 1) * kFirstWarehouse + kFreeStorage;
}

// The price of the next warehouse for someone who has this many.
inline mpz_class warehousePrice(int warehouses) {
    mpz_class price = kWarehousePrice;
    price <<= warehouses;
    return price;
}

// The part of a player that ticks work on.
struct Holdings {
    std::vector<Factory> factories;
    std::map<std::string, mpz_class> inventory;  // a missing good means none
    int warehouses = 0;
    mpz_class offered;  // goods in open offers, which take storage too
};

// Every player, by id.
using World = std::map<std::int64_t, Holdings>;

// Longest amount a player may type, so nobody can stall the server with one.
inline constexpr std::size_t kMaxDigits = 1000;
// Offers a player may have open at once.
inline constexpr int kMaxOpenOffers = 10;

inline bool isGood(std::string_view name) {
    for (const char *good : kGoods) {
        if (name == good) return true;
    }
    return false;
}

// A whole number above zero, written in digits only.
inline std::optional<mpz_class> parseAmount(std::string_view text) {
    if (text.empty() || text.size() > kMaxDigits ||
        text.find_first_not_of("0123456789") != std::string_view::npos)
        return std::nullopt;
    const mpz_class amount(std::string(text), 10);
    if (amount == 0) return std::nullopt;
    return amount;
}

// Whether getting give1 for want1 beats getting give2 for want2. Compared by
// cross-multiplying, so that no fractions are needed.
inline bool betterPrice(const mpz_class &give1, const mpz_class &want1, const mpz_class &give2,
                        const mpz_class &want2) {
    return give1 * want2 > give2 * want1;
}

inline bool isFactoryKind(const std::string &kind) { return findFactoryType(kind) != nullptr; }

// Matching. An offer already on the market is "resting"; a new one trades with
// it at the resting offer's price, if that is at least as good as asked.

inline bool pricesMatch(const mpz_class &restingGive, const mpz_class &restingWant,
                        const mpz_class &newGive, const mpz_class &newWant) {
    return restingGive * newGive >= newWant * restingWant;
}

// What changes hands: the new offer pays "paid" and gets "received".
struct Fill {
    mpz_class paid;
    mpz_class received;
};

// As much of a resting offer as "budget" can pay for. Only whole multiples of
// its price in lowest terms trade, so that nothing is ever rounded.
inline Fill fillFrom(const mpz_class &restingGive, const mpz_class &restingWant,
                     const mpz_class &budget) {
    const mpz_class lots = gcd(restingGive, restingWant);
    const mpz_class price = restingWant / lots;
    const mpz_class affordable = budget / price;
    const mpz_class taken = affordable < lots ? affordable : lots;
    return {taken * price, taken * (restingGive / lots)};
}

// Accepting an offer with a budget that may not cover all of it: as many goods
// as the budget buys, for the least that pays for them at the offer's price.
// Parts of a good are lost to the accepter, so the seller never gets too little,
// and whatever is left of the offer still adds up to what was asked.
inline Fill acceptWith(const mpz_class &give, const mpz_class &want, const mpz_class &budget) {
    if (budget >= want) return {want, give};
    Fill fill;
    fill.received = give * budget / want;
    const mpz_class price = fill.received * want;
    mpz_cdiv_q(fill.paid.get_mpz_t(), price.get_mpz_t(), give.get_mpz_t());
    return fill;
}

// Land is auctioned in rounds, for gold. Players bid only against those who own
// as many hectares as they do, and each such group can win one hectare.
inline constexpr long kAuctionTicks = 4000;
// Winning bids go to the state, which pays every player 1 gold this often, as
// long as it has enough for all of them.
inline constexpr long kPayoutTicks = 10;
inline constexpr std::int64_t kHectare = 10'000;
// No hectare goes for less than this.
inline constexpr int kMinimumBid = 100;

// The highest bid of each group, by the hectares its members own.
using Bids = std::map<std::int64_t, mpz_class>;

// The least a group may win with: what any group with less land is bidding this
// round, or bid the last time it did. So more land is never had for less.
inline mpz_class bidFloor(const Bids &now, const Bids &before, std::int64_t hectares) {
    mpz_class floor = kMinimumBid;
    for (const Bids *bids : {&now, &before}) {
        for (const auto &[group, amount] : *bids) {
            if (group < hectares && amount > floor) floor = amount;
        }
    }
    return floor;
}

// Advances every player by one tick of this many seconds.
void simulate(World &world, std::int64_t seconds);

// Calls onTick every kTickSeconds, on a thread of its own, until the returned
// thread is destroyed.
std::jthread startGameLoop(std::function<void()> onTick);
