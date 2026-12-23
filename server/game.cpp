#include "game.hpp"

#include <chrono>
#include <utility>

namespace {

// How much more fits. Negative if the player holds too much.
mpz_class room(const Holdings &player) {
    mpz_class left = storageCapacity(player.warehouses) - player.offered;
    for (const auto &[good, amount] : player.inventory) {
        if (takesStorage(good)) left -= amount;
    }
    return left;
}

// Loses whatever does not fit, from the largest stocks first.
void discardSurplus(Holdings &player) {
    mpz_class surplus = -room(player);
    while (surplus > 0) {
        mpz_class *largest = nullptr;
        for (auto &[good, amount] : player.inventory) {
            if (takesStorage(good) && amount > 0 && (!largest || amount > *largest))
                largest = &amount;
        }
        if (!largest) return;  // it is all in offers
        const mpz_class lost = surplus < *largest ? surplus : *largest;
        *largest -= lost;
        surplus -= lost;
    }
}

// A factory that lacks some of what it needs makes as much as it can.
void run(const Factory &factory, const FactoryType &type, Holdings &player,
         std::int64_t seconds) {
    mpz_class made = production(factory.level, seconds);
    for (const auto &[good, amount] : type.consumes) {
        if (!good) break;
        const auto held = player.inventory.find(good);
        if (held == player.inventory.end()) return;
        const mpz_class enoughFor = held->second / amount;
        if (enoughFor < made) made = enoughFor;
    }
    // Only now is it known how much to take of each.
    for (const auto &[good, amount] : type.consumes) {
        if (!good) break;
        player.inventory[good] -= made * amount;
    }
    // Not for a factory that makes nothing, or has nowhere to put it.
    if (factory.worker && made > 0 && (type.consumes[0].good || !takesStorage(type.produces) ||
                                      room(player) > 0)) {
        const mpz_class eaten = wage(factory.level, seconds);
        // All of one kind, the one there is most of if the worker will eat both.
        mpz_class *food = nullptr;
        for (const std::string_view good : {"bread", "meat"}) {
            if (type.food && good != type.food) continue;
            const auto held = player.inventory.find(std::string(good));
            if (held != player.inventory.end() && (!food || held->second > *food))
                food = &held->second;
        }
        if (food && *food >= eaten) {
            *food -= eaten;
            made += made / 2;
        }
    }
    // A factory that uses goods makes fewer than it used, so only the others can
    // run out of room.
    if (!type.consumes[0].good && takesStorage(type.produces)) {
        const mpz_class left = room(player);
        if (left < made) made = left;
    }
    if (made > 0) player.inventory[type.produces] += made;
}

void produce(Holdings &player, std::int64_t seconds) {
    discardSurplus(player);
    // Those that need nothing go first, so their goods can be used at once.
    for (const bool consumers : {false, true}) {
        for (const Factory &factory : player.factories) {
            const FactoryType *type = findFactoryType(factory.kind);
            if (type && (type->consumes[0].good != nullptr) == consumers)
                run(factory, *type, player, seconds);
        }
    }
}

}  // namespace

void simulate(World &world, std::int64_t seconds) {
    for (auto &[userId, player] : world) produce(player, seconds);
}

std::jthread startGameLoop(std::function<void()> onTick) {
    return std::jthread([onTick = std::move(onTick)](std::stop_token stop) {
        auto next = std::chrono::steady_clock::now();
        while (!stop.stop_requested()) {
            // Counted from the last due time, so ticks are not lost to drift.
            next += std::chrono::seconds(kTickSeconds);
            std::this_thread::sleep_until(next);
            onTick();
        }
    });
}
