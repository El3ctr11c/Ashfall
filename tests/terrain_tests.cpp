#include "ashfall/terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>

namespace {
using namespace ashfall;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(std::string("terrain: ") + message);
}
glm::dvec3 place(const Vertex& v) { return glm::dvec3(v.x, v.y, v.z) / 256.0 - glm::dvec3(1, 0, 1); }

ChunkData ball(glm::dvec3 center, double radius) {
    ChunkData data;
    for (int y = -1; y <= WorldHeight; ++y) for (int z = -1; z <= ChunkSize; ++z) for (int x = -1; x <= ChunkSize; ++x) {
        data.set(x, y, z, {Sample::encode(radius - glm::length(glm::dvec3(x, y, z) - center)), static_cast<std::uint8_t>(Material::Rock)});
    }
    return data;
}

// Directed edges, keyed by exact world position. A closed surface uses every edge once
// in each direction; anything else is a crack, an overlap, or flipped winding.
using Point = std::tuple<long, long, long>;
using Edges = std::map<std::pair<Point, Point>, int>;
void collect(Edges& edges, const Mesh& mesh, ChunkPos pos) {
    const auto key = [&](std::uint32_t i) {
        const auto& v = mesh.vertices.at(i);
        return Point{v.x + pos.x * 4096L, v.y, v.z + pos.z * 4096L};
    };
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) for (std::size_t k = 0; k < 3; ++k) {
        const auto a = key(mesh.indices[i + k]), b = key(mesh.indices[i + (k + 1) % 3]);
        if (a != b) ++edges[{a, b}];
    }
}
} // namespace

void testTerrain() {
    require(floorDiv(-1, 16) == -1 && floorDiv(-16, 16) == -1 && floorDiv(-17, 16) == -2, "negative positions must use floor division");
    const Terrain terrain(713);
    const auto a = terrain.generate({-1, -1});
    require(a.samples == terrain.generate({-1, -1}).samples, "terrain must be deterministic");
    require(a.samples != Terrain(714).generate({-1, -1}).samples, "seed must change terrain");
    const auto east = terrain.generate({0, -1}), south = terrain.generate({-1, 0});
    for (int y = -1; y <= WorldHeight; ++y) for (int i = -1; i <= ChunkSize; ++i) {
        require(a.get(ChunkSize, y, i) == east.get(0, y, i) && a.get(ChunkSize - 1, y, i) == east.get(-1, y, i), "east-west halo seam");
        require(a.get(i, y, ChunkSize) == south.get(i, y, 0) && a.get(i, y, ChunkSize - 1) == south.get(i, y, -1), "north-south halo seam");
    }

    // A ball meshes as a closed, outward-facing surface at the right distance.
    const glm::dvec3 center(8.2, 40.4, 7.7);
    const auto sphere = buildMesh(ball(center, 4.5));
    require(sphere.indices.size() > 300, "ball must produce a surface");
    for (const auto& v : sphere.vertices) require(std::abs(glm::length(place(v) - center) - 4.5) < 0.2, "vertices must lie on the surface");
    double volume = 0.0;
    for (std::size_t i = 0; i < sphere.indices.size(); i += 3) {
        const auto p = place(sphere.vertices[sphere.indices[i]]) - center, q = place(sphere.vertices[sphere.indices[i + 1]]) - center,
                   r = place(sphere.vertices[sphere.indices[i + 2]]) - center;
        volume += glm::dot(p, glm::cross(q, r)) / 6.0;
    }
    require(volume > 340.0 && volume < 400.0, "winding must face outward and enclose the ball");
    Edges edges;
    collect(edges, sphere, {0, 0});
    for (const auto& [edge, count] : edges) require(count == 1 && edges.contains({edge.second, edge.first}), "ball must be watertight");
    require(buildMesh(ChunkData{}).indices.empty(), "empty air has no geometry");

    // Real columns join their neighbors exactly: only the outer rim stays open.
    edges.clear();
    std::array<std::size_t, MaterialCount> exposed{};
    std::size_t caves = 0, overhangs = 0, trees = 0, crystals = 0;
    for (int cz = -3; cz <= 3; ++cz) for (int cx = -3; cx <= 3; ++cx) {
        const auto data = terrain.generate({cx, cz});
        const auto mesh = buildMesh(data);
        collect(edges, mesh, {cx, cz});
        for (const auto& v : mesh.vertices) ++exposed[v.material];
        for (const auto& prop : terrain.props({cx, cz}, data)) {
            require(prop.standing(data), "scenery must stand on untouched ground");
            trees += prop.kind == PropKind::Tree;
            crystals += prop.kind == PropKind::Crystal;
            auto dug = data;
            auto sample = dug.get(static_cast<int>(prop.position.x), static_cast<int>(prop.position.y), static_cast<int>(prop.position.z));
            sample.tag |= Sample::EditedBit;
            dug.set(static_cast<int>(prop.position.x), static_cast<int>(prop.position.y), static_cast<int>(prop.position.z), sample);
            require(!prop.standing(dug), "scenery must fall when its ground is edited");
        }
        for (int z = 0; z < ChunkSize; ++z) for (int x = 0; x < ChunkSize; ++x) {
            require(data.get(x, 1, z).solid() && data.get(x, 1, z).material() == Material::Bedrock, "sealed bedrock floor");
            require(!data.get(x, WorldHeight - 3, z).solid(), "open sky");
            const double h = terrain.height(cx * ChunkSize + x, cz * ChunkSize + z);
            for (int y = 3; y < h - 8; ++y) caves += !data.get(x, y, z).solid();
            for (int y = 3; y < WorldHeight - 4; ++y) overhangs += !data.get(x, y, z).solid() && data.get(x, y + 1, z).solid();
        }
    }
    const long lo = -3 * 4096L + 256, hi = 4 * 4096L + 256;
    for (const auto& [edge, count] : edges) {
        const auto rim = [&](const Point& p) {
            return std::get<0>(p) <= lo || std::get<0>(p) >= hi - 256 || std::get<2>(p) <= lo || std::get<2>(p) >= hi - 256;
        };
        // Two sheets may touch along an edge, but each side must still be matched.
        const auto opposite = edges.find({edge.second, edge.first});
        require((opposite != edges.end() && opposite->second == count) || (rim(edge.first) && rim(edge.second)), "columns must join without cracks");
    }
    require(caves > 500 && overhangs > 50, "caves and overhangs must exist");
    require(exposed[static_cast<std::size_t>(Material::Rock)] > 0 && exposed[static_cast<std::size_t>(Material::Iron)] > 0, "rock and iron must be exposed somewhere");
    require(trees + crystals > 0, "scenery must exist");
    bool rejected = false;
    try { static_cast<void>(terrain.generate({WorldLimit / ChunkSize, 0})); }
    catch (const std::out_of_range&) { rejected = true; }
    require(rejected, "out-of-range columns must be rejected");
}
