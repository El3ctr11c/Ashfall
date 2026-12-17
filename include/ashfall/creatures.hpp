#pragma once
#include "ashfall/player.hpp"
#include <cstdint>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
namespace ashfall {
enum class CreatureKind : std::uint8_t { Husk, Ember };
struct CreatureInfo {
    std::string_view name;
    double radius, height, health, speed;
};
[[nodiscard]] const CreatureInfo& info(CreatureKind kind);
struct Creature {
    CreatureKind kind{};
    glm::dvec3 position{}; // center of the feet, like the player
    glm::dvec3 velocity{}, push{};
    double health{}, yaw{}; // yaw in radians, zero faces +X
    double cooldown{}; // until another attack can begin
    double windup{};   // above zero while telegraphing an attack
    double hurt{};     // above zero while flashing from a hit
    double stride{};   // distance walked, drives the leg animation
    float exposure = 1.0F; // daylight reaching it, refreshed a few times a second
    bool grounded = false;
    bool paid = false; // its destruction has been rewarded
};
enum class ShotKind : std::uint8_t {
    Fireball, // hurts the player
    Parried,  // a fireball sent back; hurts creatures
    Charge,   // thrown explosive: falls, then blasts on contact
    Rocket,   // flies straight, then blasts on contact
    Nail,
    Coin,     // harmless, but a shot that hits it finds a target
};
struct Projectile {
    glm::dvec3 position{}, velocity{};
    double life{};
    ShotKind kind = ShotKind::Fireball;
};
struct Particle {
    glm::dvec3 position{}, velocity{};
    glm::vec3 color{};
    float size{}, life{};
    bool glowing = false;
};
struct Beam { // the streak an instant shot leaves behind
    glm::dvec3 from{}, to{};
    glm::vec3 color{};
    float width{}, life{};
};
struct Hitscan {
    double damage{}, weakSpot = 1.0; // multiplier for a hit to the head
    double reach = 60.0, push = 7.0;
    bool pierces = false;            // passes through creatures
    double carve = 0.0;              // radius taken out of the ground where it ends
    int tunnel = 1;                  // how many such bites, one behind the other
    glm::vec3 color{1.0F};
    float width = 0.05F;
};
struct CreatureHit { std::size_t index; double distance; }; // valid until the next step

// Transient hostile life around the player. Nothing here is saved: the world
// repopulates after loading, so creatures never affect save compatibility.
class Creatures {
public:
    static constexpr double StrikeReach = 3.2;
    static constexpr double GunReach = 60.0;
    static constexpr std::size_t Limit = 6;
    static constexpr std::size_t ParticleLimit = 400;
    explicit Creatures(std::uint32_t seed = 1, bool spawning = true) : random_(seed), spawning_(spawning) {}
    [[nodiscard]] static bool night(double dayTime) { return dayTime > 0.5; }
    void step(World& world, Player& player, double dt); // shots carve the ground they hit
    Creature& spawn(CreatureKind kind, glm::dvec3 position);
    // Nearest creature along the player's view that is not hidden behind terrain.
    [[nodiscard]] std::optional<CreatureHit> aim(const World& world, const Player& player, double reach) const;
    std::string strike(const World& world, Player& player);
    bool parry(const Player& player); // send an incoming shot where the player looks
    // An instant shot from the player's eye. Coins in its path double it and redirect it
    // at the nearest target; explosives in its path go off.
    void shoot(World& world, Player& player, glm::dvec3 direction, Hitscan shot);
    void holdRockets(bool hold) { holding_ = hold; } // rockets wait in midair
    std::string throwCharge(Player& player); // consumes one charge
    void explode(World& world, Player& player, glm::dvec3 center, double selfDamage = 70.0);
    [[nodiscard]] std::string news() { return std::exchange(news_, {}); } // kills since last asked
    void debris(const SculptResult& result); // scenery knocked down by digging
    void burst(glm::dvec3 position, glm::vec3 color, int count, double speed, bool glowing = false);
    void clear();
    [[nodiscard]] std::span<const Creature> creatures() const { return creatures_; }
    [[nodiscard]] std::span<const Projectile> projectiles() const { return projectiles_; }
    [[nodiscard]] std::span<const Particle> particles() const { return particles_; }
    [[nodiscard]] std::span<const Beam> beams() const { return beams_; }
    std::vector<Projectile>& projectiles() { return projectiles_; }
private:
    double roll(double low, double high) { return std::uniform_real_distribution<double>(low, high)(random_); }
    void trySpawn(const World& world, const Player& player);
    void stepHusk(const World& world, Player& player, Creature& creature, double dt);
    void stepEmber(const World& world, const Player& player, Creature& creature, double dt);
    void stepProjectiles(World& world, Player& player, double dt);
    void stepParticles(const World& world, double dt);
    void wound(Creature& creature, double amount, glm::dvec3 direction, double push = 7.0);
    std::string reward(Player& player, Creature& creature);
    void reap();
    std::minstd_rand random_;
    bool spawning_, holding_ = false;
    std::string news_;
    double spawnTimer_ = 4.0, lightTimer_ = 0.0;
    std::vector<Creature> creatures_;
    std::vector<Projectile> projectiles_;
    std::vector<Particle> particles_;
    std::vector<Beam> beams_;
};
} // namespace ashfall
