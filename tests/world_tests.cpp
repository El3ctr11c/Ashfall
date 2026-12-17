#include "ashfall/world.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>

namespace {
using namespace ashfall;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expectFailure(const std::function<void()>& operation, const char* message) {
    bool failed = false;
    try { operation(); } catch (const std::exception&) { failed = true; }
    require(failed, message);
}

struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("ashfall-world-tests-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

void rawSql(const std::filesystem::path& path, const char* sql) {
    sqlite3* db = nullptr;
    if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        throw std::runtime_error("Test could not open SQLite fixture");
    }
    const int status = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db);
    require(status == SQLITE_OK, "Test could not modify SQLite fixture");
}

std::unordered_map<ChunkPos, Mesh, ChunkHash> settle(World& world, double x, double z,
                                                  std::size_t expected = 9) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    std::unordered_map<ChunkPos, Mesh, ChunkHash> meshes;
    for (;;) {
        world.update(x, z);
        for (auto& update : world.takeMeshUpdates()) meshes.insert_or_assign(update.pos, std::move(update.mesh));
        const auto stats = world.stats();
        require(stats.pending <= 4, "Streaming work queue exceeded its bound");
        if (stats.resident >= expected && stats.pending == 0) return meshes;
        require(std::chrono::steady_clock::now() < deadline, "World streaming did not settle before its deadline");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
} // namespace

void testWorld() {
    using namespace ashfall;
    TemporaryDirectory temporary;
    const auto savePath = temporary.path / "persistence.sqlite";
    PlayerState player;
    player.x = -15.25;
    player.y = 42.5;
    player.z = 16.75;
    player.yaw = 174.0F;
    player.pitch = -21.0F;
    player.selected = 3;
    player.dayTime = 0.875;
    player.health = 41.5;
    player.inventory[static_cast<std::size_t>(Block::Dirt)] = 37;
    player.inventory[static_cast<std::size_t>(Block::Planks)] = 12;
    const std::vector<Edit> changes = {
        {{-1, 3, 0}, Block::Ore}, {{15, 65, 0}, Block::Planks},
        {{16, 65, 0}, Block::Glass}, {{10, 70, 10}, Block::Air}
    };
    {
        SaveStore save(savePath, 12345);
        require(save.seed() == 12345, "New save did not preserve the requested seed");
        require(!save.loadPlayer(), "New save unexpectedly contained a player");
        save.save(changes, player);
        require(save.loadEdits({0, 0}).size() == changes.size(), "Save halo query missed boundary edits");
        require(save.loadEdits({-1, 0}).size() == 1, "Negative column lookup is incorrect");
        auto invalidPlayer = player;
        invalidPlayer.x = std::numeric_limits<double>::infinity();
        expectFailure([&] { save.save(changes, invalidPlayer); }, "Non-finite player position was accepted");
        const std::vector<Edit> invalid = {{{0, 0, 0}, Block::Air}};
        expectFailure([&] { save.save(invalid, player); }, "Bedrock edit was accepted");
    }
    {
        SaveStore save(savePath, 99999);
        require(save.seed() == 12345, "Opening a save replaced its original seed");
        const auto loaded = save.loadPlayer();
        require(loaded.has_value(), "Saved player was lost");
        require(loaded->x == player.x && loaded->y == player.y && loaded->z == player.z &&
                loaded->yaw == player.yaw && loaded->pitch == player.pitch &&
                loaded->selected == player.selected && loaded->dayTime == player.dayTime && loaded->health == player.health &&
                loaded->inventory == player.inventory, "Player checkpoint did not round-trip");
        const std::vector<Edit> replace = {{{15, 65, 0}, Block::Air}};
        save.save(replace, player);
        const auto edits = save.loadEdits({0, 0});
        require(edits.size() == changes.size(), "Repeated voxel edits were not coalesced");
        require(std::any_of(edits.begin(), edits.end(), [](const Edit& edit) {
            return edit.pos == BlockPos{15, 65, 0} && edit.block == Block::Air;
        }), "Air edit was not persisted");
    }
    // Fail after voxel writes have started: the whole checkpoint must roll back,
    // keeping terrain and inventory from describing different moments in time.
    rawSql(savePath,
        "CREATE TRIGGER reject_inventory BEFORE INSERT ON inventory WHEN NEW.block=3 "
        "BEGIN SELECT RAISE(ABORT,'injected checkpoint failure'); END");
    {
        SaveStore save(savePath, 0);
        auto changedPlayer = player;
        changedPlayer.inventory[static_cast<std::size_t>(Block::Dirt)] = 999;
        const std::vector<Edit> changedTerrain = {{{15, 65, 0}, Block::Stone}};
        expectFailure([&] { save.save(changedTerrain, changedPlayer); }, "Injected SQLite write error was ignored");
        require(save.loadPlayer()->inventory == player.inventory, "Failed checkpoint partially changed inventory");
        const auto edits = save.loadEdits({0, 0});
        require(std::any_of(edits.begin(), edits.end(), [](const Edit& edit) {
            return edit.pos == BlockPos{15, 65, 0} && edit.block == Block::Air;
        }), "Failed checkpoint partially changed terrain");
    }
    rawSql(savePath, "DROP TRIGGER reject_inventory");

    const auto streamPath = temporary.path / "streaming.sqlite";
    {
        SaveStore save(streamPath, 8128);
        World world(save, 1, 1);
        world.loadSpawn(0.5, 0.5);
        require(world.loaded(0, 0), "Spawn column was not immediately available");
        require(world.block(17, 90, 0) == Block::Bedrock, "Unloaded terrain must block movement");
        require(world.block(0, -1, 0) == Block::Bedrock && world.block(0, WorldHeight, 0) == Block::Air,
                "Vertical world boundaries are incorrect");
        require(!world.setBlock({0, 0, 0}, Block::Air), "World allowed removal of bedrock");
        world.update(0.5, 0.5); // Begin generation before modifying a shared halo.
        require(world.setBlock({15, 90, 8}, Block::Planks), "Could not place a boundary block");
        settle(world, 0.5, 0.5);
        require(world.setBlock({16, 90, 8}, Block::Planks), "Could not place in the neighboring column");
        const auto meshes = settle(world, 0.5, 0.5);
        const auto neighbor = meshes.find({1, 0});
        require(neighbor != meshes.end(), "Boundary edit did not rebuild the neighbor mesh");
        const bool exposedSharedFace = std::any_of(neighbor->second.vertices.begin(), neighbor->second.vertices.end(),
            [](const Vertex& vertex) {
                return vertex.material == static_cast<std::uint8_t>(Block::Planks) && vertex.face == 0 &&
                       vertex.x == 0 && vertex.y >= 90 && vertex.y <= 91 && vertex.z >= 8 && vertex.z <= 9;
            });
        require(!exposedSharedFace, "Shared face remained visible after a cross-column edit");
        require(world.stats().dirtyEdits == 2, "World did not retain pending edits");

        world.update(1600.5, 1600.5);
        require(!world.loaded(0, 0), "Distant chunk was not unloaded");
        world.loadSpawn(0.5, 0.5);
        require(world.block(15, 90, 8) == Block::Planks, "Unsaved edit was lost on unload/reload");
        // Repeated edits while worker snapshots are in flight must preserve the latest value.
        for (int i = 0; i < 12; ++i) {
            world.setBlock({15, 90, 8}, i % 2 == 0 ? Block::Stone : Block::Glass);
            world.update(0.5, 0.5);
        }
        settle(world, 0.5, 0.5);
        require(world.block(15, 90, 8) == Block::Glass, "Stale worker result overwrote a recent edit");
        require(world.stats().dirtyEdits == 2, "Repeated edits grew the unsaved set");
        PlayerState checkpoint;
        checkpoint.inventory[static_cast<std::size_t>(Block::Glass)] = 5;
        world.save(checkpoint);
        require(world.stats().dirtyEdits == 0, "Committed edits stayed dirty");
        world.update(-1600.5, -1600.5);
        world.loadSpawn(0.5, 0.5);
        require(world.block(15, 90, 8) == Block::Glass, "Saved edit was lost on unload/reload");
        require(world.stats().pending <= 4, "Rapid travel exceeded the work queue bound");
    }
    {
        SaveStore save(streamPath, 0);
        World world(save, 1, 1);
        world.loadSpawn(0.5, 0.5);
        require(world.block(15, 90, 8) == Block::Glass, "Terrain checkpoint did not survive reopening");
        require(save.loadPlayer()->inventory[static_cast<std::size_t>(Block::Glass)] == 5,
                "Inventory checkpoint did not survive reopening");
    }

    {
        // A world from before health existed upgrades in place and leaves a usable copy.
        const auto oldPath = temporary.path / "version1.sqlite";
        std::filesystem::copy_file(savePath, oldPath);
        rawSql(oldPath, "ALTER TABLE player DROP COLUMN health; UPDATE metadata SET value=1 WHERE key='schema_version'");
        auto backupPath = oldPath;
        backupPath += ".v1-backup";
        for (int opening = 0; opening < 2; ++opening) {
            SaveStore upgraded(oldPath, 0);
            const auto loaded = upgraded.loadPlayer();
            require(upgraded.seed() == 12345 && loaded && loaded->health == 100.0 && loaded->x == player.x &&
                    loaded->inventory == player.inventory && upgraded.loadEdits({0, 0}).size() == changes.size(),
                    "Version 1 save lost data while upgrading");
            upgraded.save({}, *loaded);
        }
        require(std::filesystem::exists(backupPath), "Upgrade did not keep a backup");
        rawSql(backupPath, "SELECT x FROM player; UPDATE metadata SET value=value WHERE key='schema_version' AND value=1");
        SaveStore restored(backupPath, 0);
        require(restored.loadPlayer()->inventory == player.inventory, "Backup of a version 1 save is not usable");
    }
    rawSql(savePath, "UPDATE metadata SET value=999 WHERE key='schema_version'");
    expectFailure([&] { SaveStore future(savePath, 12345); }, "Future schema was accepted");
    rawSql(savePath, "UPDATE metadata SET value=2 WHERE key='schema_version'");
    rawSql(savePath, "UPDATE metadata SET value=999 WHERE key='generator_version'");
    expectFailure([&] { SaveStore incompatible(savePath, 12345); }, "Incompatible generator was accepted");
    rawSql(savePath, "UPDATE metadata SET value=1 WHERE key='generator_version'; DELETE FROM inventory WHERE block=3");
    expectFailure([&] { SaveStore corrupt(savePath, 12345); }, "Incomplete inventory was accepted");
    const auto unrelatedPath = temporary.path / "unrelated.sqlite";
    rawSql(unrelatedPath, "CREATE TABLE important_data(value INTEGER); INSERT INTO important_data VALUES(42)");
    expectFailure([&] { SaveStore unrelated(unrelatedPath, 0); }, "Unrecognized database schema was overwritten");
}
