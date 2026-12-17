#include "ashfall/weapons.hpp"

#include <algorithm>
#include <cmath>

namespace ashfall {
namespace {
constexpr std::array<GunInfo, GunCount> Guns = {{
    {0.38, 0.0, 0.0, 0.0, 0.55},   // revolver
    {0.95, 0.25, 1.40, 1.0, 1.0},  // shotgun
    {0.07, 0.05, 2.00, 1.0, 0.18}, // nailgun
    {6.00, 0.0, 0.0, 0.0, 1.2},    // railgun
    {0.90, 1.0, 0.0, 0.0, 1.0},    // rocket launcher
}};
constexpr double CoinRecovery = 2.5; // seconds per coin
constexpr int Pellets = 12, BurstNails = 24;
constexpr glm::vec3 Hot{1.0F, 0.80F, 0.40F}, Cold{0.45F, 0.85F, 1.0F};

std::size_t slot(Tool gun) { return static_cast<std::size_t>(gun) - static_cast<std::size_t>(BuildToolCount); }
Projectile launched(const Player& player, ShotKind kind, glm::dvec3 velocity, double life) {
    return {player.eye() + player.direction() * 0.6, velocity, life, kind};
}
} // namespace

const GunInfo& gunInfo(Tool gun) { return Guns.at(slot(gun)); }

void Arsenal::step(double dt) {
    if (!std::isfinite(dt) || dt <= 0.0) return;
    for (auto& timer : timers_) timer.left = std::max(0.0, timer.left - dt);
    coins_ = std::min<double>(CoinLimit, coins_ + dt / CoinRecovery);
    recoil_ *= std::exp(-9.0 * dt);
    flash_ = std::max(0.0, flash_ - dt);
}

float Arsenal::ready(Tool gun) const {
    const auto& timer = timers_.at(slot(gun));
    return static_cast<float>(1.0 - timer.left / timer.total);
}

glm::dvec3 Arsenal::spread(glm::dvec3 direction, double amount) {
    std::uniform_real_distribution<double> roll(-amount, amount);
    const double x = roll(random_), y = roll(random_), z = roll(random_);
    return glm::normalize(direction + glm::dvec3(x, y, z));
}

// Spends the iron and starts the wait; a message means the gun did not fire.
std::string Arsenal::load(Player& player, Tool gun, double iron, double wait) {
    auto& timer = timers_.at(slot(gun));
    if (player.amount(Item::Iron) < iron) {
        timer = {0.4, 0.4};
        return "OUT OF IRON - DIG UP ORE";
    }
    player.amount(Item::Iron) -= iron;
    timer = {wait, wait};
    recoil_ = gunInfo(gun).kick;
    flash_ = 0.05;
    return {};
}

std::string Arsenal::fire(World& world, Player& player, Creatures& creatures, Tool gun) {
    if (!isGun(gun) || player.dead() || timers_[slot(gun)].left > 0.0) return {};
    if (player.amount(gunItem(gun)) < 1.0) return "BUILD THAT GUN AT THE WORKBENCH";
    if (auto problem = load(player, gun, gunInfo(gun).iron, gunInfo(gun).wait); !problem.empty()) return problem;
    const auto ahead = player.direction();
    Hitscan shot;
    switch (gun) {
    case Tool::Revolver:
        shot.damage = 35.0; shot.weakSpot = 2.0; shot.carve = 1.1; shot.color = Hot;
        creatures.shoot(world, player, ahead, shot);
        break;
    case Tool::Shotgun:
        shot.damage = 9.0; shot.reach = 24.0; shot.push = 1.6; shot.width = 0.035F; shot.color = Hot;
        for (int i = 0; i < Pellets; ++i) {
            shot.carve = i == 0 ? 1.5 : 0.0; // one bite out of the ground is enough
            creatures.shoot(world, player, i == 0 ? ahead : spread(ahead, 0.09), shot);
        }
        break;
    case Tool::Nailgun:
        creatures.projectiles().push_back(launched(player, ShotKind::Nail, spread(ahead, 0.02) * 45.0, 1.4));
        break;
    case Tool::Railgun:
        shot.damage = 160.0; shot.pierces = true; shot.carve = 1.5; shot.tunnel = 5; shot.width = 0.10F; shot.color = Cold;
        creatures.shoot(world, player, ahead, shot);
        break;
    case Tool::Launcher:
        creatures.projectiles().push_back(launched(player, ShotKind::Rocket, ahead * 26.0, 8.0));
        break;
    default: break;
    }
    return {};
}

std::string Arsenal::fireOther(World&, Player& player, Creatures& creatures, Tool gun) {
    if (!isGun(gun) || player.dead() || player.amount(gunItem(gun)) < 1.0) return {};
    const auto ahead = player.direction();
    if (gun == Tool::Revolver) { // coins do not wait for the gun, so they can be tossed between shots
        if (coins_ < 1.0) return {};
        coins_ -= 1.0;
        auto coin = launched(player, ShotKind::Coin, ahead * 9.0 + glm::dvec3(0, 5, 0), 5.0);
        coin.position += ahead * 0.5 - glm::dvec3(0, 0.35, 0); // flicked up from the hip
        creatures.projectiles().push_back(coin);
        return {};
    }
    if ((gun != Tool::Shotgun && gun != Tool::Nailgun) || timers_[slot(gun)].left > 0.0) return {};
    if (auto problem = load(player, gun, gunInfo(gun).otherIron, gunInfo(gun).otherWait); !problem.empty()) return problem;
    if (gun == Tool::Shotgun) creatures.projectiles().push_back(launched(player, ShotKind::Charge, ahead * 22.0 + glm::dvec3(0, 2.5, 0), 10.0));
    else for (int i = 0; i < BurstNails; ++i) creatures.projectiles().push_back(launched(player, ShotKind::Nail, spread(ahead, 0.14) * 45.0, 1.0));
    recoil_ = 1.0;
    return {};
}
} // namespace ashfall
