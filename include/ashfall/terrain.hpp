#pragma once
#include "ashfall/types.hpp"
#include <functional>
#include <memory>
namespace ashfall {
struct Biome { double city{}, burnt{}; }; // strengths from 0 to 1; both zero is wilderness

// Remains of the people who lived here. Ruins are part of the terrain field, so they can
// be dug, blasted, and walked on like any other ground.
enum class RuinKind : std::uint8_t { Building, Tower, Columns, Mound, Bunker };
struct Ruin {
    RuinKind kind{};
    glm::dvec3 base{}; // middle of the ground floor, on whole coordinates
    glm::dvec2 half{}; // distance from the middle to the walls
    double height{};
    Material wall{};
    std::uint32_t roll{};
    // Visits the samples at one point of the ground plan, bottom to top. `solid` is the
    // ruin's own density; terrain should first be lowered to `carve`.
    using Visitor = std::function<void(int y, double solid, double carve, Material wall)>;
    void shape(double x, double z, const Visitor& visit) const;
    [[nodiscard]] int finds() const; // things worth searching inside
    static constexpr double Skirt = 5.0; // rubble reaches this far beyond the walls
};
class Terrain {
public:
    static constexpr int SettledCell = 32;
    // Squares of SettledCell units listed as settled keep the landscape they had before
    // ruins existed, so worlds that were already played in stay as they were.
    explicit Terrain(std::uint32_t seed, std::vector<glm::ivec2> settled = {});
    // Surface before overhangs, caves, ruins, and edits.
    [[nodiscard]] double height(double x, double z) const;
    [[nodiscard]] Material surface(double x, double z, double slope) const;
    [[nodiscard]] Biome biome(double x, double z) const;
    [[nodiscard]] ChunkData generate(ChunkPos pos) const;
    // Every ruin that can reach into the given area.
    [[nodiscard]] std::vector<Ruin> ruins(double minX, double minZ, double maxX, double maxZ) const;
    // Scenery for freshly generated data; call before applying edits.
    [[nodiscard]] std::vector<Prop> props(ChunkPos pos, const ChunkData& pristine) const;
    [[nodiscard]] std::uint32_t seed() const { return seed_; }
private:
    [[nodiscard]] double newLand(double x, double z) const;
    [[nodiscard]] double cityGround(double x, double z) const;
    [[nodiscard]] double burntGround(double x, double z) const;
    [[nodiscard]] double trench(double x, double z) const;
    [[nodiscard]] static bool onStreet(double x, double z);
    std::uint32_t seed_;
    std::shared_ptr<const std::vector<glm::ivec2>> settled_;
};
[[nodiscard]] Mesh buildMesh(const ChunkData& chunk);
} // namespace ashfall
