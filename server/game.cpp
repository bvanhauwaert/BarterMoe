#include "game.hpp"

#include <chrono>
#include <utility>

namespace {

// Each factory makes one of its good per second.
void produce(Holdings &player, std::int64_t seconds) {
    for (const FactoryType &type : kFactoryTypes) {
        const auto it = player.factories.find(type.kind);
        if (it != player.factories.end())
            player.inventory[type.produces] += static_cast<long>(it->second * seconds);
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
