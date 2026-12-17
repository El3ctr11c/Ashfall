#include "ashfall/weapons.hpp"
#include "support.hpp"

#include <cmath>

namespace {
using namespace ashfall;
constexpr double Tick = 1.0 / 120.0;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("creatures: ") + message);
}
bool close(double a, double b) { return std::abs(a - b) < 1.0e-4; }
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

    // Terrain shields creatures from shots, and the shot chips the terrain.
    creatures.clear();
    Brush wall;
    wall.mode = SculptMode::Raise;
    wall.center = {4, 51.5, 0.5};
    wall.radius = 2.0;
    world.sculpt(wall);
    creatures.spawn(CreatureKind::Husk, {-3.0, 50.1, 0.5});
    Arsenal arsenal;
    player.amount(Item::Iron) = 0.0;
    require(!arsenal.fire(world, player, creatures, Tool::Revolver).empty(), "a gun must be owned to fire");
    player.amount(Item::Revolver) = 1.0;
    const auto face = raycast(world, player.eye(), player.direction(), 30.0);
    require(arsenal.fire(world, player, creatures, Tool::Revolver).empty(), "the revolver needs no iron");
    require(face && creatures.creatures()[0].health == 60.0, "terrain must stop a shot");
    require(!world.solid(face->position + player.direction() * 0.5), "a shot must chip the terrain it hits");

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

    // Guns. Each test faces -X along a clear lane with a husk ten units away.
    const auto lane = [&](Tool gun) {
        creatures.clear();
        Player shooter = at(8.5, 50.1, 8.5, 180.0F);
        shooter.amount(gunItem(gun)) = 1.0;
        shooter.amount(Item::Iron) = 10.0;
        return shooter;
    };
    const auto aimAt = [](Player& shooter, glm::dvec3 target) {
        const auto d = glm::normalize(target - shooter.eye());
        shooter.state().yaw = static_cast<float>(glm::degrees(std::atan2(d.z, d.x)));
        shooter.state().pitch = static_cast<float>(glm::degrees(std::asin(d.y)));
    };
    const auto settle = [&](Player& shooter, double seconds) { for (int i = 0; i < seconds / Tick; ++i) creatures.step(world, shooter, Tick); };
    {
        Player shooter = lane(Tool::Revolver);
        Arsenal guns;
        creatures.spawn(CreatureKind::Husk, {-1.5, 50.1, 8.5});
        aimAt(shooter, {-1.5, 50.7, 8.5});
        guns.fire(world, shooter, creatures, Tool::Revolver);
        require(close(creatures.creatures()[0].health, 25.0) && !creatures.beams().empty(), "a body shot does plain damage");
        guns.fire(world, shooter, creatures, Tool::Revolver);
        require(close(creatures.creatures()[0].health, 25.0) && guns.ready(Tool::Revolver) < 0.1F, "a gun must recover between shots");
        guns.step(0.5);
        creatures.clear();
        creatures.spawn(CreatureKind::Husk, {-1.5, 50.1, 8.5});
        aimAt(shooter, {-1.5, 50.1 + info(CreatureKind::Husk).height * 0.9, 8.5});
        guns.fire(world, shooter, creatures, Tool::Revolver);
        require(creatures.creatures()[0].health <= 0.0 && !creatures.news().empty() && creatures.news().empty(), "a headshot kills and is announced once");
        require(shooter.amount(Item::Iron) == 11.0, "a kill pays one iron");
    }
    { // a coin redirects a shot at something the player is not aiming at
        Player shooter = lane(Tool::Revolver);
        Arsenal guns;
        creatures.spawn(CreatureKind::Husk, {2.5, 50.1, 3.0});
        for (int i = 0; i < 6; ++i) guns.fireOther(world, shooter, creatures, Tool::Revolver);
        require(creatures.projectiles().size() == Arsenal::CoinLimit && guns.coins() == 0, "coins are limited");
        creatures.projectiles().resize(1);
        creatures.projectiles()[0].position = {5.0, 53.0, 8.5};
        aimAt(shooter, {5.0, 53.0, 8.5});
        guns.fire(world, shooter, creatures, Tool::Revolver);
        require(creatures.projectiles().empty() && creatures.creatures()[0].health <= 0.0, "a coin doubles a shot and finds a target");
        guns.step(100.0);
        require(guns.coins() == Arsenal::CoinLimit, "coins come back");
    }
    { // one railgun shot passes through a line of creatures, then bores into the ground
        Player shooter = lane(Tool::Railgun);
        Arsenal guns;
        for (const double x : {4.0, 1.0, -2.0}) creatures.spawn(CreatureKind::Husk, {x, 50.1, 8.5});
        guns.fire(world, shooter, creatures, Tool::Railgun);
        for (const auto& c : creatures.creatures()) require(c.health <= 0.0, "the railgun pierces");
        guns.step(3.0);
        require(guns.ready(Tool::Railgun) < 0.6F && guns.ready(Tool::Revolver) == 1.0F, "guns recover separately");
    }
    { // the shotgun is strong up close, costs iron, and refuses to fire without it
        Player shooter = lane(Tool::Shotgun);
        Arsenal guns;
        shooter.damage(50.0);
        creatures.spawn(CreatureKind::Husk, {5.5, 50.1, 8.5});
        guns.fire(world, shooter, creatures, Tool::Shotgun);
        require(creatures.creatures()[0].health <= 0.0 && close(shooter.state().health, 70.0), "a close shotgun kill heals");
        require(close(shooter.amount(Item::Iron), 10.75), "shells cost iron");
        guns.step(5.0);
        shooter.amount(Item::Iron) = 0.0;
        require(!guns.fire(world, shooter, creatures, Tool::Shotgun).empty() && guns.ready(Tool::Shotgun) < 1.0F, "shells need iron");
    }
    { // nails fly, hit, and pay for kills
        Player shooter = lane(Tool::Nailgun);
        Arsenal guns;
        creatures.spawn(CreatureKind::Husk, {2.5, 50.1, 8.5});
        for (int i = 0; i < 120 * 3 && !creatures.creatures().empty(); ++i) {
            guns.step(Tick);
            guns.fire(world, shooter, creatures, Tool::Nailgun);
            creatures.step(world, shooter, Tick);
        }
        require(creatures.creatures().empty() && !creatures.news().empty() && shooter.amount(Item::Iron) < 11.0, "nails must kill");
    }
    { // a held rocket waits, a released one blasts, and a shot sets one off early
        Player shooter = lane(Tool::Launcher);
        shooter.amount(Item::Revolver) = 1.0;
        Arsenal guns;
        guns.fire(world, shooter, creatures, Tool::Launcher);
        require(shooter.amount(Item::Iron) == 9.0 && creatures.projectiles().size() == 1, "a rocket costs one iron");
        settle(shooter, 0.15);
        creatures.holdRockets(true);
        const auto held = creatures.projectiles()[0].position;
        settle(shooter, 1.0);
        require(creatures.projectiles()[0].position == held, "a held rocket must not move");
        creatures.spawn(CreatureKind::Husk, held - glm::dvec3(2.0, 1.6, 0));
        guns.fire(world, shooter, creatures, Tool::Revolver);
        require(creatures.projectiles().empty() && creatures.creatures()[0].health <= 0.0, "shooting a rocket sets it off");
        creatures.holdRockets(false);
    }
    { // a blast underfoot throws the player upward and costs some health
        Player jumper = lane(Tool::Launcher);
        for (int i = 0; i < 30; ++i) jumper.step(world, {}, Tick);
        const double ground = jumper.state().y;
        creatures.explode(world, jumper, jumper.feet(), 25.0);
        double peak = ground;
        for (int i = 0; i < 120; ++i) { jumper.step(world, {}, Tick); peak = std::max(peak, jumper.state().y); }
        require(peak > ground + 2.5 && peak < ground + 7.0 && jumper.state().health > 60.0, "rocket jumping must work and be survivable");
    }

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
