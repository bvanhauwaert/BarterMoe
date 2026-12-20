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

// How often the game advances. Rates are per second whatever this is.
inline constexpr std::int64_t kTickSeconds = 1;

// Every good in the game, in the order the inventory lists them.
inline constexpr const char *kGoods[] = {"wood", "grain", "gold", "bread"};

struct FactoryType {
    const char *kind;  // as stored in the database
    const char *name;
    const char *produces;
    int hardness;  // how much dearer each level is than the one before
    // What it turns into its product, and how many for each one. Null if it
    // needs nothing.
    const char *consumes = nullptr;
    int perProduct = 0;
    // How many of those come with a new one, so that it can get going.
    int startingStock = 0;
};

inline constexpr FactoryType kFactoryTypes[] = {
    {"forestry", "Forestry", "wood", 2},
    {"farm", "Farm", "grain", 2},
    {"goldmine", "Gold mine", "gold", 50},
    {"bakery", "Bakery", "bread", 2, "grain", 2, 200},
};

// Upgrading to level 2 takes this much of each of the goods below, and every
// level after that takes "hardness" times more. Gold is never needed.
inline constexpr int kUpgradeBase = 100;
inline constexpr const char *kUpgradeGoods[] = {"wood", "grain", "bread"};

// Land is in square metres. A new player gets one hectare, and no factories.
inline constexpr std::int64_t kStartingLand = 10'000;
// Every factory takes up this much.
inline constexpr std::int64_t kFactoryLand = 10'000;

// Each level makes half as much again: (3/2)^(level-1) per second.
struct Factory {
    std::int64_t id = 0;
    std::string kind;
    int level = 1;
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

// What one factory makes in this many seconds, if it has what it needs. A part
// of a good is lost.
inline mpz_class production(int level, std::int64_t seconds) {
    mpz_class made;
    mpz_ui_pow_ui(made.get_mpz_t(), 3, level - 1);
    made *= static_cast<long>(seconds);
    made >>= level - 1;
    return made;
}

// The part of a player that ticks work on.
struct Holdings {
    std::vector<Factory> factories;
    std::map<std::string, mpz_class> inventory;  // a missing good means none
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

// Advances every player by one tick of this many seconds.
void simulate(World &world, std::int64_t seconds);

// Calls onTick every kTickSeconds, on a thread of its own, until the returned
// thread is destroyed.
std::jthread startGameLoop(std::function<void()> onTick);
