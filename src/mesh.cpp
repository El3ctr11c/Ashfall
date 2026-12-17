#include "ashfall/terrain.hpp"

#include <array>
#include <cstdint>

namespace ashfall {

Mesh buildMesh(const ChunkData& chunk) {
    Mesh mesh;
    mesh.vertices.reserve(4096);
    mesh.indices.reserve(6144);
    constexpr std::array<int, 3> dimensions = {ChunkSize, WorldHeight, ChunkSize};
    constexpr std::array<std::uint8_t, 6> shades = {192, 211, 133, 255, 177, 224};
    // The largest slice is height * width; zero marks faces hidden by neighbors.
    std::array<std::uint8_t, WorldHeight * ChunkSize> mask{};

    for (int axis = 0; axis < 3; ++axis) {
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        const int width = dimensions[u], height = dimensions[v];
        for (int positive = 0; positive <= 1; ++positive) {
            const auto face = static_cast<std::uint8_t>(axis * 2 + positive);
            for (int slice = 0; slice < dimensions[axis]; ++slice) {
                std::array<int, 3> p{};
                p[axis] = slice;
                for (int j = 0; j < height; ++j) {
                    p[v] = j;
                    for (int i = 0; i < width; ++i) {
                        p[u] = i;
                        const Block a = chunk.get(p[0], p[1], p[2]);
                        p[axis] = slice + (positive ? 1 : -1);
                        const Block b = chunk.get(p[0], p[1], p[2]);
                        p[axis] = slice;
                        mask[static_cast<std::size_t>(j * width + i)] =
                            a != Block::Air && b == Block::Air ? static_cast<std::uint8_t>(a) : 0;
                    }
                }

                for (int j = 0; j < height; ++j) {
                    for (int i = 0; i < width;) {
                        const auto material = mask[static_cast<std::size_t>(j * width + i)];
                        if (material == 0) { ++i; continue; }
                        int runWidth = 1;
                        while (i + runWidth < width &&
                               mask[static_cast<std::size_t>(j * width + i + runWidth)] == material) ++runWidth;
                        int runHeight = 1;
                        bool extend = true;
                        while (j + runHeight < height && extend) {
                            for (int k = 0; k < runWidth; ++k) {
                                if (mask[static_cast<std::size_t>((j + runHeight) * width + i + k)] != material) {
                                    extend = false;
                                    break;
                                }
                            }
                            if (extend) ++runHeight;
                        }

                        p[axis] = slice + positive;
                        p[u] = i;
                        p[v] = j;
                        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
                        const auto emit = [&mesh, &p, &shades, material, face]() {
                            mesh.vertices.push_back({static_cast<std::uint8_t>(p[0]),
                                static_cast<std::uint8_t>(p[1]), static_cast<std::uint8_t>(p[2]),
                                material, face, shades[face]});
                        };
                        emit();
                        p[u] += runWidth; emit();
                        p[v] += runHeight; emit();
                        p[u] -= runWidth; emit();
                        if (positive) {
                            mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2,
                                                                    first, first + 2, first + 3});
                        } else {
                            mesh.indices.insert(mesh.indices.end(), {first, first + 2, first + 1,
                                                                    first, first + 3, first + 2});
                        }
                        for (int dy = 0; dy < runHeight; ++dy) {
                            for (int dx = 0; dx < runWidth; ++dx) {
                                mask[static_cast<std::size_t>((j + dy) * width + i + dx)] = 0;
                            }
                        }
                        i += runWidth;
                    }
                }
            }
        }
    }
    return mesh;
}

} // namespace ashfall
