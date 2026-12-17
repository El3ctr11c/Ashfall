#include "ashfall/world.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

namespace ashfall {
namespace {
using Clock = std::chrono::steady_clock;

bool inWorld(int x, int z) {
    return x >= -WorldLimit && x < WorldLimit && z >= -WorldLimit && z < WorldLimit;
}

ChunkPos columnAt(double x, double z) {
    if (!std::isfinite(x) || !std::isfinite(z) || x < -WorldLimit || x >= WorldLimit ||
        z < -WorldLimit || z >= WorldLimit) {
        throw std::runtime_error("Player position is outside the supported world bounds");
    }
    return {floorDiv(static_cast<int>(std::floor(x)), ChunkSize),
            floorDiv(static_cast<int>(std::floor(z)), ChunkSize)};
}

bool validColumn(ChunkPos pos) {
    return pos.x >= -WorldLimit / ChunkSize && pos.x < WorldLimit / ChunkSize &&
           pos.z >= -WorldLimit / ChunkSize && pos.z < WorldLimit / ChunkSize;
}

bool withinHalo(ChunkPos column, BlockPos block) {
    const int localX = block.x - column.x * ChunkSize;
    const int localZ = block.z - column.z * ChunkSize;
    return localX >= -1 && localX <= ChunkSize && localZ >= -1 && localZ <= ChunkSize;
}

void applyEdits(ChunkData& data, ChunkPos column, const std::vector<Edit>& edits) {
    for (const Edit& edit : edits) {
        data.set(edit.pos.x - column.x * ChunkSize, edit.pos.y,
                 edit.pos.z - column.z * ChunkSize, edit.block);
    }
}

double milliseconds(Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<double, std::milli>(to - from).count();
}
} // namespace

struct World::Impl {
    struct Entry {
        std::shared_ptr<ChunkData> data;
        std::uint64_t revision = 1;
        std::uint64_t flight = 0;
        bool needsMesh = true;
    };
    struct Job {
        ChunkPos pos;
        std::uint64_t ticket{}, revision{};
        std::shared_ptr<const ChunkData> snapshot;
        std::vector<Edit> edits;
    };
    struct Result {
        ChunkPos pos;
        std::uint64_t ticket{}, revision{};
        std::shared_ptr<ChunkData> generated;
        Mesh mesh;
        std::exception_ptr error;
        double generationMs{}, meshMs{};
    };

    SaveStore& store;
    Terrain terrain;
    int radius;
    unsigned workerCount;
    std::size_t outstanding = 0;
    std::uint64_t nextTicket = 1;
    std::unordered_map<ChunkPos, Entry, ChunkHash> columns;
    // A local voxel key bounds duplicate edits to one record per modified voxel.
    std::unordered_map<ChunkPos, std::unordered_map<int, Edit>, ChunkHash> unsaved;
    std::unordered_map<ChunkPos, Mesh, ChunkHash> uploads;
    std::vector<ChunkPos> offsets;
    double lastGenerationMs{}, lastMeshMs{};

    std::mutex mutex;
    std::condition_variable ready;
    bool stopping = false;
    std::deque<Job> jobs;
    std::deque<Result> results;
    std::vector<std::thread> workers;

    Impl(SaveStore& save, int requestedRadius, unsigned requestedWorkers)
        : store(save), terrain(save.seed()), radius(std::clamp(requestedRadius, 1, 12)),
          workerCount(std::clamp(requestedWorkers, 1U, 4U)) {
        const auto side = static_cast<std::size_t>(2 * radius + 3);
        columns.reserve(side * side);
        for (int z = -radius; z <= radius; ++z) {
            for (int x = -radius; x <= radius; ++x) offsets.push_back({x, z});
        }
        std::sort(offsets.begin(), offsets.end(), [](ChunkPos a, ChunkPos b) {
            const int ad = a.x * a.x + a.z * a.z;
            const int bd = b.x * b.x + b.z * b.z;
            if (ad != bd) return ad < bd;
            if (a.z != b.z) return a.z < b.z;
            return a.x < b.x;
        });
        try {
            for (unsigned i = 0; i < workerCount; ++i) workers.emplace_back([this] { run(); });
        } catch (...) {
            shutdown();
            throw;
        }
    }

    ~Impl() { shutdown(); }

    void shutdown() {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
            jobs.clear();
        }
        ready.notify_all();
        for (auto& worker : workers) if (worker.joinable()) worker.join();
    }

    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [this] { return stopping || !jobs.empty(); });
                if (stopping) return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            Result result;
            result.pos = job.pos;
            result.ticket = job.ticket;
            result.revision = job.revision;
            try {
                auto meshInput = job.snapshot;
                if (!meshInput) {
                    const auto begin = Clock::now();
                    result.generated = std::make_shared<ChunkData>(terrain.generate(job.pos));
                    applyEdits(*result.generated, job.pos, job.edits);
                    meshInput = result.generated;
                    result.generationMs = milliseconds(begin, Clock::now());
                }
                const auto begin = Clock::now();
                result.mesh = buildMesh(*meshInput);
                result.meshMs = milliseconds(begin, Clock::now());
            } catch (...) {
                result.error = std::current_exception();
            }
            {
                const std::lock_guard lock(mutex);
                results.push_back(std::move(result));
            }
        }
    }

    std::vector<Edit> editsFor(ChunkPos pos) const {
        auto edits = store.loadEdits(pos);
        // Database state is followed by unsaved changes, so recent edits win.
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                const auto found = unsaved.find({pos.x + dx, pos.z + dz});
                if (found == unsaved.end()) continue;
                for (const auto& [key, edit] : found->second) {
                    (void)key;
                    if (withinHalo(pos, edit.pos)) edits.push_back(edit);
                }
            }
        }
        return edits;
    }

    void complete() {
        // Bounded uploads keep CPU and driver work from causing streaming spikes.
        for (int count = 0; count < 2; ++count) {
            Result result;
            {
                const std::lock_guard lock(mutex);
                if (results.empty()) return;
                result = std::move(results.front());
                results.pop_front();
            }
            --outstanding;
            const auto found = columns.find(result.pos);
            if (found == columns.end() || found->second.flight != result.ticket) continue;
            Entry& entry = found->second;
            entry.flight = 0;
            if (entry.revision != result.revision) continue;
            if (result.error) std::rethrow_exception(result.error);
            if (result.generated) {
                entry.data = std::move(result.generated);
                lastGenerationMs = result.generationMs;
            }
            entry.needsMesh = false;
            lastMeshMs = result.meshMs;
            uploads.insert_or_assign(result.pos, std::move(result.mesh));
        }
    }

    void submit(ChunkPos pos, Entry& entry) {
        Job job;
        job.pos = pos;
        job.revision = entry.revision;
        job.ticket = nextTicket++;
        job.snapshot = entry.data;
        if (!job.snapshot) job.edits = editsFor(pos);
        entry.flight = job.ticket;
        {
            const std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
        }
        ++outstanding;
        ready.notify_one();
    }
};

World::World(SaveStore& store, int radius, unsigned workers)
    : impl_(std::make_unique<Impl>(store, radius, workers)) {}
World::~World() = default;

void World::loadSpawn(double x, double z) {
    const ChunkPos pos = columnAt(x, z);
    auto& entry = impl_->columns[pos];
    if (entry.data) return;
    const auto begin = Clock::now();
    auto data = std::make_shared<ChunkData>(impl_->terrain.generate(pos));
    applyEdits(*data, pos, impl_->editsFor(pos));
    impl_->lastGenerationMs = milliseconds(begin, Clock::now());
    const auto meshBegin = Clock::now();
    auto mesh = buildMesh(*data);
    impl_->lastMeshMs = milliseconds(meshBegin, Clock::now());
    ++entry.revision; // Any older asynchronous generation is now obsolete.
    entry.data = std::move(data);
    entry.needsMesh = false;
    impl_->uploads.insert_or_assign(pos, std::move(mesh));
}

void World::update(double x, double z) {
    const ChunkPos center = columnAt(x, z);
    // Retain a one-column hysteresis band to avoid thrashing at boundaries.
    for (auto it = impl_->columns.begin(); it != impl_->columns.end();) {
        if (std::abs(it->first.x - center.x) > impl_->radius + 1 ||
            std::abs(it->first.z - center.z) > impl_->radius + 1) {
            impl_->uploads.erase(it->first);
            it = impl_->columns.erase(it);
        } else {
            ++it;
        }
    }
    impl_->complete();
    for (ChunkPos offset : impl_->offsets) {
        const ChunkPos pos{center.x + offset.x, center.z + offset.z};
        if (validColumn(pos)) impl_->columns.try_emplace(pos);
    }
    const auto maximum = static_cast<std::size_t>(impl_->workerCount * 2U + 2U);
    // Edits to visible terrain take priority over bringing in distant columns.
    for (int pass = 0; pass < 2 && impl_->outstanding < maximum; ++pass) {
        for (ChunkPos offset : impl_->offsets) {
            if (impl_->outstanding >= maximum) break;
            const ChunkPos pos{center.x + offset.x, center.z + offset.z};
            const auto found = impl_->columns.find(pos);
            if (found == impl_->columns.end()) continue;
            auto& entry = found->second;
            const bool eligible = pass == 0 ? static_cast<bool>(entry.data) : !entry.data;
            if (eligible && entry.needsMesh && entry.flight == 0) impl_->submit(pos, entry);
        }
    }
    // A retained border column can have its halo edited; rebuild these after the
    // active radius is scheduled, without increasing the bounded queue capacity.
    for (auto& [pos, entry] : impl_->columns) {
        if (impl_->outstanding >= maximum) break;
        if (entry.data && entry.needsMesh && entry.flight == 0) impl_->submit(pos, entry);
    }
}

Block World::block(int x, int y, int z) const {
    if (!inWorld(x, z) || y < 0) return Block::Bedrock;
    if (y >= WorldHeight) return Block::Air;
    const ChunkPos pos{floorDiv(x, ChunkSize), floorDiv(z, ChunkSize)};
    const auto found = impl_->columns.find(pos);
    if (found == impl_->columns.end() || !found->second.data) return Block::Bedrock;
    return found->second.data->get(x - pos.x * ChunkSize, y, z - pos.z * ChunkSize);
}

bool World::loaded(int x, int z) const {
    if (!inWorld(x, z)) return false;
    const auto found = impl_->columns.find({floorDiv(x, ChunkSize), floorDiv(z, ChunkSize)});
    return found != impl_->columns.end() && static_cast<bool>(found->second.data);
}

bool World::setBlock(BlockPos pos, Block block) {
    if (!inWorld(pos.x, pos.z) || pos.y <= 0 || pos.y >= WorldHeight ||
        !validBlock(static_cast<int>(block)) || block == Block::Bedrock) return false;
    const ChunkPos owner{floorDiv(pos.x, ChunkSize), floorDiv(pos.z, ChunkSize)};
    const auto ownColumn = impl_->columns.find(owner);
    if (ownColumn == impl_->columns.end() || !ownColumn->second.data) return false;
    const auto previous = ownColumn->second.data->get(pos.x - owner.x * ChunkSize, pos.y,
                                                     pos.z - owner.z * ChunkSize);
    if (previous == block || previous == Block::Bedrock) return false;

    const int localKey = pos.y * ChunkSize * ChunkSize +
                        (pos.z - owner.z * ChunkSize) * ChunkSize + pos.x - owner.x * ChunkSize;
    impl_->unsaved[owner].insert_or_assign(localKey, Edit{pos, block});
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            const ChunkPos neighbor{owner.x + dx, owner.z + dz};
            if (!withinHalo(neighbor, pos)) continue;
            const auto found = impl_->columns.find(neighbor);
            if (found == impl_->columns.end()) continue;
            auto& entry = found->second;
            ++entry.revision;
            entry.needsMesh = true;
            if (!entry.data) continue;
            // Workers only read snapshots. Clone when one still owns this data.
            if (entry.data.use_count() != 1) entry.data = std::make_shared<ChunkData>(*entry.data);
            // use_count() is a relaxed load; pair with the worker's final release.
            else std::atomic_thread_fence(std::memory_order_acquire);
            entry.data->set(pos.x - neighbor.x * ChunkSize, pos.y,
                            pos.z - neighbor.z * ChunkSize, block);
        }
    }
    return true;
}

void World::save(const PlayerState& player) {
    std::vector<Edit> edits;
    for (const auto& [column, changes] : impl_->unsaved) {
        (void)column;
        for (const auto& [key, edit] : changes) {
            (void)key;
            edits.push_back(edit);
        }
    }
    impl_->store.save(edits, player);
    impl_->unsaved.clear(); // Only clear after the transaction commits successfully.
}

std::vector<MeshUpdate> World::takeMeshUpdates() {
    std::vector<MeshUpdate> result;
    result.reserve(impl_->uploads.size());
    for (auto& [pos, mesh] : impl_->uploads) result.push_back({pos, std::move(mesh)});
    impl_->uploads.clear();
    return result;
}

std::vector<ChunkPos> World::residentChunks() const {
    std::vector<ChunkPos> result;
    result.reserve(impl_->columns.size());
    for (const auto& [pos, entry] : impl_->columns) if (entry.data) result.push_back(pos);
    return result;
}

WorldStats World::stats() const {
    WorldStats result;
    for (const auto& [pos, entry] : impl_->columns) {
        (void)pos;
        result.resident += entry.data ? 1U : 0U;
    }
    for (const auto& [pos, edits] : impl_->unsaved) {
        (void)pos;
        result.dirtyEdits += edits.size();
    }
    result.pending = impl_->outstanding;
    result.lastGenerationMs = impl_->lastGenerationMs;
    result.lastMeshMs = impl_->lastMeshMs;
    return result;
}

int World::radius() const { return impl_->radius; }
const Terrain& World::terrain() const { return impl_->terrain; }
} // namespace ashfall
