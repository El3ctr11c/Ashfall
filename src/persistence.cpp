#include "ashfall/persistence.hpp"

#include <sqlite3.h>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace ashfall {
namespace {
// Version 2 added player.health.
constexpr std::int64_t SchemaVersion = 2;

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
        player.selected < 0 || player.selected >= static_cast<int>(Hotbar.size())) {
        throw std::runtime_error("Save contains an out-of-range player state");
    }
}

void validateEdit(const Edit& edit) {
    if (edit.pos.x < -WorldLimit || edit.pos.x >= WorldLimit ||
        edit.pos.z < -WorldLimit || edit.pos.z >= WorldLimit ||
        edit.pos.y <= 0 || edit.pos.y >= WorldHeight ||
        !validBlock(static_cast<int>(edit.block)) || edit.block == Block::Bedrock) {
        throw std::runtime_error("Save contains an invalid terrain edit");
    }
}

std::int64_t metadata(sqlite3* db, const char* key) {
    Statement query(db, "SELECT value FROM metadata WHERE key=?1");
    sqlite3_bind_text(query.get(), 1, key, -1, SQLITE_STATIC);
    if (!query.row()) throw std::runtime_error(std::string("Save is missing metadata: ") + key);
    return readInteger(query.get(), 0);
}

// Copies the untouched world beside itself, then upgrades it in one transaction.
void migrateFromVersion1(sqlite3* db, const std::filesystem::path& path) {
    auto backup = path;
    backup += ".v1-backup";
    if (!std::filesystem::exists(backup)) {
        const auto utf8 = backup.u8string();
        const std::string name(utf8.begin(), utf8.end());
        Statement copy(db, "VACUUM INTO ?1");
        sqlite3_bind_text(copy.get(), 1, name.c_str(), -1, SQLITE_TRANSIENT);
        copy.row();
    }
    execute(db, "BEGIN IMMEDIATE");
    try {
        execute(db, "ALTER TABLE player ADD COLUMN health REAL NOT NULL DEFAULT 100;"
                    "UPDATE metadata SET value=2 WHERE key='schema_version'");
        execute(db, "COMMIT");
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}
} // namespace

struct SaveStore::Impl {
    sqlite3* db = nullptr;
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
                "CREATE TABLE edits(x INTEGER NOT NULL,y INTEGER NOT NULL,z INTEGER NOT NULL,"
                "cx INTEGER NOT NULL,cz INTEGER NOT NULL,block INTEGER NOT NULL,PRIMARY KEY(x,y,z));"
                "CREATE INDEX edits_column ON edits(cx,cz);"
                "CREATE TABLE player(id INTEGER PRIMARY KEY CHECK(id=1),x REAL NOT NULL,y REAL NOT NULL,"
                "z REAL NOT NULL,yaw REAL NOT NULL,pitch REAL NOT NULL,selected INTEGER NOT NULL,"
                "day_time REAL NOT NULL,health REAL NOT NULL DEFAULT 100);"
                "CREATE TABLE inventory(block INTEGER PRIMARY KEY,amount INTEGER NOT NULL);");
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
    if (metadata(impl_->db, "generator_version") != GeneratorVersion) {
        throw std::runtime_error("Unsupported terrain generator version; refusing to change this world's terrain");
    }
    const auto schema = metadata(impl_->db, "schema_version");
    if (schema == 1) migrateFromVersion1(impl_->db, path);
    else if (schema != SchemaVersion) {
        throw std::runtime_error("Unsupported save schema version; keep this world and use a compatible build");
    }
    const auto storedSeed = metadata(impl_->db, "seed");
    if (storedSeed < 0 || storedSeed > std::numeric_limits<std::uint32_t>::max()) {
        throw std::runtime_error("Save contains an invalid world seed");
    }
    impl_->seed = static_cast<std::uint32_t>(storedSeed);
    // Validate the schema and player before allowing subsequent writes.
    (void)loadPlayer();
    Statement edits(impl_->db, "SELECT x,y,z,cx,cz,block FROM edits LIMIT 0");
    edits.row();
    execute(impl_->db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL");
}

SaveStore::~SaveStore() = default;
std::uint32_t SaveStore::seed() const { return impl_->seed; }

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
        if (std::abs(yaw) > 360.0 || std::abs(pitch) > 90.0 || selected < 0 || selected >= 9) {
            throw std::runtime_error("Save contains invalid camera or hotbar values");
        }
        player.yaw = static_cast<float>(yaw);
        player.pitch = static_cast<float>(pitch);
        player.selected = static_cast<int>(selected);
        player.dayTime = readReal(query.get(), 6);
        player.health = readReal(query.get(), 7);
        validatePlayer(player);
    }
    Statement inventory(impl_->db, "SELECT block,amount FROM inventory ORDER BY block");
    std::size_t records = 0;
    while (inventory.row()) {
        const auto block = readInteger(inventory.get(), 0);
        const auto amount = readInteger(inventory.get(), 1);
        if (!hasPlayer || block != static_cast<std::int64_t>(records) ||
            records >= BlockCount || amount < 0 || amount > std::numeric_limits<std::uint32_t>::max()) {
            throw std::runtime_error("Save contains an invalid or incomplete inventory");
        }
        player.inventory[records++] = static_cast<std::uint32_t>(amount);
    }
    if (hasPlayer && records != BlockCount) {
        throw std::runtime_error("Save is missing inventory records");
    }
    if (!hasPlayer) return std::nullopt;
    return player;
}

std::vector<Edit> SaveStore::loadEdits(ChunkPos pos) const {
    const std::int64_t x = static_cast<std::int64_t>(pos.x) * ChunkSize;
    const std::int64_t z = static_cast<std::int64_t>(pos.z) * ChunkSize;
    if (x < -WorldLimit || x >= WorldLimit || z < -WorldLimit || z >= WorldLimit) {
        throw std::runtime_error("Requested save column is outside the world bounds");
    }
    Statement query(impl_->db,
        "SELECT x,y,z,cx,cz,block FROM edits WHERE cx BETWEEN ?1 AND ?2 AND cz BETWEEN ?3 AND ?4 "
        "AND x BETWEEN ?5 AND ?6 AND z BETWEEN ?7 AND ?8");
    query.integer(1, pos.x - 1); query.integer(2, pos.x + 1);
    query.integer(3, pos.z - 1); query.integer(4, pos.z + 1);
    query.integer(5, x - 1); query.integer(6, x + ChunkSize);
    query.integer(7, z - 1); query.integer(8, z + ChunkSize);
    std::vector<Edit> result;
    while (query.row()) {
        const auto ex = readInteger(query.get(), 0);
        const auto ey = readInteger(query.get(), 1);
        const auto ez = readInteger(query.get(), 2);
        const auto cx = readInteger(query.get(), 3);
        const auto cz = readInteger(query.get(), 4);
        const auto material = readInteger(query.get(), 5);
        if (ex < -WorldLimit || ex >= WorldLimit || ez < -WorldLimit || ez >= WorldLimit ||
            ey <= 0 || ey >= WorldHeight || material < 0 || material >= static_cast<int>(Block::Count)) {
            throw std::runtime_error("Save contains an out-of-range voxel");
        }
        Edit edit{{static_cast<int>(ex), static_cast<int>(ey), static_cast<int>(ez)},
                  static_cast<Block>(material)};
        validateEdit(edit);
        if (floorDiv(edit.pos.x, ChunkSize) != cx || floorDiv(edit.pos.z, ChunkSize) != cz) {
            throw std::runtime_error("Save contains a mismatched voxel column index");
        }
        result.push_back(edit);
    }
    return result;
}

void SaveStore::save(std::span<const Edit> edits, const PlayerState& player) {
    validatePlayer(player);
    for (const Edit& edit : edits) validateEdit(edit);
    execute(impl_->db, "BEGIN IMMEDIATE");
    try {
        Statement voxel(impl_->db,
            "INSERT INTO edits(x,y,z,cx,cz,block) VALUES(?1,?2,?3,?4,?5,?6) "
            "ON CONFLICT(x,y,z) DO UPDATE SET block=excluded.block");
        for (const Edit& edit : edits) {
            voxel.integer(1, edit.pos.x); voxel.integer(2, edit.pos.y); voxel.integer(3, edit.pos.z);
            voxel.integer(4, floorDiv(edit.pos.x, ChunkSize));
            voxel.integer(5, floorDiv(edit.pos.z, ChunkSize));
            voxel.integer(6, static_cast<int>(edit.block));
            voxel.row(); voxel.reset();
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
        Statement item(impl_->db, "INSERT INTO inventory(block,amount) VALUES(?1,?2)");
        for (std::size_t block = 0; block < BlockCount; ++block) {
            item.integer(1, static_cast<std::int64_t>(block));
            item.integer(2, player.inventory[block]);
            item.row(); item.reset();
        }
        execute(impl_->db, "COMMIT");
    } catch (...) {
        sqlite3_exec(impl_->db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}
} // namespace ashfall
