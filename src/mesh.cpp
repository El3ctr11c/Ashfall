#include "ashfall/terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace ashfall {
namespace {
constexpr int Cells = ChunkSize + 1; // cells -1..15 in x and z
std::size_t cellIndex(int x, int y, int z) {
    return static_cast<std::size_t>((y * Cells + z + 1) * Cells + x + 1);
}
} // namespace

// Naive surface nets: one vertex per cell the surface crosses, one quad per crossed
// edge. Each edge belongs to exactly one column and the halo gives neighbors the same
// border vertices, so columns join without cracks or overlaps.
Mesh buildMesh(const ChunkData& chunk) {
    Mesh mesh;
    mesh.vertices.reserve(1024);
    mesh.indices.reserve(6144);
    std::array<int, PaddedWidth * PaddedWidth> tops{}; // highest solid sample per column of samples
    const auto top = [&tops](int x, int z) -> int& { return tops[static_cast<std::size_t>((z + 1) * PaddedWidth + x + 1)]; };
    int highest = 0;
    for (int z = -1; z <= ChunkSize; ++z) for (int x = -1; x <= ChunkSize; ++x) {
        int y = WorldHeight;
        while (y > -1 && !chunk.get(x, y, z).solid()) --y;
        top(x, z) = y;
        highest = std::max(highest, y);
    }
    const int layers = std::min(highest + 1, WorldHeight - 1);
    std::vector<std::uint32_t> cells(static_cast<std::size_t>(Cells * Cells * (layers + 1)), ~0U);

    for (int y = 0; y <= layers; ++y) for (int z = -1; z < ChunkSize; ++z) for (int x = -1; x < ChunkSize; ++x) {
        std::array<const Sample*, 8> corner{};
        unsigned mask = 0;
        for (int i = 0; i < 8; ++i) {
            const auto index = static_cast<std::size_t>(i);
            corner[index] = &chunk.get(x + (i & 1), y + (i >> 1 & 1), z + (i >> 2));
            if (corner[index]->solid()) mask |= 1U << i;
        }
        if (mask == 0U || mask == 255U) continue;
        glm::vec3 sum(0.0F);
        int crossings = 0;
        for (int i = 0; i < 8; ++i) for (int bit = 1; bit <= 4; bit *= 2) {
            const int j = i | bit;
            if (i == j || (mask >> i & 1U) == (mask >> j & 1U)) continue;
            const float a = corner[static_cast<std::size_t>(i)]->density, b = corner[static_cast<std::size_t>(j)]->density;
            const float t = a / (a - b);
            glm::vec3 p(i & 1, i >> 1 & 1, i >> 2);
            p[bit == 1 ? 0 : (bit == 2 ? 1 : 2)] = t;
            sum += p;
            ++crossings;
        }
        const glm::vec3 local = sum / static_cast<float>(crossings);
        // The solid corner nearest the surface names the visible layer.
        const Sample* visible = nullptr;
        for (const auto* s : corner) if (s->solid() && (!visible || s->density < visible->density)) visible = s;
        const float height = static_cast<float>(y) + local.y;
        float exposure = 0.0F;
        for (int i = 0; i < 4; ++i) {
            const float covered = std::max(0.0F, static_cast<float>(top(x + (i & 1), z + (i >> 1))) - height);
            exposure += std::exp(-covered / 5.0F) * 0.25F;
        }
        const auto fixed = [](float v) { return static_cast<std::uint16_t>(std::lround(v * Vertex::Scale)); };
        cells[cellIndex(x, y, z)] = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back({fixed(static_cast<float>(x + 1) + local.x), fixed(height), fixed(static_cast<float>(z + 1) + local.z),
                                 static_cast<std::uint8_t>(visible->material()),
                                 static_cast<std::uint8_t>(std::lround(exposure * 255.0F))});
    }

    constexpr std::array<std::array<int, 3>, 3> Axes = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (int y = 1; y <= layers; ++y) for (int z = 0; z < ChunkSize; ++z) for (int x = 0; x < ChunkSize; ++x) {
        const bool inside = chunk.get(x, y, z).solid();
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto& e = Axes[axis];
            if (inside == chunk.get(x + e[0], y + e[1], z + e[2]).solid()) continue;
            const auto& u = Axes[(axis + 1) % 3];
            const auto& v = Axes[(axis + 2) % 3];
            // Counterclockwise when seen from the positive end of the edge.
            std::array<std::uint32_t, 4> quad = {
                cells[cellIndex(x - u[0] - v[0], y - u[1] - v[1], z - u[2] - v[2])], cells[cellIndex(x - v[0], y - v[1], z - v[2])],
                cells[cellIndex(x, y, z)], cells[cellIndex(x - u[0], y - u[1], z - u[2])]};
            if (!inside) std::swap(quad[1], quad[3]);
            const auto length2 = [&mesh](std::uint32_t i, std::uint32_t j) {
                const auto &a = mesh.vertices[i], &b = mesh.vertices[j];
                const int dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                return dx * dx + dy * dy + dz * dz;
            };
            // Splitting along the shorter diagonal avoids slivers on ridges. Both triangles
            // end on the same vertex, which names the material drawn across the whole quad.
            if (length2(quad[0], quad[2]) <= length2(quad[1], quad[3])) {
                mesh.indices.insert(mesh.indices.end(), {quad[1], quad[2], quad[0], quad[2], quad[3], quad[0]});
            } else {
                mesh.indices.insert(mesh.indices.end(), {quad[2], quad[3], quad[1], quad[3], quad[0], quad[1]});
            }
        }
    }
    return mesh;
}
} // namespace ashfall
