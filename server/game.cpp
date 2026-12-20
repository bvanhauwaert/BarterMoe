#include "game.hpp"

#include <chrono>
#include <utility>

namespace {

void produce(Holdings &player, std::int64_t seconds) {
    for (const Factory &factory : player.factories) {
        const FactoryType *type = findFactoryType(factory.kind);
        if (type) player.inventory[type->produces] += production(factory.level, seconds);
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
