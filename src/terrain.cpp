#include "ashfall/terrain.hpp"
#include "noise.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace ashfall {

const std::array<MaterialInfo, MaterialCount> Materials = {{
    {"ASH",     {158, 146, 146}, 1.0F},
    {"MOSS",    {150, 44,  44},  1.0F},
    {"SAND",    {178, 128, 84}, 0.8F},
    {"SOIL",    {134, 74,  52},  1.0F},
    {"ROCK",    {104, 88,  104}, 2.2F},
    {"IRON",    {226, 112, 46},  2.8F},
    {"CRYSTAL", {84,  214, 226}, 2.0F},
    {"BEDROCK", {44,  36,  46}, -1.0F},
    {"CONCRETE", {132, 130, 134}, 2.4F},
    {"BRICK",    {140, 72,  58},  1.8F},
    {"MASONRY",  {126, 120, 112}, 2.2F},
    {"PAVEMENT", {74,  70,  78},  2.0F},
    {"SCORCHED EARTH", {58, 48, 48}, 0.9F},
    {"RUSTED METAL", {150, 82, 50}, 2.6F},
}};

namespace {

// 3D noise on a coarse grid shared by every sample between its points. This is far
// cheaper than per-sample noise and stays seamless between columns.
class CoarseField {
public:
    CoarseField(int baseX, int baseZ, double across, double up, std::uint32_t seed) {
        for (int y = 0; y < Tall; ++y) for (int z = 0; z < Wide; ++z) for (int x = 0; x < Wide; ++x) {
            values_[index(x, y, z)] = noise3((baseX + (x - 1) * Step) / across, (y - 1) * Step / up,
                                             (baseZ + (z - 1) * Step) / across, seed);
        }
    }
    [[nodiscard]] double at(int x, int y, int z) const { // column-local sample
        const int cx = floorDiv(x, Step), cy = floorDiv(y, Step), cz = floorDiv(z, Step);
        const double tx = static_cast<double>(x - cx * Step) / Step;
        const double ty = static_cast<double>(y - cy * Step) / Step;
        const double tz = static_cast<double>(z - cz * Step) / Step;
        const auto v = [&](int i, int j, int k) { return values_[index(cx + 1 + i, cy + 1 + j, cz + 1 + k)]; };
        const double a = mix(v(0, 0, 0), v(1, 0, 0), tx), b = mix(v(0, 1, 0), v(1, 1, 0), tx);
        const double c = mix(v(0, 0, 1), v(1, 0, 1), tx), d = mix(v(0, 1, 1), v(1, 1, 1), tx);
        return mix(mix(a, b, ty), mix(c, d, ty), tz);
    }
private:
    static constexpr int Step = 4, Wide = ChunkSize / Step + 3, Tall = WorldHeight / Step + 3;
    static std::size_t index(int x, int y, int z) { return static_cast<std::size_t>((y * Wide + z) * Wide + x); }
    std::array<double, Wide * Wide * Tall> values_{};
};
} // namespace

Terrain::Terrain(std::uint32_t seed, std::vector<glm::ivec2> settled)
    : seed_(seed), settled_(std::make_shared<const std::vector<glm::ivec2>>(std::move(settled))) {}

Biome Terrain::biome(double x, double z) const {
    Biome b;
    const double urban = noise2(x / 170.0, z / 170.0, seed_ ^ 0xc171U);
    b.city = ramp(0.36, 0.47, urban);
    b.burnt = ramp(0.16, 0.30, noise2(x / 150.0, z / 150.0, seed_ ^ 0xb127U)) * (1.0 - ramp(0.16, 0.32, urban));
    const double fresh = b.city > 0.0 || b.burnt > 0.0 ? newLand(x, z) : 0.0;
    b.city *= fresh;
    b.burnt *= fresh;
    return b;
}
double Terrain::newLand(double x, double z) const {
    double nearest = 1.0e9;
    for (const auto cell : *settled_) { // distance to the edge of a settled square
        const double dx = std::max({cell.x * 1.0 * SettledCell - x, x - (cell.x + 1) * 1.0 * SettledCell, 0.0});
        const double dz = std::max({cell.y * 1.0 * SettledCell - z, z - (cell.y + 1) * 1.0 * SettledCell, 0.0});
        nearest = std::min(nearest, dx * dx + dz * dz);
    }
    return ramp(12.0, 60.0, std::sqrt(nearest));
}
double Terrain::cityGround(double x, double z) const { return 39.0 + noise2(x / 150.0, z / 150.0, seed_) * 4.0; }
double Terrain::burntGround(double x, double z) const {
    return 37.0 + noise2(x / 150.0, z / 150.0, seed_) * 6.0 + noise2(x / 30.0, z / 30.0, seed_ ^ 0x5cU) * 1.5;
}
// Approximate distance to the middle of the nearest trench.
double Terrain::trench(double x, double z) const {
    const double wx = x + noise2(x / 8.0, z / 8.0, seed_ ^ 0x7e1U) * 2.5, wz = z + noise2(x / 8.0, z / 8.0, seed_ ^ 0x7e2U) * 2.5;
    const auto line = [&](double a, double b) { return noise2(a / 52.0, b / 52.0, seed_ ^ 0x7e3U); };
    const double here = line(wx, wz), gx = line(wx + 1.0, wz) - here, gz = line(wx, wz + 1.0) - here;
    return std::abs(here) / std::max(0.006, std::sqrt(gx * gx + gz * gz));
}
namespace {
// Height change from at most one blast crater per cell.
double craters(double x, double z, double cell, unsigned chance, double smallest, unsigned spread, double depth, std::uint32_t seed) {
    double change = 0.0;
    const int cellX = static_cast<int>(std::floor(x / cell)), cellZ = static_cast<int>(std::floor(z / cell));
    for (int cz = cellZ - 1; cz <= cellZ + 1; ++cz) for (int cx = cellX - 1; cx <= cellX + 1; ++cx) {
        const auto roll = hash(cx, 11, cz, seed);
        if (roll % 100U >= chance) continue;
        const double radius = smallest + ((roll >> 8U) % (spread * 8U)) / 8.0;
        const double dx = x - (cx + 0.2 + ((roll >> 14U) % 64U) * 0.6 / 63.0) * cell;
        const double dz = z - (cz + 0.2 + ((roll >> 22U) % 64U) * 0.6 / 63.0) * cell;
        const double r = std::sqrt(dx * dx + dz * dz) / radius;
        if (r > 1.7) continue;
        const double rim = (r - 1.05) * 4.5;
        if (r < 1.0) change -= (1.0 - r * r) * radius * depth;
        change += std::exp(-rim * rim) * radius * 0.14;
    }
    return change;
}
} // namespace

double Terrain::height(double x, double z) const {
    double h = 37.0 + noise2(x / 150.0, z / 150.0, seed_) * 10.0 +
               noise2(x / 48.0, z / 48.0, seed_ ^ 0x92b1U) * 6.0 +
               noise2(x / 17.0, z / 17.0, seed_ ^ 0x112fU) * 1.4;
    // Flat-topped mesas with walls too steep to walk up.
    h += ramp(0.22, 0.36, noise2(x / 74.0, z / 74.0, seed_ ^ 0x5e5aU)) * 14.0;
    // Impact craters: at most one per cell, kept inside reach of its neighbors.
    constexpr double Cell = 64.0;
    const int cellX = static_cast<int>(std::floor(x / Cell)), cellZ = static_cast<int>(std::floor(z / Cell));
    for (int cz = cellZ - 1; cz <= cellZ + 1; ++cz) for (int cx = cellX - 1; cx <= cellX + 1; ++cx) {
        const auto roll = hash(cx, 7, cz, seed_ ^ 0xc7a7U);
        if (roll % 100U >= 45U) continue;
        const double radius = 8.0 + (roll >> 8U) % 13U;
        const double dx = x - (cx + 0.25 + ((roll >> 14U) % 64U) / 128.0) * Cell;
        const double dz = z - (cz + 0.25 + ((roll >> 22U) % 64U) / 128.0) * Cell;
        const double r = std::sqrt(dx * dx + dz * dz) / radius;
        if (r > 2.0) continue;
        const double rim = (r - 1.0) * 4.0;
        if (r < 1.0) h -= (1.0 - r * r) * radius * 0.42;
        h += std::exp(-rim * rim) * radius * 0.12;
    }
    const auto b = biome(x, z);
    if (b.city > 0.0) h = mix(h, cityGround(x, z) + craters(x, z, 34.0, 45U, 2.5, 4U, 0.5, seed_ ^ 0xb0bU), b.city);
    if (b.burnt > 0.0) {
        const double d = trench(x, z);
        double front = burntGround(x, z) + craters(x, z, 13.0, 78U, 2.6, 4U, 0.6, seed_ ^ 0x5e11U) +
                       craters(x, z, 61.0, 50U, 7.0, 5U, 0.42, seed_ ^ 0x5e12U);
        front += 0.8 * ramp(1.7, 2.5, d) * (1.0 - ramp(3.0, 5.0, d)) - 2.2 * (1.0 - ramp(1.0, 2.0, d)); // parapet, trench
        h = mix(h, front, b.burnt);
    }
    return std::clamp(h, 14.0, WorldHeight - 18.0);
}

Material Terrain::surface(double x, double z, double slope) const {
    const auto b = biome(x, z);
    const double patch = b.city > 0.0 || b.burnt > 0.0 ? noise2(x / 7.0, z / 7.0, seed_ ^ 0x9a7cU) : 0.0;
    if (b.city + patch * 0.2 > 0.5) {
        if (slope > 0.9) return Material::Soil;
        if (onStreet(x, z) && patch < 0.45) return Material::Pavement;
        return patch > 0.52 ? Material::Moss : (patch < -0.35 ? Material::Soil : Material::Ash);
    }
    if (b.burnt + patch * 0.2 > 0.5) {
        if (slope > 0.85) return Material::Soil;
        return patch > 0.68 ? Material::Ash : Material::Scorched;
    }
    if (slope > 1.25) return Material::Rock;
    const double climate = noise2(x / 130.0, z / 130.0, seed_ ^ 0x7a66U) + noise2(x / 23.0, z / 23.0, seed_ ^ 0x31U) * 0.12;
    if (climate > 0.28) return Material::Sand;
    return climate < -0.08 ? Material::Moss : Material::Ash;
}

ChunkData Terrain::generate(ChunkPos pos) const {
    if (pos.x < -WorldLimit / ChunkSize || pos.x >= WorldLimit / ChunkSize ||
        pos.z < -WorldLimit / ChunkSize || pos.z >= WorldLimit / ChunkSize) {
        throw std::out_of_range("Terrain column is outside world bounds");
    }
    ChunkData chunk;
    const int baseX = pos.x * ChunkSize, baseZ = pos.z * ChunkSize;
    // One extra ring supplies slopes for the halo.
    constexpr int Ring = PaddedWidth + 2;
    std::array<double, Ring * Ring> heights{};
    const auto at = [&heights](int x, int z) -> double& { return heights[static_cast<std::size_t>((z + 2) * Ring + x + 2)]; };
    for (int z = -2; z <= ChunkSize + 1; ++z) for (int x = -2; x <= ChunkSize + 1; ++x) at(x, z) = height(baseX + x, baseZ + z);

    const CoarseField warp(baseX, baseZ, 15.0, 12.0, seed_ ^ 0x0b5eU);
    const CoarseField cavern(baseX, baseZ, 24.0, 13.0, seed_ ^ 0xc44eU);
    const CoarseField tunnelA(baseX, baseZ, 34.0, 22.0, seed_ ^ 0x71a1U), tunnelB(baseX, baseZ, 34.0, 22.0, seed_ ^ 0x71b2U);
    const auto nearby = ruins(baseX - 1, baseZ - 1, baseX + ChunkSize, baseZ + ChunkSize);
    const CoarseField ore(baseX, baseZ, 9.0, 8.0, seed_ ^ 0x0aeU);

    for (int z = -1; z <= ChunkSize; ++z) for (int x = -1; x <= ChunkSize; ++x) {
        const double wx = baseX + x, wz = baseZ + z, h = at(x, z);
        const double sx = (at(x + 1, z) - at(x - 1, z)) * 0.5, sz = (at(x, z + 1) - at(x, z - 1)) * 0.5;
        const double slope = std::sqrt(sx * sx + sz * sz);
        // Dividing by the slope length turns vertical offset into surface distance.
        const double steepness = std::sqrt(1.0 + slope * slope);
        const auto region = biome(wx, wz);
        const double wild = 1.0 - std::max(region.city, region.burnt); // built-up land has no arches or sinkholes
        const double overhang = ramp(0.15, 0.55, noise2(wx / 90.0, wz / 90.0, seed_ ^ 0xa4c4U)) * 6.0 * wild;
        const double entrance = ramp(0.2, 0.45, noise2(wx / 38.0, wz / 38.0, seed_ ^ 0xe472U)) * wild;
        const Material top = surface(wx, wz, slope);
        for (int y = -1; y <= WorldHeight; ++y) {
            double density = (h - y) / steepness;
            const double below = h - y;
            auto material = below < 1.2 ? top : (below < 4.5 && top != Material::Rock ? Material::Soil : Material::Rock);
            if (density > -8.0) {
                if (overhang > 0.0) density += warp.at(x, y, z) * overhang;
                if (below > -8.0) {
                    const double a = tunnelA.at(x, y, z), b = tunnelB.at(x, y, z);
                    double cave = std::min((0.40 - cavern.at(x, y, z)) * 13.0, (std::sqrt(a * a + b * b) - 0.10) * 22.0);
                    cave += std::max(0.0, 7.0 - below) * (1.0 - entrance); // roof, except at entrances
                    cave += std::max(0.0, 6.0 - y);
                    density = std::min(density, cave);
                }
                if (below > 5.0) {
                    const double seam = ore.at(x, y, z);
                    if (seam > 0.50) material = Material::Iron;
                    else if (seam < -0.58 && y < 32) material = Material::Crystal;
                }
            }
            if (y <= 2) { material = Material::Bedrock; density = std::max(density, 2.5 - y); }
            if (y >= WorldHeight - 3) density = -3.0;
            chunk.set(x, y, z, {Sample::encode(density), static_cast<std::uint8_t>(material)});
        }
        for (const auto& ruin : nearby) ruin.shape(wx, wz, [&](int y, double solid, double carve, Material wall) {
            if (y < 3 || y > WorldHeight - 4) return;
            const auto old = chunk.get(x, y, z);
            const double open = std::min(old.value(), carve);
            const bool built = solid > open;
            chunk.set(x, y, z, {Sample::encode(std::max(open, solid)), built ? static_cast<std::uint8_t>(wall) : old.tag});
        });
    }
    return chunk;
}

std::vector<Prop> Terrain::props(ChunkPos pos, const ChunkData& chunk) const {
    std::vector<Prop> result;
    const int baseX = pos.x * ChunkSize, baseZ = pos.z * ChunkSize;
    const auto ground = [&chunk](int x, int y, int z) { // solid sample with open space above
        return chunk.get(x, y, z).solid() && !chunk.get(x, y + 1, z).solid() && !chunk.get(x, y + 2, z).solid();
    };
    const auto plant = [&](int x, int y, int z, PropKind kind, std::uint32_t roll) {
        const double below = chunk.get(x, y, z).value(), above = chunk.get(x, y + 1, z).value();
        const double offset = below / std::max(0.05, below - above);
        result.push_back({{static_cast<float>(x), static_cast<float>(y + offset), static_cast<float>(z)},
                          0.75F + static_cast<float>((roll >> 9U) % 64U) / 90.0F,
                          static_cast<float>((roll >> 15U) % 628U) / 100.0F, kind});
    };
    constexpr int Grid = 5;
    for (int cz = floorDiv(baseZ, Grid); cz <= floorDiv(baseZ + ChunkSize - 1, Grid); ++cz) {
        for (int cx = floorDiv(baseX, Grid); cx <= floorDiv(baseX + ChunkSize - 1, Grid); ++cx) {
            const auto roll = hash(cx, 0, cz, seed_ ^ 0xf0ae57U);
            const int x = cx * Grid + static_cast<int>((roll >> 8U) % Grid) - baseX;
            const int z = cz * Grid + static_cast<int>((roll >> 16U) % Grid) - baseZ;
            if (x < 0 || x >= ChunkSize || z < 0 || z >= ChunkSize) continue; // another column owns it
            int y = WorldHeight - 4;
            while (y > 3 && !chunk.get(x, y, z).solid()) --y;
            const int tilt = std::max(std::abs(chunk.get(x + 1, y, z).density - chunk.get(x - 1, y, z).density),
                                      std::abs(chunk.get(x, y, z + 1).density - chunk.get(x, y, z - 1).density));
            if (y > 3 && tilt < 70) {
                const auto chance = roll % 100U;
                switch (chunk.get(x, y, z).material()) {
                case Material::Moss:
                    if (chance < 40U) plant(x, y, z, PropKind::Tree, roll);
                    else if (chance < 52U) plant(x, y, z, PropKind::Rock, roll);
                    break;
                case Material::Scorched: case Material::Pavement: {
                    const double wx = baseX + x, wz = baseZ + z;
                    if (chunk.get(x, y, z).material() == Material::Pavement) {
                        if (chance < 9U) plant(x, y, z, PropKind::Wreck, roll);
                        else if (chance < 24U) plant(x, y, z, PropKind::Rubble, roll);
                        else if (chance < 32U) plant(x, y, z, PropKind::Lamp, roll);
                        else if (chance < 37U) plant(x, y, z, PropKind::ScrapHeap, roll);
                    } else if (const double line = trench(wx, wz); line > 2.0 && line < 3.4 && chance < 75U) {
                        plant(x, y, z, PropKind::Sandbags, roll);
                    } else if (line > 5.0 && line < 8.5 && chance < 60U) {
                        plant(x, y, z, PropKind::Wire, roll);
                    } else if (line > 2.0) {
                        if (chance < 34U) plant(x, y, z, PropKind::BurntTree, roll);
                        else if (chance < 48U) plant(x, y, z, PropKind::Stump, roll);
                        else if (chance < 52U) plant(x, y, z, PropKind::ScrapHeap, roll);
                    }
                    break;
                }
                case Material::Brick: case Material::Concrete: case Material::Masonry:
                    if (chance < 25U) plant(x, y, z, PropKind::Rubble, roll);
                    break;
                case Material::Ash: case Material::Sand:
                    if (chance < 5U) plant(x, y, z, PropKind::Spire, roll);
                    else if (chance < 22U) plant(x, y, z, PropKind::Rock, roll);
                    else if (chance < 24U) plant(x, y, z, PropKind::Crystal, roll);
                    break;
                default: break;
                }
            }
            // Cave floors: the first one well below the surface.
            if ((roll >> 3U) % 100U < 55U) {
                for (int floor = y - 8; floor > 3; --floor) if (ground(x, floor, z)) {
                    plant(x, floor, z, PropKind::Crystal, roll * 31U);
                    break;
                }
            }
        }
    }
    // What is worth finding lies on the floors of ruins.
    for (const auto& ruin : ruins(baseX, baseZ, baseX + ChunkSize - 1, baseZ + ChunkSize - 1)) {
        for (int i = 0; i < ruin.finds(); ++i) {
            const auto roll = hash(static_cast<int>(ruin.base.x) + i, 23, static_cast<int>(ruin.base.z), seed_ ^ 0x10a7U);
            const glm::dvec2 span = glm::max(glm::dvec2(0.0), ruin.half - 2.0);
            const int x = static_cast<int>(std::floor(ruin.base.x + (((roll >> 4U) % 101U) / 50.0 - 1.0) * span.x)) - baseX;
            const int z = static_cast<int>(std::floor(ruin.base.z + (((roll >> 12U) % 101U) / 50.0 - 1.0) * span.y)) - baseZ;
            if (x < 0 || x >= ChunkSize || z < 0 || z >= ChunkSize) continue;
            for (int y = static_cast<int>(ruin.base.y); y < ruin.base.y + 5; ++y) if (ground(x, y, z)) {
                plant(x, y, z, roll % 100U < 45U ? PropKind::Machine : PropKind::ScrapHeap, roll);
                break;
            }
        }
    }
    return result;
}

bool Prop::standing(const ChunkData& data) const {
    const int x = static_cast<int>(position.x), y = static_cast<int>(position.y), z = static_cast<int>(position.z);
    for (int dy = 0; dy <= 1; ++dy) {
        if (data.get(x, y + dy, z).edited() || data.get(x - 1, y + dy, z).edited() || data.get(x + 1, y + dy, z).edited() ||
            data.get(x, y + dy, z - 1).edited() || data.get(x, y + dy, z + 1).edited()) return false;
    }
    return true;
}

double propRadius(const Prop& prop) {
    switch (prop.kind) {
    case PropKind::Tree: return 0.32 * prop.scale;
    case PropKind::Spire: return 0.40 * prop.scale;
    case PropKind::Crystal: return 0.35 * prop.scale;
    case PropKind::BurntTree: return 0.30 * prop.scale;
    case PropKind::Stump: return 0.40 * prop.scale;
    case PropKind::Wreck: return 1.15 * prop.scale;
    case PropKind::Machine: return 0.50 * prop.scale;
    case PropKind::Sandbags: return 0.60 * prop.scale;
    case PropKind::Lamp: return 0.15;
    case PropKind::Rock: case PropKind::Rubble: case PropKind::Wire: case PropKind::ScrapHeap: break;
    }
    return 0.0;
}
} // namespace ashfall
