#include "ashfall/persistence.hpp"
#include "ashfall/terrain.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <set>
#include <string>
#include <utility>

namespace ashfall {
namespace {
// Versions 1 and 2 belonged to the block world, which this build cannot open.
// Version 3 was the first smooth world; it is upgraded in place after a backup.
constexpr std::int64_t SchemaVersion = 5;
constexpr double InventoryLimit = 1.0e9;

[[noreturn]] void databaseError(sqlite3* db, const std::string& operation) {
    throw std::runtime_error(operation + ": " + sqlite3_errmsg(db));
}

void execute(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
        databaseError(db, "Save database operation failed");
    }
}

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            databaseError(db, "Cannot read save schema");
        }
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    sqlite3_stmt* get() const { return stmt_; }
    void integer(int parameter, std::int64_t value) {
        if (sqlite3_bind_int64(stmt_, parameter, value) != SQLITE_OK) {
            databaseError(db_, "Cannot bind save value");
        }
    }
    void real(int parameter, double value) {
        if (sqlite3_bind_double(stmt_, parameter, value) != SQLITE_OK) {
            databaseError(db_, "Cannot bind player value");
        }
    }
    bool row() {
        const int status = sqlite3_step(stmt_);
        if (status == SQLITE_ROW) return true;
        if (status == SQLITE_DONE) return false;
        databaseError(db_, "Cannot read or write save database");
    }
    void reset() {
        if (sqlite3_reset(stmt_) != SQLITE_OK || sqlite3_clear_bindings(stmt_) != SQLITE_OK) {
            databaseError(db_, "Cannot reset save statement");
        }
    }
private:
    sqlite3* db_;
    sqlite3_stmt* stmt_ = nullptr;
};

std::int64_t readInteger(sqlite3_stmt* statement, int column) {
    if (sqlite3_column_type(statement, column) != SQLITE_INTEGER) {
        throw std::runtime_error("Save contains an invalid integer field");
    }
    return sqlite3_column_int64(statement, column);
}

double readReal(sqlite3_stmt* statement, int column) {
    const int type = sqlite3_column_type(statement, column);
    if (type != SQLITE_FLOAT && type != SQLITE_INTEGER) {
        throw std::runtime_error("Save contains an invalid numeric field");
    }
    const double value = sqlite3_column_double(statement, column);
    if (!std::isfinite(value)) throw std::runtime_error("Save contains a non-finite player value");
    return value;
}

void validatePlayer(const PlayerState& player) {
    if (!std::isfinite(player.x) || !std::isfinite(player.y) || !std::isfinite(player.z) ||
        !std::isfinite(player.yaw) || !std::isfinite(player.pitch) || !std::isfinite(player.dayTime) ||
        player.x < -WorldLimit || player.x >= WorldLimit ||
        player.z < -WorldLimit || player.z >= WorldLimit ||
        player.y < 0.0 || player.y > WorldHeight + 256.0 ||
        player.pitch < -90.0F || player.pitch > 90.0F ||
        std::abs(player.yaw) > 360.0F ||
        !std::isfinite(player.health) || player.health < 0.0 || player.health > 100.0 ||
        player.dayTime < 0.0 || player.dayTime >= 1.0 ||
        player.selected < 0 || player.selected >= ToolCount || player.beacons.size() > BeaconLimit ||
        std::any_of(player.inventory.begin(), player.inventory.end(),
                    [](double amount) { return !(amount >= 0.0 && amount <= InventoryLimit); }) ||
        std::any_of(player.beacons.begin(), player.beacons.end(), [](glm::dvec3 p) {
            return !(std::abs(p.x) < WorldLimit && std::abs(p.z) < WorldLimit && p.y >= 0.0 && p.y <= WorldHeight);
        })) {
        throw std::runtime_error("Save contains an out-of-range player state");
    }
}

// Column blobs hold four bytes per sample: key (little endian), density, tag.
constexpr std::size_t EditBytes = 4;

SampleEdit decodeEdit(const std::uint8_t* bytes) {
    SampleEdit edit;
    edit.key = static_cast<std::uint16_t>(bytes[0] | bytes[1] << 8);
    edit.sample = {static_cast<std::int8_t>(bytes[2]), bytes[3]};
    return edit;
}

void validateEdit(const SampleEdit& edit) {
    if (edit.key >= EditKeys || !edit.sample.edited() || (edit.sample.tag & 0x7fU) >= MaterialCount || edit.sample.density == -128) {
        throw std::runtime_error("Save contains an invalid terrain edit");
    }
}

void validateColumn(ChunkPos pos) {
    if (pos.x < -WorldLimit / ChunkSize || pos.x >= WorldLimit / ChunkSize ||
        pos.z < -WorldLimit / ChunkSize || pos.z >= WorldLimit / ChunkSize) {
        throw std::runtime_error("Save column is outside the world bounds");
    }
}

std::int64_t metadata(sqlite3* db, const char* key) {
    Statement query(db, "SELECT value FROM metadata WHERE key=?1");
    sqlite3_bind_text(query.get(), 1, key, -1, SQLITE_STATIC);
    if (!query.row()) throw std::runtime_error(std::string("Save is missing metadata: ") + key);
    return readInteger(query.get(), 0);
}

// A copy of the world as it was, beside the save.
void backUp(sqlite3* db, const std::filesystem::path& path, std::int64_t schema) {
    const std::string suffix = ".v" + std::to_string(schema) + "-backup";
    auto backup = path;
    backup += suffix;
    for (int i = 2; std::filesystem::exists(backup); ++i) {
        backup = path;
        backup += suffix + std::to_string(i);
    }
    Statement copy(db, "VACUUM INTO ?1"); // includes anything still in the write-ahead log
    const auto utf8 = backup.u8string();
    sqlite3_bind_text(copy.get(), 1, reinterpret_cast<const char*>(utf8.c_str()), -1, SQLITE_TRANSIENT);
    copy.row();
}

// Adds new item slots and records where this world was already explored, so the ground
// under old digging and beacons keeps its shape when ruins appear everywhere else.
void upgradeFrom3(sqlite3* db) {
    std::set<std::pair<int, int>> cells;
    const auto mark = [&cells](double x, double z) {
        if (!(std::abs(x) <= WorldLimit && std::abs(z) <= WorldLimit)) return;
        cells.emplace(static_cast<int>(std::floor(x / Terrain::SettledCell)), static_cast<int>(std::floor(z / Terrain::SettledCell)));
    };
    for (const char* sql : {"SELECT x,z FROM player", "SELECT x,z FROM beacons"}) {
        Statement query(db, sql);
        while (query.row()) mark(readReal(query.get(), 0), readReal(query.get(), 1));
    }
    {
        Statement query(db, "SELECT cx,cz FROM columns");
        while (query.row()) mark(static_cast<double>(readInteger(query.get(), 0)) * ChunkSize + 8.0, static_cast<double>(readInteger(query.get(), 1)) * ChunkSize + 8.0);
    }
    execute(db, "BEGIN IMMEDIATE");
    try {
        execute(db, "CREATE TABLE settled(cx INTEGER NOT NULL,cz INTEGER NOT NULL,PRIMARY KEY(cx,cz))");
        Statement insert(db, "INSERT INTO settled(cx,cz) VALUES(?1,?2)");
        for (const auto& [x, z] : cells) { insert.integer(1, x); insert.integer(2, z); insert.row(); insert.reset(); }
        execute(db, "INSERT INTO inventory(item,amount) SELECT value,0 FROM (SELECT 5 AS value UNION SELECT 6 UNION SELECT 7 UNION SELECT 8 "
                    "UNION SELECT 9 UNION SELECT 10) WHERE EXISTS(SELECT 1 FROM player);"
                    "UPDATE metadata SET value=4 WHERE key='schema_version'; UPDATE metadata SET value=3 WHERE key='generator_version'");
        execute(db, "COMMIT");
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

// Adds the guns; everyone gets a revolver.
void upgradeFrom4(sqlite3* db) {
    execute(db, "BEGIN IMMEDIATE");
    try {
        execute(db, "INSERT INTO inventory(item,amount) SELECT value,value=11 FROM (SELECT 11 AS value UNION SELECT 12 UNION SELECT 13 "
                    "UNION SELECT 14 UNION SELECT 15) WHERE EXISTS(SELECT 1 FROM player);"
                    "UPDATE metadata SET value=5 WHERE key='schema_version'");
        execute(db, "COMMIT");
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

} // namespace

struct SaveStore::Impl {
    sqlite3* db = nullptr;
    std::vector<glm::ivec2> settled;
    std::uint32_t seed{};
    ~Impl() { if (db) sqlite3_close_v2(db); }
};

SaveStore::SaveStore(const std::filesystem::path& path, std::uint32_t requestedSeed)
    : impl_(std::make_unique<Impl>()) {
    if (path.empty()) throw std::runtime_error("Save path must not be empty");
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
    const auto utf8 = path.u8string();
    const std::string filename(utf8.begin(), utf8.end());
    if (sqlite3_open_v2(filename.c_str(), &impl_->db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX,
                        nullptr) != SQLITE_OK) {
        databaseError(impl_->db, "Cannot open world save");
    }
    sqlite3_busy_timeout(impl_->db, 1000);

    // Inspect version metadata before changing journal mode or any user tables.
    Statement tables(impl_->db,
        "SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'");
    if (!tables.row()) throw std::runtime_error("Cannot inspect save database");
    const auto count = readInteger(tables.get(), 0);
    tables.row();
    if (count == 0) {
        execute(impl_->db, "BEGIN IMMEDIATE");
        try {
            execute(impl_->db,
                "CREATE TABLE metadata(key TEXT PRIMARY KEY,value INTEGER NOT NULL);"
                "CREATE TABLE columns(cx INTEGER NOT NULL,cz INTEGER NOT NULL,edits BLOB NOT NULL,PRIMARY KEY(cx,cz));"
                "CREATE TABLE player(id INTEGER PRIMARY KEY CHECK(id=1),x REAL NOT NULL,y REAL NOT NULL,"
                "z REAL NOT NULL,yaw REAL NOT NULL,pitch REAL NOT NULL,selected INTEGER NOT NULL,"
                "day_time REAL NOT NULL,health REAL NOT NULL);"
                "CREATE TABLE inventory(item INTEGER PRIMARY KEY,amount REAL NOT NULL);"
                "CREATE TABLE beacons(id INTEGER PRIMARY KEY,x REAL NOT NULL,y REAL NOT NULL,z REAL NOT NULL);"
                "CREATE TABLE settled(cx INTEGER NOT NULL,cz INTEGER NOT NULL,PRIMARY KEY(cx,cz));");
            Statement insert(impl_->db, "INSERT INTO metadata(key,value) VALUES(?1,?2)");
            const char* keys[] = {"schema_version", "generator_version", "seed"};
            const std::int64_t values[] = {SchemaVersion, GeneratorVersion, requestedSeed};
            for (int i = 0; i < 3; ++i) {
                sqlite3_bind_text(insert.get(), 1, keys[i], -1, SQLITE_STATIC);
                insert.integer(2, values[i]);
                insert.row();
                insert.reset();
            }
            execute(impl_->db, "COMMIT");
        } catch (...) {
            sqlite3_exec(impl_->db, "ROLLBACK", nullptr, nullptr, nullptr);
            throw;
        }
    }
    auto schema = metadata(impl_->db, "schema_version");
    const auto generator = metadata(impl_->db, "generator_version");
    if ((schema == 3 && generator == 2) || (schema == 4 && generator == GeneratorVersion)) {
        backUp(impl_->db, path, schema);
        if (schema == 3) upgradeFrom3(impl_->db);
        upgradeFrom4(impl_->db);
        schema = metadata(impl_->db, "schema_version");
    }
    if (schema == 1 || schema == 2) {
        throw std::runtime_error("This save is from the block-based version of Ashfall and was not changed. "
                                 "Choose another save_path, or open it with the main branch");
    }
    if (schema != SchemaVersion) {
        throw std::runtime_error("Unsupported save schema version; keep this world and use a compatible build");
    }
    if (metadata(impl_->db, "generator_version") != GeneratorVersion) {
        throw std::runtime_error("Unsupported terrain generator version; refusing to change this world's terrain");
    }
    const auto storedSeed = metadata(impl_->db, "seed");
    if (storedSeed < 0 || storedSeed > std::numeric_limits<std::uint32_t>::max()) {
        throw std::runtime_error("Save contains an invalid world seed");
    }
    impl_->seed = static_cast<std::uint32_t>(storedSeed);
    {
        Statement cells(impl_->db, "SELECT cx,cz FROM settled");
        while (cells.row()) {
            const auto x = readInteger(cells.get(), 0), z = readInteger(cells.get(), 1);
            if (std::abs(x) > WorldLimit || std::abs(z) > WorldLimit) throw std::runtime_error("Save contains an invalid settled area");
            impl_->settled.emplace_back(static_cast<int>(x), static_cast<int>(z));
        }
    }
    // Validate the schema and player before allowing subsequent writes.
    (void)loadPlayer();
    Statement columns(impl_->db, "SELECT cx,cz,edits FROM columns LIMIT 0");
    columns.row();
    execute(impl_->db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL");
}

SaveStore::~SaveStore() = default;
std::uint32_t SaveStore::seed() const { return impl_->seed; }
const std::vector<glm::ivec2>& SaveStore::settled() const { return impl_->settled; }

std::optional<PlayerState> SaveStore::loadPlayer() const {
    Statement query(impl_->db, "SELECT x,y,z,yaw,pitch,selected,day_time,health FROM player WHERE id=1");
    const bool hasPlayer = query.row();
    PlayerState player;
    if (hasPlayer) {
        player.x = readReal(query.get(), 0);
        player.y = readReal(query.get(), 1);
        player.z = readReal(query.get(), 2);
        const double yaw = readReal(query.get(), 3);
        const double pitch = readReal(query.get(), 4);
        const auto selected = readInteger(query.get(), 5);
        if (std::abs(yaw) > 360.0 || std::abs(pitch) > 90.0 || selected < 0 || selected >= ToolCount) {
            throw std::runtime_error("Save contains invalid camera or hotbar values");
        }
        player.yaw = static_cast<float>(yaw);
        player.pitch = static_cast<float>(pitch);
        player.selected = static_cast<int>(selected);
        player.dayTime = readReal(query.get(), 6);
        player.health = readReal(query.get(), 7);
        validatePlayer(player);
    }
    Statement inventory(impl_->db, "SELECT item,amount FROM inventory ORDER BY item");
    std::size_t records = 0;
    while (inventory.row()) {
        if (!hasPlayer || readInteger(inventory.get(), 0) != static_cast<std::int64_t>(records) || records >= ItemCount) {
            throw std::runtime_error("Save contains an invalid or incomplete inventory");
        }
        player.inventory[records++] = readReal(inventory.get(), 1);
    }
    if (!hasPlayer) return std::nullopt;
    if (records != ItemCount) throw std::runtime_error("Save is missing inventory records");
    Statement beacons(impl_->db, "SELECT x,y,z FROM beacons ORDER BY id");
    while (beacons.row()) {
        player.beacons.emplace_back(readReal(beacons.get(), 0), readReal(beacons.get(), 1), readReal(beacons.get(), 2));
    }
    validatePlayer(player);
    return player;
}

std::vector<SampleEdit> SaveStore::loadColumn(ChunkPos pos) const {
    validateColumn(pos);
    Statement query(impl_->db, "SELECT edits FROM columns WHERE cx=?1 AND cz=?2");
    query.integer(1, pos.x); query.integer(2, pos.z);
    std::vector<SampleEdit> result;
    if (!query.row()) return result;
    if (sqlite3_column_type(query.get(), 0) != SQLITE_BLOB) throw std::runtime_error("Save contains an invalid terrain column");
    const auto* bytes = static_cast<const std::uint8_t*>(sqlite3_column_blob(query.get(), 0));
    const auto size = static_cast<std::size_t>(sqlite3_column_bytes(query.get(), 0));
    if (size % EditBytes != 0 || size > EditBytes * EditKeys) throw std::runtime_error("Save contains a damaged terrain column");
    result.reserve(size / EditBytes);
    for (std::size_t i = 0; i < size; i += EditBytes) {
        result.push_back(decodeEdit(bytes + i));
        validateEdit(result.back());
    }
    return result;
}

void SaveStore::save(std::span<const ColumnRecord> columns, const PlayerState& player) {
    validatePlayer(player);
    for (const auto& column : columns) {
        validateColumn(column.pos);
        for (const auto& edit : column.edits) validateEdit(edit);
    }
    execute(impl_->db, "BEGIN IMMEDIATE");
    try {
        Statement terrain(impl_->db, "INSERT OR REPLACE INTO columns(cx,cz,edits) VALUES(?1,?2,?3)");
        std::vector<std::uint8_t> blob;
        for (const auto& column : columns) {
            blob.clear();
            for (const auto& edit : column.edits) {
                blob.insert(blob.end(), {static_cast<std::uint8_t>(edit.key & 0xffU), static_cast<std::uint8_t>(edit.key >> 8U),
                                         static_cast<std::uint8_t>(edit.sample.density), edit.sample.tag});
            }
            terrain.integer(1, column.pos.x); terrain.integer(2, column.pos.z);
            if (sqlite3_bind_blob(terrain.get(), 3, blob.empty() ? "" : static_cast<const void*>(blob.data()),
                                  static_cast<int>(blob.size()), SQLITE_TRANSIENT) != SQLITE_OK) {
                databaseError(impl_->db, "Cannot bind terrain column");
            }
            terrain.row(); terrain.reset();
        }
        Statement state(impl_->db,
            "INSERT OR REPLACE INTO player(id,x,y,z,yaw,pitch,selected,day_time,health) "
            "VALUES(1,?1,?2,?3,?4,?5,?6,?7,?8)");
        state.real(1, player.x); state.real(2, player.y); state.real(3, player.z);
        state.real(4, player.yaw); state.real(5, player.pitch);
        state.integer(6, player.selected); state.real(7, player.dayTime);
        state.real(8, player.health);
        state.row();
        execute(impl_->db, "DELETE FROM inventory");
        Statement item(impl_->db, "INSERT INTO inventory(item,amount) VALUES(?1,?2)");
        for (std::size_t i = 0; i < ItemCount; ++i) {
            item.integer(1, static_cast<std::int64_t>(i));
            item.real(2, player.inventory[i]);
            item.row(); item.reset();
        }
        execute(impl_->db, "DELETE FROM beacons");
        Statement beacon(impl_->db, "INSERT INTO beacons(id,x,y,z) VALUES(?1,?2,?3,?4)");
        for (std::size_t i = 0; i < player.beacons.size(); ++i) {
            beacon.integer(1, static_cast<std::int64_t>(i));
            beacon.real(2, player.beacons[i].x); beacon.real(3, player.beacons[i].y); beacon.real(4, player.beacons[i].z);
            beacon.row(); beacon.reset();
        }
        execute(impl_->db, "COMMIT");
    } catch (...) {
        sqlite3_exec(impl_->db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}
} // namespace ashfall
