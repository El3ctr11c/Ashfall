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
// Interpolated terrain at a point; see Sample for the sign convention.
struct Field {
    double density{};
    glm::dvec3 gradient{};
};
struct RayHit {
    glm::dvec3 position{}, normal{};
    Material material{};
    double distance{};
};
enum class SculptMode : std::uint8_t { Dig, Raise, Flatten };
struct Brush {
    SculptMode mode{};
    glm::dvec3 center{};
    double radius = 1.8;
    double rate = 1.0e3; // most a sample may change; the default finishes in one call
    glm::dvec3 normal{0, 1, 0}; // plane for Flatten
    double soil = 1.0e9; // volume available for raising
    std::optional<glm::dvec3> body; // feet of someone who must not be buried
};
struct SculptResult {
    bool changed = false;
    double soil{}, iron{}, crystal{}, scrap{}; // volume gained; soil is negative when raising
    struct Fallen { PropKind kind; glm::dvec3 position; };
    std::vector<Fallen> fallen;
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
    [[nodiscard]] Sample sample(int x, int y, int z) const; // unloaded = solid
    [[nodiscard]] Field field(glm::dvec3 p) const;
    [[nodiscard]] bool solid(glm::dvec3 p) const { return field(p).density > 0.0; }
    [[nodiscard]] bool loaded(double x, double z) const;
    [[nodiscard]] double exposure(glm::dvec3 p) const; // 1 under open sky, toward 0 underground
    [[nodiscard]] std::vector<glm::dvec4> obstacles(glm::dvec3 p) const; // nearby prop bases and radii
    SculptResult sculpt(const Brush& brush);
    struct Find { PropKind kind{}; glm::dvec3 position{}; };
    // The searchable prop within reach that is closest to where the player faces.
    [[nodiscard]] std::optional<Find> find(glm::dvec3 feet, glm::dvec3 direction, double reach) const;
    SculptResult take(const Find& find); // removes the prop for good; it is reported as fallen
    void save(const PlayerState& player);
    [[nodiscard]] std::vector<MeshUpdate> takeMeshUpdates();
    [[nodiscard]] std::vector<ChunkPos> residentChunks() const;
    [[nodiscard]] WorldStats stats() const;
    [[nodiscard]] int radius() const;
    [[nodiscard]] const Terrain& terrain() const;
private:
    struct Impl;
    struct Change { int x, y, z; Sample sample; };
    void commit(const std::vector<Change>& changes, glm::ivec3 lo, glm::ivec3 hi, SculptResult& result);
    std::unique_ptr<Impl> impl_;
};
[[nodiscard]] std::optional<RayHit> raycast(const World& world, glm::dvec3 origin, glm::dvec3 direction, double reach);

struct Contact { bool ground = false, ceiling = false, wall = false; };
// Moves an upright capsule standing on `feet` and pushes it out of terrain and props.
// Walkable slopes lift it straight up, so standing still never slides.
Contact moveBody(const World& world, glm::dvec3& feet, glm::dvec3 motion, double radius, double height);
} // namespace ashfall
