#include "ashfall/creatures.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
using namespace ashfall;
constexpr double Tick = 1.0 / 120.0;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("creatures: ") + message);
}
struct TempSave {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("ashfall-creatures-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sqlite");
    ~TempSave() {
        std::error_code ignored;
        for (const char* suffix : {"", "-wal", "-shm"}) std::filesystem::remove(path.string() + suffix, ignored);
    }
};
Player playerAt(double x, double y, double z, float yaw = 0.0F) {
    PlayerState state;
    state.x = x; state.y = y; state.z = z; state.yaw = yaw;
    return Player(state);
}
std::uint32_t& ore(Player& player) { return player.state().inventory[static_cast<std::size_t>(Block::Ore)]; }
} // namespace

void testCreatures() {
    TempSave temporary;
    SaveStore store(temporary.path, 105);
    World world(store, 2, 1);
    for (const double x : {-8.5, 8.5}) for (const double z : {-8.5, 8.5}) world.loadSpawn(x, z);
    for (int z = -16; z < 16; ++z) for (int x = -16; x < 16; ++x) {
        world.setBlock({x, 80, z}, Block::Stone);
        for (int y = 81; y < 92; ++y) world.setBlock({x, y, z}, Block::Air);
    }

    // Health: short drops are free, long ones hurt, lethal ones kill, and rest heals.
    Player faller = playerAt(2.5, 83.0, 2.5);
    for (int i = 0; i < 240; ++i) faller.step(world, {}, Tick);
    require(faller.state().health == 100.0, "a two block drop must be safe");
    faller = playerAt(2.5, 90.0, 2.5);
    for (int i = 0; i < 240; ++i) faller.step(world, {}, Tick);
    const double bruised = faller.state().health;
    require(bruised < 75.0 && bruised > 25.0, "a nine block drop must injure without killing");
    for (int i = 0; i < 120 * 10; ++i) faller.step(world, {}, Tick);
    require(faller.state().health > bruised, "rest must restore health");
    faller.damage(1000.0);
    require(faller.dead() && faller.state().health == 0.0, "damage must clamp at death");
    faller.heal(50.0);
    for (int i = 0; i < 120 * 10; ++i) faller.step(world, {}, Tick);
    require(faller.dead(), "only respawning can revive the player");
    ore(faller) = 3;
    faller.respawn({1.5, 81.0, 1.5});
    require(!faller.dead() && faller.state().health == 100.0 && ore(faller) == 3, "respawn restores health and keeps items");

    // A husk crosses the arena, climbs a step, and wounds the player.
    Creatures creatures(7, false);
    Player player = playerAt(8.5, 81.0, 0.5, 180.0F);
    for (int z = -16; z < 16; ++z) world.setBlock({2, 81, z}, Block::Stone);
    creatures.spawn(CreatureKind::Husk, {-6.5, 81.0, 0.5});
    for (int i = 0; i < 120 * 8; ++i) { player.step(world, {}, Tick); creatures.step(world, player, Tick); }
    require(creatures.creatures().size() == 1 && creatures.creatures()[0].position.x > 3.0, "husk must climb a block to reach the player");
    require(player.state().health < 100.0, "husk must wound a player in reach");

    // Striking respects reach and walls; a close kill heals and drops ore.
    creatures.clear();
    player = playerAt(8.5, 81.0, 0.5, 180.0F);
    creatures.spawn(CreatureKind::Husk, {4.0, 81.0, 0.5});
    require(creatures.strike(world, player).empty() && creatures.creatures()[0].health == 60.0, "strike reach is bounded");
    creatures.clear();
    creatures.spawn(CreatureKind::Husk, {6.0, 81.0, 0.5});
    world.setBlock({7, 82, 0}, Block::Stone);
    ore(player) = 1;
    creatures.strike(world, player);
    creatures.fireSlug(world, player);
    require(creatures.creatures()[0].health == 60.0 && ore(player) == 0, "terrain must block strikes and slugs");
    world.setBlock({7, 82, 0}, Block::Air);
    player.damage(50.0);
    for (int i = 0; i < 3; ++i) creatures.strike(world, player);
    require(ore(player) == 1 && player.state().health == 70.0, "a close kill must heal and grant ore once");
    require(creatures.strike(world, player).empty() && ore(player) == 1, "a corpse must not grant a second reward");
    creatures.step(world, player, Tick);
    require(creatures.creatures().empty() && !creatures.particles().empty(), "dead creatures leave only debris");

    // Slugs spend ore and hit at range.
    creatures.clear();
    ore(player) = 1;
    creatures.spawn(CreatureKind::Husk, {-8.0, 81.0, 0.5});
    creatures.fireSlug(world, player);
    require(creatures.creatures()[0].health <= 0.0 && ore(player) == 1, "slug must spend one ore and refund it on a kill");
    ore(player) = 0;
    require(!creatures.fireSlug(world, player).empty() && ore(player) == 0, "slugs must not fire without ore");

    // Embers shoot at visible players; a parried shot destroys its owner.
    creatures.clear();
    player = playerAt(8.5, 81.0, 0.5, 180.0F);
    creatures.spawn(CreatureKind::Ember, {-1.0, 83.0, 0.5});
    for (int i = 0; i < 120 * 6; ++i) creatures.step(world, player, Tick);
    require(player.state().health < 100.0, "ember shots must reach the player");
    creatures.clear();
    const double before = player.state().health;
    creatures.spawn(CreatureKind::Ember, {2.0, 82.2, 0.5});
    creatures.projectiles().push_back({{6.0, 82.62, 0.5}, {11, 0, 0}, 5.0, false});
    require(creatures.parry(player) && !creatures.parry(player), "a shot must be parried exactly once");
    for (int i = 0; i < 60; ++i) creatures.step(world, player, Tick);
    require(creatures.creatures().empty() && player.state().health == before, "parried shot must hit creatures, not the player");

    // Spawning follows the night and stays within its limit.
    Creatures wild(11);
    player = playerAt(0.5, 81.0, 0.5);
    player.state().dayTime = 0.25;
    for (int i = 0; i < 120 * 60; ++i) wild.step(world, player, Tick);
    require(wild.creatures().empty(), "the sunlit surface must stay clear");
    player.state().dayTime = 0.75;
    std::size_t most = 0;
    for (int i = 0; i < 120 * 240; ++i) {
        player.state().health = 100.0;
        wild.step(world, player, Tick);
        most = std::max(most, wild.creatures().size());
        require(wild.creatures().size() <= Creatures::Limit && wild.particles().size() <= Creatures::ParticleLimit, "population must stay bounded");
    }
    require(most > 0, "night must bring creatures");
    player.state().dayTime = 0.25;
    for (int i = 0; i < 120 * 10; ++i) wild.step(world, player, Tick);
    require(wild.creatures().empty(), "daylight must burn surface creatures away");
    Creatures peaceful(11, false);
    player.state().dayTime = 0.75;
    for (int i = 0; i < 120 * 60; ++i) peaceful.step(world, player, Tick);
    require(peaceful.creatures().empty(), "peaceful worlds must not spawn creatures");
}
