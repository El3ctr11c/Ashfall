#pragma once
#include "ashfall/persistence.hpp"
#include "ashfall/terrain.hpp"
#include <memory>
#include <optional>
#include <vector>
namespace ashfall {
struct WorldStats {
    std::size_t resident{}, pending{}, dirtyEdits{};
    double lastGenerationMs{}, lastMeshMs{};
};
class World {
public:
    World(SaveStore& store, int radius, unsigned workers);
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    // Synchronously loads only the spawn column, then streams the neighborhood.
    void loadSpawn(double x, double z);
    void update(double x, double z); // bounded scheduling and completion work
    [[nodiscard]] Block block(int x, int y, int z) const; // unloaded = solid barrier
    [[nodiscard]] bool loaded(int x, int z) const;
    bool setBlock(BlockPos pos, Block block);
    void save(const PlayerState& player);
    [[nodiscard]] std::vector<MeshUpdate> takeMeshUpdates();
    [[nodiscard]] std::vector<ChunkPos> residentChunks() const;
    [[nodiscard]] WorldStats stats() const;
    [[nodiscard]] int radius() const;
    [[nodiscard]] const Terrain& terrain() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace ashfall
