#include "ashfall/world.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ashfall {
namespace {
using Clock = std::chrono::steady_clock;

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

bool withinHalo(int x, int z) { return x >= -1 && x <= ChunkSize && z >= -1 && z <= ChunkSize; }
double occupancy(double density) { return std::clamp(0.5 + density, 0.0, 1.0); }

double milliseconds(Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<double, std::milli>(to - from).count();
}
} // namespace

struct World::Impl {
    struct Entry {
        std::shared_ptr<ChunkData> data;
        std::shared_ptr<const std::vector<Prop>> props;
        std::uint64_t revision = 1;
        std::uint64_t flight = 0;
        bool needsMesh = true;
    };
    struct HaloEdit { int x{}, y{}, z{}; Sample sample; }; // column-local, may lie in the halo
    struct Job {
        ChunkPos pos;
        std::uint64_t ticket{}, revision{};
        std::shared_ptr<const ChunkData> snapshot;
        std::shared_ptr<const std::vector<Prop>> props;
        std::vector<HaloEdit> edits;
    };
    struct Result {
        ChunkPos pos;
        std::uint64_t ticket{}, revision{};
        std::shared_ptr<ChunkData> generated;
        std::shared_ptr<const std::vector<Prop>> props;
        MeshUpdate update;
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
    // Edits by owning column, read from the save on first use.
    struct ColumnEdits { std::unordered_map<std::uint16_t, Sample> samples; bool dirty = false; };
    std::unordered_map<ChunkPos, ColumnEdits, ChunkHash> edits;
    std::unordered_map<ChunkPos, MeshUpdate, ChunkHash> uploads;
    std::vector<ChunkPos> offsets;
    double lastGenerationMs{}, lastMeshMs{};

    std::mutex mutex;
    std::condition_variable ready;
    bool stopping = false;
    std::deque<Job> jobs;
    std::deque<Result> results;
    std::vector<std::thread> workers;

    Impl(SaveStore& save, int requestedRadius, unsigned requestedWorkers)
        : store(save), terrain(save.seed(), save.settled()), radius(std::clamp(requestedRadius, 1, 12)),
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
                result.props = job.props;
                if (!meshInput) {
                    const auto begin = Clock::now();
                    std::tie(result.generated, result.props) = create(job.pos, job.edits);
                    meshInput = result.generated;
                    result.generationMs = milliseconds(begin, Clock::now());
                }
                const auto begin = Clock::now();
                result.update = present(job.pos, *meshInput, *result.props);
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

    using Created = std::pair<std::shared_ptr<ChunkData>, std::shared_ptr<const std::vector<Prop>>>;
    [[nodiscard]] Created create(ChunkPos pos, const std::vector<HaloEdit>& changes) const {
        auto data = std::make_shared<ChunkData>(terrain.generate(pos));
        auto props = std::make_shared<const std::vector<Prop>>(terrain.props(pos, *data));
        for (const auto& e : changes) data->set(e.x, e.y, e.z, e.sample);
        return {std::move(data), std::move(props)};
    }
    static MeshUpdate present(ChunkPos pos, const ChunkData& data, const std::vector<Prop>& props) {
        MeshUpdate update{pos, buildMesh(data), {}};
        for (const auto& prop : props) if (prop.standing(data)) update.props.push_back(prop);
        return update;
    }

    ColumnEdits& columnEdits(ChunkPos pos) {
        const auto [found, inserted] = edits.try_emplace(pos);
        if (inserted && validColumn(pos)) {
            try {
                for (const auto& e : store.loadColumn(pos)) found->second.samples.emplace(e.key, e.sample);
            } catch (...) { edits.erase(found); throw; }
        }
        return found->second;
    }

    std::vector<HaloEdit> editsFor(ChunkPos pos) {
        std::vector<HaloEdit> result;
        for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
            for (const auto& [key, sample] : columnEdits({pos.x + dx, pos.z + dz}).samples) {
                const int x = key % ChunkSize + dx * ChunkSize, z = key / ChunkSize % ChunkSize + dz * ChunkSize;
                if (withinHalo(x, z)) result.push_back({x, key / (ChunkSize * ChunkSize), z, sample});
            }
        }
        return result;
    }

    [[nodiscard]] const ChunkData* data(int cx, int cz) const {
        const auto found = columns.find({cx, cz});
        return found == columns.end() ? nullptr : found->second.data.get();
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
            if (result.error) std::rethrow_exception(result.error);
            const bool current = entry.revision == result.revision;
            if (result.generated) {
                if (!current) continue; // generated without an edit made meanwhile
                entry.data = std::move(result.generated);
                entry.props = std::move(result.props);
                lastGenerationMs = result.generationMs;
            }
            // While sculpting, a slightly old mesh is shown and another rebuild follows;
            // waiting for a pause in the edits would freeze the visible ground.
            if (current) entry.needsMesh = false;
            lastMeshMs = result.meshMs;
            uploads.insert_or_assign(result.pos, std::move(result.update));
        }
    }

    void submit(ChunkPos pos, Entry& entry) {
        Job job;
        job.pos = pos;
        job.revision = entry.revision;
        job.ticket = nextTicket++;
        job.snapshot = entry.data;
        job.props = entry.props;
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
    auto [data, props] = impl_->create(pos, impl_->editsFor(pos));
    impl_->lastGenerationMs = milliseconds(begin, Clock::now());
    const auto meshBegin = Clock::now();
    auto mesh = Impl::present(pos, *data, *props);
    impl_->lastMeshMs = milliseconds(meshBegin, Clock::now());
    ++entry.revision; // Any older asynchronous generation is now obsolete.
    entry.data = std::move(data);
    entry.props = std::move(props);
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
    if (impl_->edits.size() > impl_->columns.size() * 2 + 64) {
        std::erase_if(impl_->edits, [&](const auto& item) {
            return !item.second.dirty && (std::abs(item.first.x - center.x) > impl_->radius + 3 ||
                                          std::abs(item.first.z - center.z) > impl_->radius + 3);
        });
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

Sample World::sample(int x, int y, int z) const {
    constexpr Sample Barrier{127, static_cast<std::uint8_t>(Material::Bedrock)};
    if (y < 0) return Barrier;
    if (y > WorldHeight) return {};
    const int cx = floorDiv(x, ChunkSize), cz = floorDiv(z, ChunkSize);
    const auto* data = impl_->data(cx, cz);
    return data ? data->get(x - cx * ChunkSize, y, z - cz * ChunkSize) : Barrier;
}

Field World::field(glm::dvec3 p) const {
    const double limit = WorldLimit;
    if (!(std::abs(p.x) < limit && std::abs(p.z) < limit)) return {3.0, {}};
    if (p.y >= WorldHeight) return {-3.0, {}};
    if (!(p.y > 0.0)) return {3.0, {0, -1, 0}};
    const glm::ivec3 cell(glm::floor(p));
    const int cx = floorDiv(cell.x, ChunkSize), cz = floorDiv(cell.z, ChunkSize);
    const auto* data = impl_->data(cx, cz);
    if (!data) return {3.0, {}};
    const glm::dvec3 t = p - glm::dvec3(cell);
    const int x = cell.x - cx * ChunkSize, z = cell.z - cz * ChunkSize;
    // All eight corners are in this column because its halo covers the far side.
    const auto v = [&](int i, int j, int k) { return data->get(x + i, cell.y + j, z + k).value(); };
    const double a = v(0,0,0), b = v(1,0,0), c = v(0,1,0), d = v(1,1,0), e = v(0,0,1), f = v(1,0,1), g = v(0,1,1), h = v(1,1,1);
    const double y0z0 = glm::mix(a, b, t.x), y1z0 = glm::mix(c, d, t.x), y0z1 = glm::mix(e, f, t.x), y1z1 = glm::mix(g, h, t.x);
    const double z0 = glm::mix(y0z0, y1z0, t.y), z1 = glm::mix(y0z1, y1z1, t.y);
    return {glm::mix(z0, z1, t.z),
            {glm::mix(glm::mix(b - a, d - c, t.y), glm::mix(f - e, h - g, t.y), t.z),
             glm::mix(y1z0 - y0z0, y1z1 - y0z1, t.z), z1 - z0}};
}

bool World::loaded(double x, double z) const {
    if (!(std::abs(x) < WorldLimit && std::abs(z) < WorldLimit)) return false;
    return impl_->data(floorDiv(static_cast<int>(std::floor(x)), ChunkSize),
                       floorDiv(static_cast<int>(std::floor(z)), ChunkSize)) != nullptr;
}

double World::exposure(glm::dvec3 p) const {
    if (!loaded(p.x, p.z)) return 1.0;
    const int x = static_cast<int>(std::floor(p.x)), z = static_cast<int>(std::floor(p.z));
    for (int y = WorldHeight - 1; y > p.y + 1.0; --y) {
        if (sample(x, y, z).solid()) return std::exp(-(y - p.y) / 5.0);
    }
    return 1.0;
}

std::vector<glm::dvec4> World::obstacles(glm::dvec3 p) const {
    std::vector<glm::dvec4> result;
    const auto column = [](double v) { return floorDiv(static_cast<int>(std::floor(v)), ChunkSize); };
    for (int cz = column(p.z - 2.5); cz <= column(p.z + 2.5); ++cz) for (int cx = column(p.x - 2.5); cx <= column(p.x + 2.5); ++cx) {
        const auto found = impl_->columns.find({cx, cz});
        if (found == impl_->columns.end() || !found->second.data) continue;
        for (const auto& prop : *found->second.props) {
            const glm::dvec3 base = glm::dvec3(prop.position) + glm::dvec3(cx * ChunkSize, 0, cz * ChunkSize);
            const double radius = propRadius(prop);
            if (radius > 0.0 && std::abs(base.x - p.x) < 2.5 && std::abs(base.z - p.z) < 2.5 &&
                std::abs(base.y - p.y) < 3.0 && prop.standing(*found->second.data)) result.emplace_back(base, radius);
        }
    }
    return result;
}

SculptResult World::sculpt(const Brush& brush) {
    SculptResult result;
    const auto& c = brush.center;
    if (!std::isfinite(c.x + c.y + c.z + brush.radius + brush.rate) || brush.radius <= 0.0 || brush.radius > 8.0 || brush.rate <= 0.0 ||
        !loaded(c.x, c.z)) return result;
    std::vector<Change> changes;
    const double reach = brush.mode == SculptMode::Flatten ? brush.radius : brush.radius + 1.5;
    const glm::ivec3 lo(glm::ceil(c - reach)), hi(glm::floor(c + reach));
    double spent = 0.0;
    for (int y = std::max(lo.y, 1); y <= std::min(hi.y, WorldHeight - 4); ++y) {
        for (int z = lo.z; z <= hi.z; ++z) for (int x = lo.x; x <= hi.x; ++x) {
            const glm::dvec3 offset = glm::dvec3(x, y, z) - c;
            const double distance = glm::length(offset);
            if (distance > reach || !loaded(x, z)) continue;
            const Sample old = sample(x, y, z);
            const double before = old.value();
            const double hardness = info(old.material()).hardness;
            if (hardness < 0.0) continue;
            double after = before;
            if (brush.mode == SculptMode::Dig) {
                after = std::min(before, std::max(before - brush.rate / hardness, distance - brush.radius));
            } else if (brush.mode == SculptMode::Raise) {
                after = std::max(before, std::min(before + brush.rate, brush.radius - distance));
            } else {
                // Full strength in the middle, easing out so the rim blends in.
                const double step = brush.rate * std::clamp(1.6 * (1.0 - distance / brush.radius), 0.0, 1.0);
                after = before + std::clamp(-glm::dot(offset, brush.normal) - before, -step / hardness, step);
            }
            if ((before > 1.6 && after > 1.6) || (before < -1.6 && after < -1.6)) continue; // no visible effect
            if (after > before) {
                if (brush.body) {
                    const auto gap = glm::dvec3(x, y, z) - *brush.body;
                    if (std::hypot(gap.x, gap.z) < 1.0 && gap.y > 1.0 && gap.y < 2.6) continue;
                }
                const double cost = occupancy(after) - occupancy(before);
                if (cost > 0.0 && spent + cost > brush.soil) continue;
                spent += cost;
            }
            Sample next{Sample::encode(after), static_cast<std::uint8_t>(old.tag | Sample::EditedBit)};
            if (next.density == old.density) continue;
            const double volume = occupancy(next.value()) - occupancy(before);
            result.soil -= volume;
            if (volume < 0.0) {
                if (old.material() == Material::Iron) result.iron -= volume;
                if (old.material() == Material::Crystal) result.crystal -= volume;
                if (old.material() == Material::Scrap) result.scrap -= volume;
            } else if (volume > 0.0) {
                // Refilled ground is always soil, so ore cannot be dug twice.
                next.tag = static_cast<std::uint8_t>(Material::Soil) | Sample::EditedBit;
            }
            changes.push_back({x, y, z, next});
        }
    }
    commit(changes, lo, hi, result);
    return result;
}

std::optional<World::Find> World::find(glm::dvec3 feet, glm::dvec3 direction, double reach) const {
    std::optional<Find> best;
    double lowest = 1.0e9;
    if (!std::isfinite(feet.x + feet.y + feet.z) || std::abs(feet.x) > WorldLimit || std::abs(feet.z) > WorldLimit) return best;
    const auto column = [](double v) { return floorDiv(static_cast<int>(std::floor(v)), ChunkSize); };
    const glm::dvec2 ahead(direction.x, direction.z);
    for (int cz = column(feet.z - reach); cz <= column(feet.z + reach); ++cz) for (int cx = column(feet.x - reach); cx <= column(feet.x + reach); ++cx) {
        const auto found = impl_->columns.find({cx, cz});
        if (found == impl_->columns.end() || !found->second.data) continue;
        for (const auto& prop : *found->second.props) {
            if (!searchable(prop.kind)) continue;
            const auto at = glm::dvec3(prop.position) + glm::dvec3(cx * ChunkSize, 0, cz * ChunkSize);
            const glm::dvec2 gap(at.x - feet.x, at.z - feet.z);
            const double distance = glm::length(gap);
            if (distance > reach || std::abs(at.y - feet.y) > 2.2 || !prop.standing(*found->second.data)) continue;
            const double score = distance - glm::dot(gap, ahead) * 0.6;
            if (score < lowest) { lowest = score; best = Find{prop.kind, at}; }
        }
    }
    return best;
}

SculptResult World::take(const Find& find) {
    SculptResult result;
    const glm::ivec3 root(glm::floor(find.position));
    if (!loaded(root.x, root.z)) return result;
    // Marking the ground as edited is what removes a prop; its shape stays the same.
    Sample sample = this->sample(root.x, root.y, root.z);
    sample.tag |= Sample::EditedBit;
    commit({{root.x, root.y, root.z, sample}}, root, root, result);
    return result;
}

void World::commit(const std::vector<Change>& changes, glm::ivec3 lo, glm::ivec3 hi, SculptResult& result) {
    if (changes.empty()) return;
    result.changed = true;

    for (const auto& e : changes) {
        const ChunkPos owner{floorDiv(e.x, ChunkSize), floorDiv(e.z, ChunkSize)};
        auto& column = impl_->columnEdits(owner);
        column.samples.insert_or_assign(editKey(e.x - owner.x * ChunkSize, e.y, e.z - owner.z * ChunkSize), e.sample);
        column.dirty = true;
    }
    for (int cz = floorDiv(lo.z - 1, ChunkSize); cz <= floorDiv(hi.z + 1, ChunkSize); ++cz) {
        for (int cx = floorDiv(lo.x - 1, ChunkSize); cx <= floorDiv(hi.x + 1, ChunkSize); ++cx) {
            const auto found = impl_->columns.find({cx, cz});
            if (found == impl_->columns.end()) continue;
            auto& entry = found->second;
            const auto touches = [&](const Change& e) { return withinHalo(e.x - cx * ChunkSize, e.z - cz * ChunkSize); };
            if (std::none_of(changes.begin(), changes.end(), touches)) continue;
            ++entry.revision;
            entry.needsMesh = true;
            if (!entry.data) continue;
            // Workers only read snapshots. Clone when one still owns this data.
            if (entry.data.use_count() != 1) entry.data = std::make_shared<ChunkData>(*entry.data);
            // use_count() is a relaxed load; pair with the worker's final release.
            else std::atomic_thread_fence(std::memory_order_acquire);
            std::vector<const Prop*> standing;
            for (const auto& prop : *entry.props) if (prop.standing(*entry.data)) standing.push_back(&prop);
            for (const auto& e : changes) if (touches(e)) entry.data->set(e.x - cx * ChunkSize, e.y, e.z - cz * ChunkSize, e.sample);
            for (const auto* prop : standing) if (!prop->standing(*entry.data)) {
                result.fallen.push_back({prop->kind, glm::dvec3(prop->position) + glm::dvec3(cx * ChunkSize, 0, cz * ChunkSize)});
            }
        }
    }
}

void World::save(const PlayerState& player) {
    std::vector<ColumnRecord> records;
    for (const auto& [pos, column] : impl_->edits) {
        if (!column.dirty) continue;
        ColumnRecord record{pos, {}};
        record.edits.reserve(column.samples.size());
        for (const auto& [key, sample] : column.samples) record.edits.push_back({key, sample});
        records.push_back(std::move(record));
    }
    impl_->store.save(records, player);
    for (auto& [pos, column] : impl_->edits) { (void)pos; column.dirty = false; } // only after the commit succeeds
}

std::vector<MeshUpdate> World::takeMeshUpdates() {
    std::vector<MeshUpdate> result;
    result.reserve(impl_->uploads.size());
    for (auto& [pos, update] : impl_->uploads) { (void)pos; result.push_back(std::move(update)); }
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
    for (const auto& [pos, column] : impl_->edits) {
        (void)pos;
        if (column.dirty) result.dirtyEdits += column.samples.size();
    }
    result.pending = impl_->outstanding;
    result.lastGenerationMs = impl_->lastGenerationMs;
    result.lastMeshMs = impl_->lastMeshMs;
    return result;
}

int World::radius() const { return impl_->radius; }
const Terrain& World::terrain() const { return impl_->terrain; }

std::optional<RayHit> raycast(const World& world, glm::dvec3 origin, glm::dvec3 direction, double reach) {
    const double length = glm::length(direction);
    if (!std::isfinite(length) || length < 1.0e-9 || !std::isfinite(origin.x + origin.y + origin.z) ||
        !std::isfinite(reach) || reach < 0.0 || reach > 256.0) return std::nullopt;
    direction /= length;
    constexpr double Step = 0.15;
    double clear = 0.0;
    for (double t = 0.0;; t += Step) {
        t = std::min(t, reach);
        const auto p = origin + direction * t;
        if (!world.loaded(p.x, p.z)) return std::nullopt;
        if (world.field(p).density > 0.0) {
            double solid = t;
            for (int i = 0; i < 8; ++i) {
                const double middle = (clear + solid) * 0.5;
                (world.field(origin + direction * middle).density > 0.0 ? solid : clear) = middle;
            }
            RayHit hit;
            hit.distance = solid;
            hit.position = origin + direction * solid;
            const auto gradient = world.field(hit.position).gradient;
            const double steep = glm::length(gradient);
            hit.normal = steep > 1.0e-6 ? -gradient / steep : -direction;
            // Report the solid corner closest to the surface, as the mesh does.
            const glm::ivec3 cell(glm::floor(hit.position));
            int nearest = 128;
            for (int i = 0; i < 8; ++i) {
                const auto s = world.sample(cell.x + (i & 1), cell.y + (i >> 1 & 1), cell.z + (i >> 2));
                if (s.solid() && s.density < nearest) { nearest = s.density; hit.material = s.material(); }
            }
            return hit;
        }
        if (t >= reach) return std::nullopt;
        clear = t;
    }
}

Contact moveBody(const World& world, glm::dvec3& feet, glm::dvec3 motion, double radius, double height) {
    Contact contact;
    const double length = glm::length(motion);
    if (!std::isfinite(length)) return contact;
    const int steps = std::clamp(static_cast<int>(std::ceil(length / 0.15)), 1, 64);
    const auto obstacles = world.obstacles(feet);
    const std::array<double, 3> spheres = {radius, std::max(radius, height * 0.5), std::max(radius, height - radius)};
    for (int step = 0; step < steps; ++step) {
        auto next = feet + motion / static_cast<double>(steps);
        // Ground that has not streamed in yet is a wall, not a hole.
        if (!world.loaded(next.x, next.z)) { next.x = feet.x; next.z = feet.z; contact.wall = true; }
        feet = next;
        for (const auto& o : obstacles) {
            const glm::dvec2 gap(feet.x - o.x, feet.z - o.z);
            const double distance = glm::length(gap), reach = radius + o.w;
            if (distance >= reach || feet.y > o.y + 2.2 || feet.y + height < o.y) continue;
            const auto away = distance > 1.0e-6 ? gap / distance : glm::dvec2(1, 0);
            feet.x = o.x + away.x * reach;
            feet.z = o.z + away.y * reach;
            contact.wall = true;
        }
        for (int pass = 0; pass < 4; ++pass) {
            bool touching = false;
            for (std::size_t i = 0; i < spheres.size(); ++i) {
                const auto f = world.field(feet + glm::dvec3(0, spheres[i], 0));
                const double steep = glm::length(f.gradient);
                if (steep < 0.05) { // saturated: far from any surface, or buried
                    if (f.density > 0.5 && world.loaded(feet.x, feet.z)) { feet.y += 0.1; touching = true; }
                    continue;
                }
                const double depth = std::min(radius + f.density / steep, 0.3);
                if (depth <= 1.0e-4) continue;
                touching = true;
                const auto normal = -f.gradient / steep;
                if (i == 0 && normal.y > 0.6) {
                    feet.y += std::min(depth / normal.y, 0.3);
                    contact.ground = true;
                } else {
                    feet += normal * depth;
                    (normal.y < -0.5 ? contact.ceiling : contact.wall) = true;
                }
            }
            if (!touching) break;
        }
    }
    return contact;
}
} // namespace ashfall
