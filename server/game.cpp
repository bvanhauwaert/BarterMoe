#include "game.hpp"

#include <chrono>
#include <utility>

namespace {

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
    if (made > 0) player.inventory[type.produces] += made;
}

void produce(Holdings &player, std::int64_t seconds) {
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
