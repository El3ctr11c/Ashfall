#pragma once
#include "ashfall/types.hpp"
namespace ashfall {
class Terrain {
public:
    explicit Terrain(std::uint32_t seed) : seed_(seed) {}
    // Natural surface before overhangs, caves, and edits.
    [[nodiscard]] double height(double x, double z) const;
    [[nodiscard]] Material surface(double x, double z, double slope) const;
    [[nodiscard]] ChunkData generate(ChunkPos pos) const;
    // Scenery for freshly generated data; call before applying edits.
    [[nodiscard]] std::vector<Prop> props(ChunkPos pos, const ChunkData& pristine) const;
    [[nodiscard]] std::uint32_t seed() const { return seed_; }
private:
    std::uint32_t seed_;
};
[[nodiscard]] Mesh buildMesh(const ChunkData& chunk);
} // namespace ashfall
