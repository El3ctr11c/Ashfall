#pragma once
#include "ashfall/creatures.hpp"
#include <array>
#include <random>
#include <string>
namespace ashfall {
struct GunInfo {
    double wait;         // seconds between shots
    double iron;         // spent per shot; zero never runs dry
    double otherWait, otherIron; // the same for the second way to fire
    double kick;
};
[[nodiscard]] const GunInfo& gunInfo(Tool gun);

// Cooldowns and firing for the guns. Every gun recovers on its own, so switching
// between them is faster than waiting. Nothing here is saved.
class Arsenal {
public:
    static constexpr int CoinLimit = 4;
    explicit Arsenal(std::uint32_t seed = 1) : random_(seed) {}
    void step(double dt);
    // Fires if the gun is owned, ready, and loaded. Returns a message for the player.
    std::string fire(World& world, Player& player, Creatures& creatures, Tool gun);
    // Revolver: toss a coin. Shotgun: lob an explosive. Nailgun: burst.
    // The railgun's scope and the launcher's rocket hold have no shot of their own.
    std::string fireOther(World& world, Player& player, Creatures& creatures, Tool gun);
    [[nodiscard]] float ready(Tool gun) const; // 0 just fired, 1 ready
    [[nodiscard]] int coins() const { return static_cast<int>(coins_); }
    [[nodiscard]] float recoil() const { return static_cast<float>(recoil_); }
    [[nodiscard]] bool flashing() const { return flash_ > 0.0; }
private:
    struct Timer { double left = 0.0, total = 1.0; };
    std::string load(Player& player, Tool gun, double iron, double wait);
    glm::dvec3 spread(glm::dvec3 direction, double amount);
    std::minstd_rand random_;
    std::array<Timer, GunCount> timers_{};
    double coins_ = CoinLimit, recoil_ = 0.0, flash_ = 0.0;
};
} // namespace ashfall
