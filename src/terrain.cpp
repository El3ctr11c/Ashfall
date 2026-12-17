#include "ashfall/terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace ashfall {

const std::array<BlockInfo, BlockCount> Blocks = {{
    {"AIR",     {0,   0,   0},   0.0F, false, Block::Air},
    {"GRASS",   {102, 104, 62},  0.28F, true, Block::Dirt},
    {"DIRT",    {112, 70,  52},  0.28F, true, Block::Dirt},
    {"STONE",   {124, 120, 126}, 0.85F, true, Block::Stone},
    {"SAND",    {176, 146, 106}, 0.22F, true, Block::Sand},
    {"LOG",     {92,  64,  50},  0.65F, true, Block::Log},
    {"LEAVES",  {142, 42,  36},  0.15F, true, Block::Leaves},
    {"PLANKS",  {158, 104, 62},  0.45F, true, Block::Planks},
    {"GLASS",   {118, 192, 200}, 0.20F, true, Block::Glass},
    {"IRON ORE",{206, 104, 48},  1.15F, true, Block::Ore},
    {"BEDROCK", {42,  36,  42}, -1.0F, true, Block::Bedrock},
}};

namespace {

// Integer hashing keeps the generator independent of platform RNG libraries.
std::uint32_t hash(int x, int y, int z, std::uint32_t seed) {
    auto h = seed ^ (static_cast<std::uint32_t>(x) * 0x9e3779b9U);
    h ^= static_cast<std::uint32_t>(y) * 0x85ebca6bU;
    h ^= static_cast<std::uint32_t>(z) * 0xc2b2ae35U;
    h ^= h >> 16U; h *= 0x7feb352dU;
    h ^= h >> 15U; h *= 0x846ca68bU;
    return h ^ (h >> 16U);
}

double lattice(int x, int y, int z, std::uint32_t seed) {
    return static_cast<double>(hash(x, y, z, seed) & 0xffffU) / 32767.5 - 1.0;
}

double smooth(double t) { return t * t * (3.0 - 2.0 * t); }
double mix(double a, double b, double t) { return a + (b - a) * t; }

double noise2(double x, double z, std::uint32_t seed) {
    const int ix = static_cast<int>(std::floor(x));
    const int iz = static_cast<int>(std::floor(z));
    const double tx = smooth(x - ix), tz = smooth(z - iz);
    return mix(mix(lattice(ix, 0, iz, seed), lattice(ix + 1, 0, iz, seed), tx),
               mix(lattice(ix, 0, iz + 1, seed), lattice(ix + 1, 0, iz + 1, seed), tx), tz);
}

double noise3(double x, double y, double z, std::uint32_t seed) {
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const int iz = static_cast<int>(std::floor(z));
    const double tx = smooth(x - ix), ty = smooth(y - iy), tz = smooth(z - iz);
    const double a = mix(lattice(ix, iy, iz, seed), lattice(ix + 1, iy, iz, seed), tx);
    const double b = mix(lattice(ix, iy + 1, iz, seed), lattice(ix + 1, iy + 1, iz, seed), tx);
    const double c = mix(lattice(ix, iy, iz + 1, seed), lattice(ix + 1, iy, iz + 1, seed), tx);
    const double d = mix(lattice(ix, iy + 1, iz + 1, seed), lattice(ix + 1, iy + 1, iz + 1, seed), tx);
    return mix(mix(a, b, ty), mix(c, d, ty), tz);
}

double climate(int x, int z, std::uint32_t seed) {
    return noise2(static_cast<double>(x) / 180.0, static_cast<double>(z) / 180.0, seed ^ 0x7a66U);
}

Block surface(int x, int z, int height, std::uint32_t seed) {
    if (climate(x, z, seed) > 0.35) return Block::Sand;
    if (height > 61) return Block::Stone;
    return Block::Grass;
}

} // namespace

int Terrain::height(int x, int z) const {
    const double broad = noise2(static_cast<double>(x) / 140.0,
                                static_cast<double>(z) / 140.0, seed_);
    const double hill = noise2(static_cast<double>(x) / 43.0,
                               static_cast<double>(z) / 43.0, seed_ ^ 0x92b1U);
    const double detail = noise2(static_cast<double>(x) / 14.0,
                                 static_cast<double>(z) / 14.0, seed_ ^ 0x112fU);
    const double mountains = std::max(0.0, broad - 0.1) * 23.0;
    return std::clamp(static_cast<int>(std::floor(35.0 + broad * 12.0 + hill * 8.0 +
                                                 detail * 2.5 + mountains)), 12, WorldHeight - 12);
}

ChunkData Terrain::generate(ChunkPos pos) const {
    // Keep multiplication and the small tree margin inside representable world space.
    if (pos.x < -WorldLimit / ChunkSize || pos.x >= WorldLimit / ChunkSize ||
        pos.z < -WorldLimit / ChunkSize || pos.z >= WorldLimit / ChunkSize) {
        throw std::out_of_range("Terrain column is outside world bounds");
    }
    ChunkData chunk;
    const int baseX = pos.x * ChunkSize, baseZ = pos.z * ChunkSize;
    std::array<int, PaddedWidth * PaddedWidth> heights{};
    std::array<Block, PaddedWidth * PaddedWidth> surfaces{};
    for (int z = -1; z <= ChunkSize; ++z) {
        for (int x = -1; x <= ChunkSize; ++x) {
            const auto index = static_cast<std::size_t>((z + 1) * PaddedWidth + x + 1);
            heights[index] = height(baseX + x, baseZ + z);
            surfaces[index] = surface(baseX + x, baseZ + z, heights[index], seed_);
        }
    }

    // Values at four-block lattice points are shared by all voxels in each cell.
    // Interpolation replaces per-voxel 3D noise evaluation while remaining seamless
    // across negative coordinates and independently generated neighboring columns.
    constexpr int CaveStep = 4;
    constexpr int CaveWidth = ChunkSize / CaveStep + 3;
    constexpr int CaveHeight = WorldHeight / CaveStep + 1;
    std::array<double, CaveWidth * CaveWidth * CaveHeight> caves{};
    const auto caveIndex = [](int x, int y, int z) {
        return static_cast<std::size_t>((y * CaveWidth + z) * CaveWidth + x);
    };
    for (int y = 0; y < CaveHeight; ++y) {
        for (int z = 0; z < CaveWidth; ++z) {
            for (int x = 0; x < CaveWidth; ++x) {
                const double wx = static_cast<double>(baseX + (x - 1) * CaveStep);
                const double wz = static_cast<double>(baseZ + (z - 1) * CaveStep);
                caves[caveIndex(x, y, z)] = noise3(wx / 21.0, y * CaveStep / 11.0,
                                                  wz / 21.0, seed_ ^ 0xc44eU);
            }
        }
    }

    for (int y = -1; y < WorldHeight; ++y) {
        for (int z = -1; z <= ChunkSize; ++z) {
            for (int x = -1; x <= ChunkSize; ++x) {
                const auto index = static_cast<std::size_t>((z + 1) * PaddedWidth + x + 1);
                const int ground = heights[index];
                if (y > ground) continue;
                Block block = Block::Stone;
                if (y <= 0) {
                    block = Block::Bedrock;
                } else if (y == ground) {
                    block = surfaces[index];
                } else if (y > ground - 4) {
                    block = surfaces[index] == Block::Sand ? Block::Sand : Block::Dirt;
                } else {
                    if (y > 4) {
                        const int cx = floorDiv(x, CaveStep) + 1;
                        const int cy = y / CaveStep;
                        const int cz = floorDiv(z, CaveStep) + 1;
                        const double tx = static_cast<double>(x - (cx - 1) * CaveStep) / CaveStep;
                        const double ty = static_cast<double>(y % CaveStep) / CaveStep;
                        const double tz = static_cast<double>(z - (cz - 1) * CaveStep) / CaveStep;
                        const double a = mix(caves[caveIndex(cx, cy, cz)], caves[caveIndex(cx + 1, cy, cz)], tx);
                        const double b = mix(caves[caveIndex(cx, cy + 1, cz)], caves[caveIndex(cx + 1, cy + 1, cz)], tx);
                        const double c = mix(caves[caveIndex(cx, cy, cz + 1)], caves[caveIndex(cx + 1, cy, cz + 1)], tx);
                        const double d = mix(caves[caveIndex(cx, cy + 1, cz + 1)], caves[caveIndex(cx + 1, cy + 1, cz + 1)], tx);
                        if (mix(mix(a, b, ty), mix(c, d, ty), tz) > 0.43) {
                            block = Block::Air;
                        }
                    }
                    // Cluster ore in small seams rather than independently scattering
                    // many visually noisy, unmergeable faces through the entire rock.
                    if (block == Block::Stone && y < ground - 7 &&
                        hash(floorDiv(baseX + x, 3), y / 3, floorDiv(baseZ + z, 3), seed_ ^ 0x0aeU) % 37U == 0U) {
                        block = Block::Ore;
                    }
                }
                chunk.set(x, y, z, block);
            }
        }
    }

    constexpr int TreeGrid = 7;
    constexpr int CrownRadius = 2;
    const int firstCellX = floorDiv(baseX - 1 - CrownRadius, TreeGrid);
    const int firstCellZ = floorDiv(baseZ - 1 - CrownRadius, TreeGrid);
    const int lastCellX = floorDiv(baseX + ChunkSize + CrownRadius, TreeGrid);
    const int lastCellZ = floorDiv(baseZ + ChunkSize + CrownRadius, TreeGrid);
    const auto setTree = [&chunk](int x, int y, int z, Block block) {
        if (x < -1 || x > ChunkSize || z < -1 || z > ChunkSize || y <= 0 || y >= WorldHeight) return;
        if (block == Block::Log || chunk.get(x, y, z) == Block::Air) chunk.set(x, y, z, block);
    };
    for (int cz = firstCellZ; cz <= lastCellZ; ++cz) {
        for (int cx = firstCellX; cx <= lastCellX; ++cx) {
            const auto h = hash(cx, 0, cz, seed_ ^ 0xf0ae57U);
            const int wx = cx * TreeGrid + static_cast<int>((h >> 8U) % TreeGrid);
            const int wz = cz * TreeGrid + static_cast<int>((h >> 16U) % TreeGrid);
            const int ground = height(wx, wz);
            if (surface(wx, wz, ground, seed_) != Block::Grass) continue;
            const unsigned density = climate(wx, wz, seed_) < -0.05 ? 65U : 30U;
            if (h % 100U >= density) continue;
            const int x = wx - baseX, z = wz - baseZ;
            const int trunkHeight = 4 + static_cast<int>((h >> 24U) % 3U);
            for (int y = ground + 1; y <= ground + trunkHeight; ++y) setTree(x, y, z, Block::Log);
            for (int dy = -2; dy <= 1; ++dy) {
                const int radius = dy == 1 ? 1 : CrownRadius;
                for (int dz = -radius; dz <= radius; ++dz) {
                    for (int dx = -radius; dx <= radius; ++dx) {
                        if (std::abs(dx) == radius && std::abs(dz) == radius) continue;
                        setTree(x + dx, ground + trunkHeight + dy, z + dz, Block::Leaves);
                    }
                }
            }
        }
    }
    return chunk;
}

} // namespace ashfall
