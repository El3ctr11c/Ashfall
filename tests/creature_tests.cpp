#include "ashfall/creatures.hpp"
#include "support.hpp"

#include <cmath>

namespace {
using namespace ashfall;
constexpr double Tick = 1.0 / 120.0;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("creatures: ") + message);
}
Player at(double x, double y, double z, float yaw = 0.0F) {
    PlayerState state;
    state.x = x; state.y = y; state.z = z; state.yaw = yaw;
    return Player(state);
}
} // namespace

void testCreatures() {
    TempDirectory temporary;
    SaveStore store(temporary.path / "creatures.sqlite", 105);
    World world(store, 2, 1);
    flattenArena(world);

    // A husk crosses the arena, gets over a ridge, and wounds the player.
    for (int z = -14; z <= 14; z += 2) {
        Brush ridge;
        ridge.mode = SculptMode::Raise;
        ridge.center = {1, 49.2, z};
        ridge.radius = 1.8;
        world.sculpt(ridge);
    }
    Creatures creatures(7, false);
    Player player = at(8.5, 50.1, 0.5, 180.0F);
    creatures.spawn(CreatureKind::Husk, {-6.5, 50.1, 0.5});
    for (int i = 0; i < 120 * 10; ++i) { player.step(world, {}, Tick); creatures.step(world, player, Tick); }
    require(creatures.creatures().size() == 1 && creatures.creatures()[0].position.x > 2.5, "husk must get over a ridge");
    require(player.state().health < 100.0, "husk must wound a player in reach");

    // Strikes respect reach; a close kill heals and pays iron exactly once.
    creatures.clear();
    player = at(8.5, 50.1, 0.5, 180.0F);
    creatures.spawn(CreatureKind::Husk, {4.0, 50.1, 0.5});
    require(creatures.strike(world, player).empty() && creatures.creatures()[0].health == 60.0, "strike reach is bounded");
    creatures.clear();
    creatures.spawn(CreatureKind::Husk, {6.0, 50.1, 0.5});
    player.damage(50.0);
    for (int i = 0; i < 4; ++i) creatures.strike(world, player);
    require(player.amount(Item::Iron) == 1.0 && player.state().health == 70.0, "a close kill heals and pays once");
    creatures.step(world, player, Tick);
    require(creatures.creatures().empty() && !creatures.particles().empty(), "dead creatures leave only debris");

    // Terrain shields creatures from slugs, and the slug chips the terrain.
    creatures.clear();
    Brush wall;
    wall.mode = SculptMode::Raise;
    wall.center = {4, 51.5, 0.5};
    wall.radius = 2.0;
    world.sculpt(wall);
    creatures.spawn(CreatureKind::Husk, {-3.0, 50.1, 0.5});
    player.amount(Item::Iron) = 1.0;
    const auto face = raycast(world, player.eye(), player.direction(), 30.0);
    creatures.fireSlug(world, player);
    require(face && creatures.creatures()[0].health == 60.0 && player.amount(Item::Iron) == 0.0, "terrain must stop a slug");
    require(!world.solid(face->position + player.direction() * 0.5), "a slug must chip the terrain it hits");
    require(!creatures.fireSlug(world, player).empty(), "slugs need iron");

    // A charge blasts a crater, kills what is near, and hurts a careless thrower.
    creatures.clear();
    player = at(8.5, 50.1, -8.5, 180.0F);
    player.amount(Item::Charge) = 1.0;
    creatures.spawn(CreatureKind::Husk, {-2.0, 50.1, -8.5});
    creatures.throwCharge(player);
    require(player.amount(Item::Charge) == 0.0 && creatures.projectiles().size() == 1, "throwing uses one charge");
    for (int i = 0; i < 240; ++i) creatures.step(world, player, Tick);
    require(creatures.projectiles().empty(), "charge must go off");
    double lowest = 50.0;
    for (int x = -10; x < 8; ++x) if (const auto ground = raycast(world, {x, 60, -8.5}, {0, -1, 0}, 40)) lowest = std::min(lowest, ground->position.y);
    require(lowest < 48.5, "charge must leave a crater");
    require(player.state().health == 100.0, "a distant blast is safe");
    creatures.explode(world, player, player.feet() + glm::dvec3(1, 0, 0));
    require(player.state().health < 70.0, "a close blast hurts the player");

    // Embers shoot at visible players; a parried shot destroys its owner.
    creatures.clear();
    player = at(8.5, 50.1, 8.5, 180.0F);
    creatures.spawn(CreatureKind::Ember, {-1.0, 52.0, 8.5});
    for (int i = 0; i < 120 * 6; ++i) creatures.step(world, player, Tick);
    require(player.state().health < 100.0, "ember shots must reach the player");
    creatures.clear();
    const double before = player.state().health;
    creatures.spawn(CreatureKind::Ember, {2.0, 51.3, 8.5});
    Projectile shot;
    shot.position = {6.0, 51.72, 8.5}; shot.velocity = {11, 0, 0}; shot.life = 5.0;
    creatures.projectiles().push_back(shot);
    require(creatures.parry(player) && !creatures.parry(player), "a shot is parried exactly once");
    for (int i = 0; i < 60; ++i) creatures.step(world, player, Tick);
    require(creatures.creatures().empty() && player.state().health == before, "a parried shot hits creatures, not the player");

    // Spawning follows the night and stays bounded; daylight clears the surface.
    Creatures wild(11);
    player = at(0.5, 50.1, 0.5);
    player.state().dayTime = 0.75;
    std::size_t most = 0;
    for (int i = 0; i < 120 * 240; ++i) {
        player.state().health = 100.0;
        wild.step(world, player, Tick);
        most = std::max(most, wild.creatures().size());
        require(wild.creatures().size() <= Creatures::Limit && wild.particles().size() <= Creatures::ParticleLimit, "population is bounded");
    }
    require(most > 0, "night must bring creatures");
    player.state().dayTime = 0.25;
    for (int i = 0; i < 120 * 10; ++i) wild.step(world, player, Tick);
    for (const auto& c : wild.creatures()) require(c.exposure < 0.7F, "daylight must clear the surface");
    Creatures peaceful(11, false);
    player.state().dayTime = 0.75;
    for (int i = 0; i < 120 * 60; ++i) peaceful.step(world, player, Tick);
    require(peaceful.creatures().empty(), "peaceful worlds have no creatures");
}
