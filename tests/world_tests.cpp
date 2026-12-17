#include "support.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <thread>

namespace {
using namespace ashfall;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(std::string("world: ") + message);
}
void expectFailure(const std::function<void()>& operation, const char* message) {
    bool failed = false;
    try { operation(); } catch (const std::exception&) { failed = true; }
    require(failed, message);
}
void rawSql(const std::filesystem::path& path, const char* sql) {
    sqlite3* db = nullptr;
    require(sqlite3_open(path.string().c_str(), &db) == SQLITE_OK, "fixture must open");
    const int status = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db);
    require(status == SQLITE_OK, "fixture must be modified");
}
void settle(World& world, double x, double z, std::size_t expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    for (;;) {
        world.update(x, z);
        (void)world.takeMeshUpdates();
        const auto stats = world.stats();
        require(stats.pending <= 4, "work queue must stay bounded");
        if (stats.resident >= expected && stats.pending == 0) return;
        require(std::chrono::steady_clock::now() < deadline, "streaming must settle");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
Brush digAt(glm::dvec3 center, double radius) { Brush b; b.center = center; b.radius = radius; return b; }
} // namespace

void testWorld() {
    TempDirectory temporary;
    const auto path = temporary.path / "save.sqlite";
    PlayerState player;
    player.x = -15.25; player.y = 42.5; player.z = 16.75; player.yaw = 174.0F; player.pitch = -21.0F;
    player.selected = 2; player.dayTime = 0.875; player.health = 41.5;
    player.inventory[static_cast<std::size_t>(Item::Soil)] = 37.25;
    player.inventory[static_cast<std::size_t>(Item::Charge)] = 2;
    player.beacons = {{1.5, 40, 2.5}, {-30.25, 33, 4}};
    const auto tag = static_cast<std::uint8_t>(static_cast<std::uint8_t>(Material::Soil) | Sample::EditedBit);
    const std::vector<ColumnRecord> terrain = {{{-1, 0}, {{editKey(15, 40, 0), {-60, tag}}, {editKey(3, 95, 15), {12, tag}}}}, {{4, 4}, {}}};
    {
        SaveStore save(path, 12345);
        require(save.seed() == 12345 && !save.loadPlayer(), "new save keeps its seed and has no player");
        save.save(terrain, player);
        auto invalid = player;
        invalid.x = std::numeric_limits<double>::infinity();
        expectFailure([&] { save.save({}, invalid); }, "non-finite player must be rejected");
        invalid = player;
        invalid.inventory[0] = -1.0;
        expectFailure([&] { save.save({}, invalid); }, "negative inventory must be rejected");
        const std::vector<ColumnRecord> bad = {{{0, 0}, {{editKey(0, 5, 0), {5, 0xFE}}}}};
        expectFailure([&] { save.save(bad, player); }, "unknown material must be rejected");
    }
    {
        SaveStore save(path, 99999);
        const auto loaded = save.loadPlayer();
        require(save.seed() == 12345 && loaded, "reopening must keep the original seed and player");
        require(loaded->x == player.x && loaded->y == player.y && loaded->z == player.z && loaded->yaw == player.yaw &&
                loaded->pitch == player.pitch && loaded->selected == player.selected && loaded->dayTime == player.dayTime &&
                loaded->health == player.health && loaded->inventory == player.inventory && loaded->beacons == player.beacons,
                "player must round-trip");
        const auto edits = save.loadColumn({-1, 0});
        require(edits.size() == 2 && edits[0].key == editKey(15, 40, 0) && edits[0].sample == terrain[0].edits[0].sample, "terrain must round-trip");
        require(save.loadColumn({0, 0}).empty() && save.loadColumn({4, 4}).empty(), "untouched columns have no edits");
    }
    // A checkpoint that fails halfway must leave terrain and inventory as they were.
    rawSql(path, "CREATE TRIGGER reject BEFORE INSERT ON inventory WHEN NEW.item=3 BEGIN SELECT RAISE(ABORT,'injected'); END");
    {
        SaveStore save(path, 0);
        auto changed = player;
        changed.inventory[0] = 1.0;
        const std::vector<ColumnRecord> other = {{{-1, 0}, {}}};
        expectFailure([&] { save.save(other, changed); }, "injected write error must surface");
        require(save.loadPlayer()->inventory == player.inventory && save.loadColumn({-1, 0}).size() == 2, "failed save must roll back");
    }
    rawSql(path, "DROP TRIGGER reject");

    const auto worldPath = temporary.path / "world.sqlite";
    glm::dvec3 pit;
    {
        SaveStore save(worldPath, 8128);
        World world(save, 1, 1);
        world.loadSpawn(8, 8);
        require(world.loaded(8, 8) && !world.loaded(24, 8), "only the spawn column loads synchronously");
        require(world.sample(40, 90, 0).solid() && !world.sculpt(digAt({40, 50, 0}, 2)).changed, "unloaded ground is solid and cannot be dug");

        const auto surface = raycast(world, {15.5, 94, 8}, {0, -1, 0}, 94);
        require(surface && surface->normal.y > 0.2, "downward ray must find the ground");
        require(std::abs(world.field(surface->position).density) < 0.05, "ray must stop at the surface");
        pit = surface->position;
        world.update(8, 8); // neighbors are being generated while this edit lands
        const auto early = raycast(world, {14, 94, 3}, {0, -1, 0}, 94);
        require(early && world.sculpt(digAt(early->position - glm::dvec3(0, 1, 0), 2)).changed, "loaded ground can be dug while neighbors load");
        settle(world, 8, 8, 9);
        require(!world.solid(early->position - glm::dvec3(0, 1, 0)), "streaming must not undo an edit");
        const auto dug = world.sculpt(digAt(pit, 3));
        require(dug.changed && dug.soil > 20.0 && dug.soil < 115.0, "digging must yield a plausible volume");
        require(!world.solid(pit - glm::dvec3(0, 2, 0)) && world.solid(pit - glm::dvec3(0, 4.5, 0)), "pit must match the brush");
        require(!world.sculpt(digAt(pit, 3)).changed, "digging open air must do nothing");
        settle(world, 8, 8, 9);
        // The pit crosses a border, so both columns must agree on every shared sample.
        for (int y = 1; y < WorldHeight; ++y) for (int z = 0; z < 16; ++z) {
            require(std::abs(world.field({16.0 - 1e-9, y, z}).density - world.field({16.0, y, z}).density) < 1.0e-6, "edited border must match on both sides");
        }

        // Refilling costs what was dug and never returns ore.
        Brush fill = digAt(pit, 3);
        fill.mode = SculptMode::Raise;
        fill.soil = 5.0;
        const auto limited = world.sculpt(fill);
        require(limited.soil < 0.0 && limited.soil >= -5.0, "raising must respect the soil supply");
        fill.soil = 1.0e9;
        world.sculpt(fill);
        const auto again = world.sculpt(digAt(pit, 3));
        require(again.soil > 0.0 && again.iron == 0.0 && again.crystal == 0.0, "refilled ground must be plain soil");

        Brush floor = digAt({8, 1, 8}, 6);
        world.sculpt(floor);
        require(world.sample(8, 1, 8).solid(), "bedrock must not be dug");
        require(!world.sculpt(digAt({std::nan(""), 0, 0}, 2)).changed, "non-finite brush must be ignored");

        world.update(1600, 1600);
        require(!world.loaded(8, 8), "distant columns must unload");
        world.loadSpawn(8, 8);
        require(!world.solid(pit - glm::dvec3(0, 2, 0)), "unsaved digging must survive unloading");
        world.save(PlayerState{});
        require(world.stats().dirtyEdits == 0, "saved edits must be clean");
        world.update(-1600, -1600);
        world.loadSpawn(8, 8);
        settle(world, 8, 8, 9);
        world.sculpt(digAt(pit - glm::dvec3(0, 3, 0), 2));
        world.save(PlayerState{}); // rewrites the column: earlier edits must be kept
    }
    {
        SaveStore save(worldPath, 0);
        World world(save, 1, 1);
        world.loadSpawn(8, 8);
        require(!world.solid(pit - glm::dvec3(0, 1.5, 0)) && !world.solid(pit - glm::dvec3(0, 4, 0)), "digging must survive reopening");
        // Continuous digging still delivers meshes instead of waiting for a pause.
        settle(world, 8, 8, 9);
        std::size_t delivered = 0;
        for (int i = 0; i < 100; ++i) {
            Brush b = digAt(pit - glm::dvec3(0, 4 + i * 0.08, 0), 2);
            b.rate = 0.3;
            world.sculpt(b);
            world.update(8, 8);
            delivered += world.takeMeshUpdates().size();
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        require(delivered >= 10, "sculpting must update the visible ground continuously");
    }

    rawSql(path, "UPDATE metadata SET value=999 WHERE key='generator_version'");
    expectFailure([&] { SaveStore s(path, 0); }, "incompatible generator must be rejected");
    rawSql(path, "UPDATE metadata SET value=3 WHERE key='generator_version'; UPDATE columns SET edits=x'0000ff' WHERE cx=-1");
    { SaveStore s(path, 0); expectFailure([&] { (void)s.loadColumn({-1, 0}); }, "damaged terrain must be reported"); }
    rawSql(path, "DELETE FROM inventory WHERE item=3");
    expectFailure([&] { SaveStore s(path, 0); }, "incomplete inventory must be rejected");
    // A world from before ruins is backed up, keeps its explored land, and gains the new items.
    const auto older = temporary.path / "older.sqlite";
    { SaveStore s(older, 420); s.save(terrain, player); }
    rawSql(older, "DROP TABLE settled; DELETE FROM inventory WHERE item>4; UPDATE metadata SET value=3 WHERE key='schema_version'; UPDATE metadata SET value=2 WHERE key='generator_version'");
    {
        SaveStore s(older, 0);
        const auto upgraded = s.loadPlayer();
        auto armed = player.inventory;
        armed[static_cast<std::size_t>(Item::Revolver)] = 1.0; // everyone gets one
        require(upgraded && upgraded->inventory == armed && upgraded->beacons == player.beacons, "upgrade must keep the player");
        require(s.loadColumn({-1, 0}).size() == 2, "upgrade must keep terrain edits");
        const auto& settled = s.settled();
        require(std::find(settled.begin(), settled.end(), glm::ivec2(-1, 0)) != settled.end() &&
                std::find(settled.begin(), settled.end(), glm::ivec2(2, 2)) != settled.end(), "edited columns must count as settled");
    }
    require(std::filesystem::exists(older.string() + ".v3-backup"), "upgrade must leave a backup");
    { SaveStore s(older, 0); require(!s.settled().empty(), "settled land must survive reopening"); }
    require(!std::filesystem::exists(older.string() + ".v3-backup2"), "an upgrade happens only once");
    // A world from before guns keeps everything and gains a revolver.
    const auto unarmed = temporary.path / "unarmed.sqlite";
    { SaveStore s(unarmed, 420); s.save(terrain, player); }
    rawSql(unarmed, "DELETE FROM inventory WHERE item>10; UPDATE metadata SET value=4 WHERE key='schema_version'");
    {
        SaveStore s(unarmed, 0);
        const auto upgraded = s.loadPlayer();
        require(upgraded && upgraded->inventory[static_cast<std::size_t>(Item::Revolver)] == 1.0 && upgraded->inventory[static_cast<std::size_t>(Item::Shotgun)] == 0.0 &&
                upgraded->inventory[1] == player.inventory[1] && s.loadColumn({-1, 0}).size() == 2 && s.settled().empty(), "guns must be added without touching the world");
    }
    require(std::filesystem::exists(unarmed.string() + ".v4-backup"), "the older world must be backed up");

    // Searching removes a prop for good without reshaping the ground.
    const auto lootPath = temporary.path / "loot.sqlite";
    {
        SaveStore s(lootPath, 420);
        World world(s, 1, 1);
        std::optional<World::Find> found;
        for (const auto& ruin : world.terrain().ruins(-400, -400, 400, 400)) {
            world.loadSpawn(ruin.base.x, ruin.base.z);
            if ((found = world.find(ruin.base, {1, 0, 0}, 6.0))) break;
        }
        require(found.has_value(), "a ruin must hold something searchable");
        const double before = world.field(found->position).density;
        const auto taken = world.take(*found);
        require(!taken.fallen.empty() && taken.fallen[0].kind == found->kind && taken.soil == 0.0, "searching must yield the prop");
        require(world.field(found->position).density == before, "searching must not move the ground");
        world.save(PlayerState{});
        const auto again = world.find(found->position, {1, 0, 0}, 0.5);
        require(!again, "a searched prop must be gone");
        World reopened(s, 1, 1);
        reopened.loadSpawn(found->position.x, found->position.z);
        require(!reopened.find(found->position, {1, 0, 0}, 0.5), "a searched prop must stay gone after reloading");
    }
    const auto blocks = temporary.path / "blocks.sqlite";
    rawSql(blocks, "CREATE TABLE metadata(key TEXT PRIMARY KEY,value INTEGER NOT NULL); INSERT INTO metadata VALUES"
                   "('schema_version',2),('generator_version',1),('seed',420); CREATE TABLE edits(x INTEGER)");
    const auto size = std::filesystem::file_size(blocks);
    const auto written = std::filesystem::last_write_time(blocks);
    expectFailure([&] { SaveStore s(blocks, 0); }, "block worlds must be refused");
    require(std::filesystem::file_size(blocks) == size && std::filesystem::last_write_time(blocks) == written, "block worlds must stay untouched");
}
