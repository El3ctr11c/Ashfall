#pragma once
#include "ashfall/types.hpp"
namespace ashfall {
class Terrain {
public:
    explicit Terrain(std::uint32_t seed) : seed_(seed) {}
    [[nodiscard]] int height(int x, int z) const;
    [[nodiscard]] ChunkData generate(ChunkPos pos) const;
    [[nodiscard]] std::uint32_t seed() const { return seed_; }
private:
    std::uint32_t seed_;
};
[[nodiscard]] Mesh buildMesh(const ChunkData& chunk);
} // namespace ashfall
