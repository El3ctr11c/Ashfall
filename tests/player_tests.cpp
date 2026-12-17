#include "ashfall/player.hpp"
#include "support.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace ashfall;
constexpr double Tick = 1.0 / 120.0;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("player: ") + message);
}
bool close(double a, double b, double tolerance = 1.0e-4) { return std::abs(a - b) <= tolerance; }
Player at(double x, double y, double z, float yaw = 0.0F) {
    PlayerState state;
    state.x = x; state.y = y; state.z = z; state.yaw = yaw;
    return Player(state);
}
void run(Player& player, const World& world, MovementInput input, double seconds) {
    for (int i = 0; i < seconds * 120; ++i) player.step(world, input, Tick);
}
// A smooth ramp rising toward +X from x = 0 at the given slope.
void ramp(World& world, double slope) {
    for (int z = -12; z <= 12; z += 2) for (int x = 1; x <= 11; ++x) {
        Brush b;
        b.mode = SculptMode::Flatten;
        b.center = {x, 50 + x * slope, z};
        b.normal = glm::normalize(glm::dvec3(-slope, 1, 0));
        b.radius = 3.0;
        world.sculpt(b);
    }
}
} // namespace

void testPlayer() {
    TempDirectory temporary;
    SaveStore store(temporary.path / "player.sqlite", 105);
    World world(store, 2, 1);
    flattenArena(world);

    Player player = at(0, 53, 0);
    require(close(player.direction().x, 1.0), "yaw zero faces +X");
    player.look(0, -10000, 0.1);
    require(close(player.state().pitch, 89.0), "pitch clamp");
    player.look(std::numeric_limits<double>::quiet_NaN(), 0, 0.1);
    require(close(player.state().pitch, 89.0), "reject non-finite mouse input");
    run(player, world, {}, 1.5);
    require(player.grounded() && close(player.state().y, 50.0, 0.15), "gravity settles on the surface");
    require(player.state().health == 100.0, "a short drop is safe");
    const auto rest = player.feet();
    run(player, world, {}, 5.0);
    require(glm::length(player.feet() - rest) < 0.01, "standing still must not drift");

    double apex = 0.0;
    player.step(world, {0, 0, true, false}, Tick);
    for (int i = 0; i < 180; ++i) { player.step(world, {}, Tick); apex = std::max(apex, player.state().y); }
    require(apex > 51.2 && player.grounded() && close(player.state().y, 50.0, 0.15), "jump rises and lands");
    Player straight = at(-10, 50, 0), diagonal = at(-10, 50, 0);
    run(straight, world, {1, 0, false, false}, 1.0);
    run(diagonal, world, {1, 1, false, false}, 1.0);
    require(close(straight.state().x + 10, std::hypot(diagonal.state().x + 10, diagonal.state().z), 0.1), "diagonal input is not faster");

    // High falls hurt and never pass through the floor.
    Player faller = at(0, 60, 0);
    run(faller, world, {}, 3.0);
    require(close(faller.state().y, 50.0, 0.15) && faller.state().health < 75 && faller.state().health > 20, "a ten unit fall injures");
    const double bruised = faller.state().health;
    run(faller, world, {}, 10.0);
    require(faller.state().health > bruised, "rest restores health");
    Player fast = at(0, 80, 0);
    for (int i = 0; i < 60; ++i) fast.step(world, {}, 0.1);
    require(close(fast.state().y, 50.0, 0.2) && fast.dead(), "coarse steps cannot tunnel and long falls kill");

    Player edge = at(13, 50, 0);
    run(edge, world, {1, 0, false, true}, 3.0);
    require(edge.state().x > 15.0 && edge.state().x < 16.1, "unloaded ground is a wall");

    // Slopes: gentle ones can be walked and stood on, steep ones cannot be climbed.
    ramp(world, 0.6);
    Player climber = at(-4, 50, 0);
    run(climber, world, {1, 0, false, false}, 2.5);
    require(climber.state().x > 5.0 && climber.state().y > 52.5, "gentle slopes are walkable");
    run(climber, world, {}, 0.3);
    const auto perch = climber.feet();
    run(climber, world, {}, 4.0);
    require(climber.grounded() && glm::length(climber.feet() - perch) < 0.05, "standing on a slope must not slide");
    climber.state().yaw = 180.0F;
    int airborne = 0;
    for (int i = 0; i < 120; ++i) { climber.step(world, {1, 0, false, false}, Tick); airborne += !climber.grounded(); }
    require(airborne < 12, "walking downhill keeps contact with the ground");
    ramp(world, 3.0);
    Player blocked = at(-4, 50, 0);
    run(blocked, world, {1, 0, false, true}, 4.0);
    require(blocked.state().y < 54.0, "cliffs cannot be walked up");

    // Tools: digging collects soil, raising spends it, and nobody gets buried.
    Player digger = at(-8, 50, -8);
    run(digger, world, {}, 0.5);
    digger.state().pitch = -50.0F;
    const auto look = [&] { return raycast(world, digger.eye(), digger.direction(), Player::Reach); };
    const auto work = [&](SculptMode mode, double seconds) {
        for (int i = 0; i < seconds * 60; ++i) { digger.sculpt(world, mode, look(), 1.0 / 60.0); digger.step(world, {}, Tick); digger.step(world, {}, Tick); }
    };
    const auto target = look();
    require(target && target->normal.y > 0.95, "aim finds the floor");
    work(SculptMode::Dig, 0.5);
    const double soil = digger.amount(Item::Soil);
    require(soil > 4.0 && !world.solid(target->position - glm::dvec3(0, 0.6, 0)), "digging opens the ground and collects soil");
    work(SculptMode::Raise, 0.6);
    require(digger.amount(Item::Soil) < soil, "raising spends soil");
    digger.amount(Item::Soil) = 0.0;
    require(!digger.sculpt(world, SculptMode::Raise, look(), 0.06).changed, "raising without soil does nothing");
    digger.amount(Item::Soil) = SoilCapacity;
    digger.state().pitch = -89.0F;
    work(SculptMode::Raise, 3.0);
    require(!world.solid(digger.eye()) && digger.state().y > 50.2, "raising underfoot lifts the player instead of burying them");
    require(!digger.sculpt(world, SculptMode::Dig, std::nullopt, 1.0).changed, "tools need a target");
    for (int i = 0; i < 100; ++i) digger.resizeBrush(1.0);
    require(digger.brush() <= 3.0, "brush size is bounded");

    // Flatten levels a mound to the height where the button was pressed.
    Brush mound;
    mound.mode = SculptMode::Raise;
    mound.center = {-6, 50, 8};
    mound.radius = 2.5;
    world.sculpt(mound);
    Player leveler = at(-11, 50, 8);
    leveler.amount(Item::Soil) = 200;
    run(leveler, world, {}, 0.3);
    leveler.state().pitch = -40.0F;
    const auto begin = raycast(world, leveler.eye(), leveler.direction(), Player::Reach);
    require(begin.has_value(), "flatten start");
    for (int i = 0; i < 360; ++i) {
        leveler.state().pitch = std::min(-16.0F, leveler.state().pitch + 0.1F);
        leveler.sculpt(world, SculptMode::Flatten, raycast(world, leveler.eye(), leveler.direction(), Player::Reach), 1.0 / 60.0);
    }
    const auto top = raycast(world, {-7, 60, 8}, {0, -1, 0}, 30);
    require(top && std::abs(top->position.y - begin->position.y) < 0.5, "flatten removes the mound");

    // Crafting is all or nothing; beacons fall when undermined and can be reclaimed.
    Player maker = at(8, 50, -10, 180.0F);
    maker = at(-12, 50, -2, 90.0F);
    run(maker, world, {}, 0.3);
    maker.amount(Item::Iron) = 5.0; maker.amount(Item::Crystal) = 2.5;
    const auto stock = maker.state().inventory;
    maker.amount(Item::Crystal) = 0.5;
    maker.craft(Item::Beacon); maker.craft(Item::Charge);
    require(maker.amount(Item::Iron) == 5.0 && maker.amount(Item::Crystal) == 0.5, "failed recipes cost nothing");
    maker.state().inventory = stock;
    maker.craft(Item::Beacon);
    require(maker.amount(Item::Beacon) == 1.0 && maker.amount(Item::Iron) == 2.0 && maker.amount(Item::Crystal) == 0.5, "beacon recipe");
    maker.state().pitch = -35.0F;
    maker.placeBeacon(raycast(world, maker.eye(), maker.direction(), Player::Reach));
    require(maker.state().beacons.size() == 1 && maker.amount(Item::Beacon) == 0.0, "beacon placement");
    const double height = maker.state().beacons[0].y;
    for (int i = 0; i < 120; ++i) maker.settleBeacons(world, 1.0 / 60.0);
    require(close(maker.state().beacons[0].y, height, 0.2), "beacon rests on the ground");
    require(!maker.takeBeacon(world).empty() && maker.state().beacons.empty() && maker.amount(Item::Beacon) == 1.0, "beacon can be reclaimed");
    maker.placeBeacon(raycast(world, maker.eye(), maker.direction(), Player::Reach));
    Brush hole;
    hole.center = maker.state().beacons.at(0);
    hole.radius = 2.5;
    world.sculpt(hole);
    for (int i = 0; i < 120; ++i) maker.settleBeacons(world, 1.0 / 60.0);
    require(maker.state().beacons[0].y < height - 1.5, "undermined beacon falls");

    maker.damage(1000);
    maker.heal(50);
    run(maker, world, {}, 10.0);
    require(maker.dead(), "only respawning revives");
    maker.respawn({0, 51, 0});
    require(!maker.dead() && maker.amount(Item::Iron) == 2.0, "respawn keeps items");

    // Carrying limits, loot, medkits, and upgrades.
    Player scavenger = at(0, 53, 0);
    require(scavenger.gain(Item::Medkit, 25) == 10.0 && scavenger.gain(Item::Medkit, 1) == 0.0, "stacks are limited");
    scavenger.amount(Item::Iron) = 900.0;
    require(scavenger.gain(Item::Iron, 5) == 0.0 && scavenger.amount(Item::Iron) == 900.0, "an overfull stack is left alone");
    SculptResult wreck;
    wreck.fallen = {{PropKind::Wreck, {3, 50, 3}}, {PropKind::Machine, {9, 50, 1}}, {PropKind::Tree, {}}};
    require(!scavenger.collect(wreck).empty() && scavenger.amount(Item::Scrap) >= 5.0 && scavenger.amount(Item::Electronics) >= 2.0, "wrecks and machines hold parts");
    require(scavenger.useMedkit() == "YOU ARE NOT HURT" && scavenger.amount(Item::Medkit) == 10.0, "medkits are not wasted");
    scavenger.damage(80);
    scavenger.useMedkit();
    require(close(scavenger.state().health, 70.0) && scavenger.amount(Item::Medkit) == 9.0, "medkits heal");
    for (const auto& recipe : Recipes) {
        Player builder = at(0, 53, 0);
        require(!builder.canCraft(recipe), "recipes need ingredients");
        for (const auto& need : recipe.needs) builder.amount(need.item) += need.amount;
        builder.craft(recipe);
        require(builder.amount(recipe.result) == 1.0 && !builder.canCraft(recipe), "recipes use their ingredients once");
        builder.state().inventory.fill(200.0);
        builder.amount(recipe.result) = info(recipe.result).limit;
        builder.craft(recipe);
        require(builder.amount(recipe.result) == info(recipe.result).limit, "nothing is built beyond its limit");
    }
    scavenger.heal(100);
    scavenger.amount(Item::Plating) = 2.0;
    scavenger.damage(50);
    require(close(scavenger.state().health, 65.0), "plating absorbs damage");
    const auto leap = [&](double thrusters) {
        Player jumper = at(-12, 50, 12);
        jumper.amount(Item::Thrusters) = thrusters;
        run(jumper, world, {}, 0.5);
        double peak = 0.0;
        for (int i = 0; i < 240; ++i) { jumper.step(world, {0, 0, i < 10 || (i > 40 && i < 50) || (i > 70 && i < 80), false}, Tick); peak = std::max(peak, jumper.state().y); }
        return peak;
    };
    require(leap(0) < 52.0 && leap(1) > 52.4 && leap(1) < 54.0, "thrusters allow exactly one jump in midair");
}
