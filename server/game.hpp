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

// How often the game advances. Rates are per second whatever this is.
inline constexpr std::int64_t kTickSeconds = 1;

// Every good in the game, in the order the inventory lists them.
inline constexpr const char *kGoods[] = {"wood", "grain", "gold"};

struct FactoryType {
    const char *kind;  // as stored in the database
    const char *name;
    const char *produces;
};

inline constexpr FactoryType kFactoryTypes[] = {
    {"forestry", "Forestry", "wood"},
    {"farm", "Farm", "grain"},
    {"goldmine", "Gold mine", "gold"},
};

// Land is in square metres. A new player gets one hectare, and no factories.
inline constexpr std::int64_t kStartingLand = 10'000;
// Every factory takes up this much.
inline constexpr std::int64_t kFactoryLand = 10'000;

// The part of a player that ticks work on.
struct Holdings {
    std::map<std::string, std::int64_t> factories;  // how many of each kind
    std::map<std::string, mpz_class> inventory;     // a missing good means none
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

inline bool isFactoryKind(const std::string &kind) {
    for (const FactoryType &type : kFactoryTypes) {
        if (kind == type.kind) return true;
    }
    return false;
}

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
