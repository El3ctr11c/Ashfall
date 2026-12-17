#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ashfall {
inline constexpr int ChunkSize = 16;
inline constexpr int WorldHeight = 96;
inline constexpr int WorldLimit = 8'000'000;
inline constexpr int PaddedWidth = ChunkSize + 2;
inline constexpr int PaddedHeight = WorldHeight + 2;
inline constexpr std::uint32_t GeneratorVersion = 1;

enum class Block : std::uint8_t {
    Air, Grass, Dirt, Stone, Sand, Log, Leaves, Planks, Glass, Ore, Bedrock, Count
};
inline constexpr std::size_t BlockCount = static_cast<std::size_t>(Block::Count);
struct BlockInfo {
    std::string_view name;
    std::array<std::uint8_t, 3> color;
    float hardness;
    bool solid;
    Block drop;
};
extern const std::array<BlockInfo, BlockCount> Blocks;
inline const BlockInfo& info(Block b) { return Blocks.at(static_cast<std::size_t>(b)); }
inline bool validBlock(int b) { return b >= 0 && b < static_cast<int>(Block::Count); }
inline int floorDiv(int value, int divisor) {
    const int q = value / divisor;
    return q - (value % divisor < 0 ? 1 : 0);
}
struct ChunkPos {
    int x{}, z{};
    bool operator==(const ChunkPos&) const = default;
};
struct ChunkHash {
    std::size_t operator()(ChunkPos p) const noexcept {
        const auto x = static_cast<std::uint64_t>(static_cast<std::uint32_t>(p.x));
        const auto z = static_cast<std::uint32_t>(p.z);
        auto h = (x << 32U) | z;
        h ^= h >> 30U; h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27U; h *= 0x94d049bb133111ebULL;
        return static_cast<std::size_t>(h ^ (h >> 31U));
    }
};
struct BlockPos {
    int x{}, y{}, z{};
    bool operator==(const BlockPos&) const = default;
};
struct Edit { BlockPos pos; Block block; };

// One-cell halo makes meshing independent of which adjacent columns are resident.
struct ChunkData {
    std::array<Block, PaddedWidth * PaddedHeight * PaddedWidth> blocks{};
    static constexpr std::size_t index(int x, int y, int z) {
        return static_cast<std::size_t>((y + 1) * PaddedWidth * PaddedWidth +
                                        (z + 1) * PaddedWidth + x + 1);
    }
    Block get(int x, int y, int z) const { return blocks[index(x, y, z)]; }
    void set(int x, int y, int z, Block b) { blocks[index(x, y, z)] = b; }
};

// Compact, chunk-local vertices; one byte each for local XYZ and material.
// Face is 2*axis + (positive ? 1 : 0). Renderer derives normal and texture plane.
struct Vertex {
    std::uint8_t x, y, z, material;
    std::uint8_t face, shade, reserved0{}, reserved1{};
};
static_assert(sizeof(Vertex) == 8);
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::size_t quads() const { return indices.size() / 6; }
};
struct MeshUpdate { ChunkPos pos; Mesh mesh; };
using Inventory = std::array<std::uint32_t, BlockCount>;
inline constexpr std::array<Block, 9> Hotbar = {
    Block::Dirt, Block::Stone, Block::Log, Block::Planks, Block::Glass,
    Block::Sand, Block::Leaves, Block::Ore, Block::Grass
};
struct PlayerState {
    double x = 0.5, y = 60.0, z = 0.5;
    float yaw = -90.0F, pitch = 0.0F;
    Inventory inventory{};
    int selected = 0;
    double health = 100.0; // zero means waiting to respawn
    double dayTime = 0.28; // normalized day, persisted with the player
};
} // namespace ashfall
