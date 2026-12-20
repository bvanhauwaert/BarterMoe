#pragma once

// The game itself: its rules, what happens each tick, and the clock that drives
// the ticks. Nothing here knows about the database or the network.

#include <gmpxx.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <thread>

// How often the game advances. Rates are per second whatever this is.
inline constexpr std::int64_t kTickSeconds = 1;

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

// What a new player gets. Land is in square metres, so one hectare.
inline constexpr const char *kStartingFactories[] = {"forestry", "farm"};
inline constexpr std::int64_t kStartingLand = 10'000;

// The part of a player that ticks work on.
struct Holdings {
    std::map<std::string, std::int64_t> factories;  // how many of each kind
    std::map<std::string, mpz_class> inventory;     // a missing good means none
};

// Every player, by id.
using World = std::map<std::int64_t, Holdings>;

// Advances every player by one tick of this many seconds.
void simulate(World &world, std::int64_t seconds);

// Calls onTick every kTickSeconds, on a thread of its own, until the returned
// thread is destroyed.
std::jthread startGameLoop(std::function<void()> onTick);
