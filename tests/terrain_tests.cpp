#include "ashfall/terrain.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(std::string("terrain: ") + message);
}

void checkWinding(const ashfall::Mesh& mesh) {
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto a = mesh.vertices.at(mesh.indices[i]);
        const auto b = mesh.vertices.at(mesh.indices[i + 1]);
        const auto c = mesh.vertices.at(mesh.indices[i + 2]);
        const std::array<int, 3> ab = {int(b.x) - a.x, int(b.y) - a.y, int(b.z) - a.z};
        const std::array<int, 3> ac = {int(c.x) - a.x, int(c.y) - a.y, int(c.z) - a.z};
        const std::array<int, 3> normal = {ab[1] * ac[2] - ab[2] * ac[1],
            ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
        const int axis = a.face / 2;
        const int sign = a.face % 2 ? 1 : -1;
        require(normal[axis] * sign > 0, "triangle must face outward");
        require(normal[(axis + 1) % 3] == 0 && normal[(axis + 2) % 3] == 0,
                "triangle must be axis aligned");
    }
}
} // namespace

void testTerrain() {
    using namespace ashfall;
    require(floorDiv(-1, 16) == -1 && floorDiv(-16, 16) == -1 && floorDiv(-17, 16) == -2,
            "negative world positions must use floor division");
    const Terrain terrain(713);
    const auto a = terrain.generate({-1, -1});
    const auto again = terrain.generate({-1, -1});
    require(a.blocks == again.blocks, "terrain must be deterministic");
    require(a.blocks != Terrain(714).generate({-1, -1}).blocks, "seed must change terrain");
    const auto east = terrain.generate({0, -1});
    const auto south = terrain.generate({-1, 0});
    for (int y = -1; y <= WorldHeight; ++y) {
        for (int i = -1; i <= ChunkSize; ++i) {
            require(a.get(ChunkSize, y, i) == east.get(0, y, i), "east halo seam");
            require(a.get(ChunkSize - 1, y, i) == east.get(-1, y, i), "west halo seam");
            require(a.get(i, y, ChunkSize) == south.get(i, y, 0), "south halo seam");
            require(a.get(i, y, ChunkSize - 1) == south.get(i, y, -1), "north halo seam");
        }
    }
    std::array<std::size_t, BlockCount> materials{};
    for (int cz = -2; cz <= 2; ++cz) {
        for (int cx = -2; cx <= 2; ++cx) {
            const auto column = terrain.generate({cx, cz});
            for (int z = 0; z < ChunkSize; ++z) {
                for (int x = 0; x < ChunkSize; ++x) {
                    require(column.get(x, 0, z) == Block::Bedrock, "sealed bedrock floor");
                    require(column.get(x, WorldHeight, z) == Block::Air, "open sky halo");
                    const int height = terrain.height(cx * ChunkSize + x, cz * ChunkSize + z);
                    for (int y = 1; y < height - 4; ++y) {
                        ++materials[static_cast<std::size_t>(column.get(x, y, z))];
                    }
                    for (int y = height + 1; y < WorldHeight; ++y) {
                        if (column.get(x, y, z) == Block::Log) ++materials[static_cast<std::size_t>(Block::Log)];
                    }
                }
            }
        }
    }
    require(materials[static_cast<std::size_t>(Block::Ore)] > 0, "ore deposits must exist");
    require(materials[static_cast<std::size_t>(Block::Air)] > 0, "underground caves must exist");
    require(materials[static_cast<std::size_t>(Block::Log)] > 0, "harvestable trees must exist");
    ChunkData empty;
    require(buildMesh(empty).vertices.empty(), "air column has no geometry");
    empty.set(-1, 8, 8, Block::Stone);
    require(buildMesh(empty).vertices.empty(), "halo never emits geometry");
    ChunkData cube;
    cube.set(8, 8, 8, Block::Stone);
    const auto one = buildMesh(cube);
    require(one.quads() == 6 && one.vertices.size() == 24, "isolated cube needs six faces");
    checkWinding(one);
    cube.set(9, 8, 8, Block::Stone);
    const auto two = buildMesh(cube);
    require(two.quads() == 6, "same-material adjacent voxels greedily merge");
    checkWinding(two);
    cube.set(9, 8, 8, Block::Dirt);
    require(buildMesh(cube).quads() == 10, "different materials retain surface boundaries");
    ChunkData border;
    border.set(0, 10, 5, Block::Stone);
    border.set(-1, 10, 5, Block::Stone);
    const auto borderMesh = buildMesh(border);
    require(borderMesh.quads() == 5, "neighbor halo hides shared face");
    checkWinding(borderMesh);
    ChunkData solid;
    for (int y = 0; y < WorldHeight; ++y)
        for (int z = 0; z < ChunkSize; ++z)
            for (int x = 0; x < ChunkSize; ++x) solid.set(x, y, z, Block::Stone);
    const auto full = buildMesh(solid);
    require(full.quads() == 6, "entire solid column must collapse to six quads");
    checkWinding(full);
    bool rejected = false;
    try { static_cast<void>(terrain.generate({WorldLimit / ChunkSize, 0})); }
    catch (const std::out_of_range&) { rejected = true; }
    require(rejected, "out-of-range columns must be rejected before arithmetic");
}
