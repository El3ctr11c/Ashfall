#include "ashfall/player.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("player: ") + message);
}
bool close(double a, double b, double tolerance = 1.0e-4) {
    return std::abs(a - b) <= tolerance;
}
std::size_t slot(ashfall::Block block) { return static_cast<std::size_t>(block); }
struct TempSave {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("ashfall-player-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sqlite");
    ~TempSave() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        std::filesystem::remove(path.string() + "-wal", ignored);
        std::filesystem::remove(path.string() + "-shm", ignored);
    }
};

ashfall::Player makePlayer(double x, double z, float yaw = -90.0F) {
    ashfall::PlayerState state;
    state.x = x;
    state.y = 81.0;
    state.z = z;
    state.yaw = yaw;
    return ashfall::Player(state);
}
} // namespace

void testPlayer() {
    using namespace ashfall;
    TempSave temporary;
    SaveStore store(temporary.path, 105);
    World world(store, 2, 1);
    world.loadSpawn(8.5, 8.5);
    for (int z = 0; z < ChunkSize; ++z) {
        for (int x = 0; x < ChunkSize; ++x) {
            world.setBlock({x, 80, z}, Block::Stone);
            for (int y = 81; y < 89; ++y) world.setBlock({x, y, z}, Block::Air);
        }
    }

    Player player = makePlayer(8.5, 8.5);
    require(close(player.direction().z, -1.0) && close(player.direction().x, 0.0), "default facing direction");
    player.look(0, -10000, 0.1);
    require(close(player.state().pitch, 89.0), "pitch clamp");
    player.look(std::numeric_limits<double>::quiet_NaN(), 0, 0.1);
    require(close(player.state().pitch, 89.0), "reject nonfinite mouse input");
    player.state().pitch = 0;
    for (int i = 0; i < 30; ++i) player.step(world, {}, 1.0 / 120.0);
    require(player.grounded() && close(player.state().y, 81.0), "gravity settles on voxel floor");

    double apex = player.state().y;
    player.step(world, {0, 0, true, false}, 1.0 / 120.0);
    for (int i = 0; i < 180; ++i) {
        player.step(world, {}, 1.0 / 120.0);
        apex = std::max(apex, player.state().y);
    }
    require(apex > 82.0, "jump raises player");
    require(player.grounded() && close(player.state().y, 81.0), "jump lands without penetrating floor");

    Player cardinal = makePlayer(3.5, 8.5);
    Player diagonal = makePlayer(3.5, 8.5);
    for (int i = 0; i < 30; ++i) {
        cardinal.step(world, {1, 0, false, false}, 1.0 / 120.0);
        diagonal.step(world, {1, 1, false, false}, 1.0 / 120.0);
    }
    const double cardinalDistance = 8.5 - cardinal.state().z;
    const double diagonalDistance = std::hypot(diagonal.state().x - 3.5, diagonal.state().z - 8.5);
    require(close(cardinalDistance, diagonalDistance), "diagonal input must not increase movement speed");

    for (int y = 81; y < 84; ++y) {
        for (int z = 6; z <= 10; ++z) world.setBlock({10, y, z}, Block::Stone);
    }
    player = makePlayer(8.5, 8.5, 0.0F);
    for (int i = 0; i < 120; ++i) player.step(world, {1, 0, false, true}, 1.0 / 120.0);
    require(close(player.state().x, 9.7), "sprinting cannot tunnel through wall");

    for (int z = 3; z <= 5; ++z) {
        for (int x = 3; x <= 5; ++x) world.setBlock({x, 83, z}, Block::Stone);
    }
    Player underCeiling = makePlayer(4.5, 4.5);
    underCeiling.step(world, {}, 1.0 / 120.0);
    underCeiling.step(world, {0, 0, true, false}, 1.0 / 120.0);
    for (int i = 0; i < 60; ++i) {
        underCeiling.step(world, {}, 1.0 / 120.0);
        require(underCeiling.state().y + Player::Height <= 83.00001, "jump cannot penetrate ceiling");
    }
    Player falling = makePlayer(12.5, 12.5);
    falling.state().y = 90.0;
    for (int i = 0; i < 40; ++i) falling.step(world, {}, 0.1);
    require(close(falling.state().y, 81.0) && falling.grounded(), "high-speed fall cannot tunnel through floor");
    Player boundary = makePlayer(15.0, 12.5, 0.0F);
    for (int i = 0; i < 120; ++i) boundary.step(world, {1, 0, false, true}, 1.0 / 120.0);
    require(boundary.state().x <= 15.70001, "unloaded chunks are movement barriers");

    player = makePlayer(8.5, 8.5);
    require(world.setBlock({8, 82, 5}, Block::Grass), "install mining target");
    auto hit = raycast(world, player.eye(), player.direction());
    require(hit && hit->block == BlockPos{8, 82, 5} && hit->adjacent == BlockPos{8, 82, 6}, "DDA face and adjacency");
    require(close(hit->distance, 2.5), "DDA distance");
    require(!raycast(world, player.eye(), player.direction(), 2.4), "ray reach is bounded");
    require(!raycast(world, player.eye(), glm::dvec3(0.0)), "zero direction is rejected");
    require(!raycast(world, {15.5, 86.5, 12.5}, {1, 0, 0}), "ray cannot select unloaded barrier");
    player.mine(world, hit, true, 0.05);
    require(player.miningProgress() > 0.0F && player.miningProgress() < 1.0F, "mining takes material-dependent time");
    world.setBlock({8, 82, 5}, Block::Stone);
    hit = raycast(world, player.eye(), player.direction());
    player.mine(world, hit, true, 0.05);
    require(close(player.miningProgress(), 0.05 / info(Block::Stone).hardness),
            "changing the target material resets mining progress");
    world.setBlock({8, 82, 5}, Block::Grass);
    hit = raycast(world, player.eye(), player.direction());
    player.mine(world, hit, false, 0.05);
    require(player.miningProgress() == 0.0F, "releasing mining resets progress");
    for (int i = 0; i < 100 && world.block(8, 82, 5) != Block::Air; ++i) player.mine(world, hit, true, 0.1);
    require(world.block(8, 82, 5) == Block::Air, "mining removes terrain");
    require(player.state().inventory[slot(Block::Dirt)] == 1, "mining grass collects exactly one dirt");
    player.mine(world, hit, true, 0.1);
    require(player.state().inventory[slot(Block::Dirt)] == 1, "stale mining hit cannot duplicate resource");

    world.setBlock({8, 82, 5}, Block::Stone);
    hit = raycast(world, player.eye(), player.direction());
    player.state().selected = 0;
    require(!player.place(world, hit).empty(), "placement reports result");
    require(world.block(8, 82, 6) == Block::Dirt && player.state().inventory[slot(Block::Dirt)] == 0,
            "placement consumes one inventory item");
    player.place(world, raycast(world, player.eye(), player.direction()));
    require(world.block(8, 82, 7) == Block::Air, "empty inventory cannot place a block");
    player.state().inventory[slot(Block::Dirt)] = 3;
    player.place(world, raycast(world, player.eye(), player.direction()));
    require(world.block(8, 82, 7) == Block::Dirt, "second building layer");
    player.place(world, raycast(world, player.eye(), player.direction()));
    require(world.block(8, 82, 8) == Block::Air && player.state().inventory[slot(Block::Dirt)] == 2,
            "player overlap rejects placement without consuming inventory");

    world.setBlock({8, 82, 7}, Block::Air);
    world.setBlock({8, 82, 6}, Block::Air);
    player.state().inventory[slot(Block::Stone)] = std::numeric_limits<std::uint32_t>::max();
    hit = raycast(world, player.eye(), player.direction());
    for (int i = 0; i < 100; ++i) player.mine(world, hit, true, 0.1);
    require(world.block(8, 82, 5) == Block::Stone, "full inventory does not destroy target or wrap count");

    player.state().inventory[slot(Block::Log)] = 1;
    player.craftPlanks();
    require(player.state().inventory[slot(Block::Log)] == 0 && player.state().inventory[slot(Block::Planks)] == 4,
            "log-to-planks recipe");
    const auto inventoryBeforeFailedCraft = player.state().inventory;
    player.craftPlanks();
    player.craftGlass();
    require(player.state().inventory == inventoryBeforeFailedCraft, "failed recipes are atomic");
    player.state().inventory[slot(Block::Sand)] = 2;
    player.state().inventory[slot(Block::Ore)] = 1;
    player.craftGlass();
    require(player.state().inventory[slot(Block::Sand)] == 0 && player.state().inventory[slot(Block::Ore)] == 0 &&
            player.state().inventory[slot(Block::Glass)] == 1, "glass recipe consumes inputs");
    player.state().inventory[slot(Block::Planks)] = std::numeric_limits<std::uint32_t>::max() - 2;
    player.state().inventory[slot(Block::Log)] = 1;
    player.craftPlanks();
    require(player.state().inventory[slot(Block::Log)] == 1, "crafting overflow preserves inputs");

    for (int y = 1; y <= 3; ++y) world.setBlock({14, y, 14}, Block::Air);
    Player bedrockMiner = makePlayer(14.5, 14.5);
    bedrockMiner.state().y = 1.0;
    bedrockMiner.state().pitch = -89.0F;
    const auto bedrockHit = raycast(world, bedrockMiner.eye(), bedrockMiner.direction());
    require(bedrockHit && bedrockHit->material == Block::Bedrock, "bedrock ray selection");
    for (int i = 0; i < 100; ++i) bedrockMiner.mine(world, bedrockHit, true, 0.1);
    require(world.block(14, 0, 14) == Block::Bedrock && bedrockMiner.miningProgress() == 0.0F,
            "bedrock is indestructible");

    world.save(player.state());
    {
        SaveStore reopened(temporary.path, 999);
        const auto savedPlayer = reopened.loadPlayer();
        require(savedPlayer && savedPlayer->inventory == player.state().inventory,
                "gameplay inventory survives save and reopen");
        World savedWorld(reopened, 2, 1);
        savedWorld.loadSpawn(8.5, 8.5);
        require(savedWorld.block(8, 82, 5) == Block::Stone && savedWorld.block(8, 82, 6) == Block::Air,
                "gameplay edits survive save and regenerate");
    }

    world.loadSpawn(-8.5, -8.5);
    for (int z = -13; z <= -8; ++z) world.setBlock({-9, 86, z}, Block::Air);
    world.setBlock({-9, 86, -12}, Block::Stone);
    const auto negativeHit = raycast(world, {-8.5, 86.5, -8.5}, {0, 0, -1});
    require(negativeHit && negativeHit->block == BlockPos{-9, 86, -12} &&
            negativeHit->adjacent == BlockPos{-9, 86, -11} && close(negativeHit->distance, 2.5),
            "DDA uses floor coordinates in negative chunks");
}
