#include "ashfall/terrain.hpp"
#include "noise.hpp"

namespace ashfall {
namespace {
constexpr double Plot = 24.0, Street = 7.0, Storey = 4.0;
constexpr double HalfWall = 0.7; // walls sit on whole coordinates, so one sample holds them
double within(double value, double period) { return value - std::floor(value / period) * period; }
double unit(std::uint32_t roll, unsigned shift) { return ((roll >> shift) & 0xffU) / 255.0; }
} // namespace

bool Terrain::onStreet(double x, double z) { return within(x, Plot) < Street || within(z, Plot) < Street; }

std::vector<Ruin> Terrain::ruins(double minX, double minZ, double maxX, double maxZ) const {
    std::vector<Ruin> result;
    const auto cells = [&](double size, auto&& visit) {
        constexpr double Reach = 16.0; // the largest ruin with its rubble
        for (int cz = static_cast<int>(std::floor((minZ - Reach) / size)); cz <= static_cast<int>(std::floor((maxZ + Reach) / size)); ++cz)
            for (int cx = static_cast<int>(std::floor((minX - Reach) / size)); cx <= static_cast<int>(std::floor((maxX + Reach) / size)); ++cx) visit(cx, cz);
    };
    const auto add = [&](RuinKind kind, double x, double z, double ground, glm::dvec2 half, double height, Material wall, std::uint32_t roll) {
        const double reachX = half.x + Ruin::Skirt, reachZ = half.y + Ruin::Skirt;
        if (x + reachX < minX || x - reachX > maxX || z + reachZ < minZ || z - reachZ > maxZ) return;
        result.push_back({kind, {x, std::round(ground), z}, half, height, wall, roll});
    };
    cells(Plot, [&](int cx, int cz) { // city blocks
        const double x = cx * Plot + 16.0, z = cz * Plot + 16.0;
        if (biome(x, z).city < 0.9) return;
        const auto roll = hash(cx, 3, cz, seed_ ^ 0xb10cU);
        const auto pick = roll % 100U;
        const glm::dvec2 half(5.0 + (roll >> 8U) % 3U, 5.0 + (roll >> 11U) % 3U);
        const auto wall = (roll >> 14U) % 5U < 3U ? Material::Concrete : Material::Brick;
        const double ground = cityGround(x, z);
        if (pick < 62U) add(RuinKind::Building, x, z, ground, half, Storey * (1 + (roll >> 17U) % 5U) + 1.5, wall, roll);
        else if (pick < 70U) add(RuinKind::Tower, x, z, ground, glm::dvec2(5.0), 20.0 + (roll >> 17U) % 10U, Material::Concrete, roll);
        else if (pick < 83U) add(RuinKind::Mound, x, z, ground, glm::dvec2(6.0), 4.0, wall, roll);
        else if (pick < 92U) add(RuinKind::Columns, x, z, ground, glm::dvec2(7.0), 7.0, Material::Masonry, roll);
    });
    cells(40.0, [&](int cx, int cz) { // pillboxes behind the trenches
        const auto roll = hash(cx, 5, cz, seed_ ^ 0xb44cU);
        if (roll % 100U >= 45U) return;
        const double x = cx * 40.0 + 10.0 + (roll >> 8U) % 20U, z = cz * 40.0 + 10.0 + (roll >> 13U) % 20U;
        if (biome(x, z).burnt < 0.9 || trench(x, z) < 6.0) return;
        add(RuinKind::Bunker, x, z, burntGround(x, z), {4.0, 4.0}, 3.0, Material::Concrete, roll);
    });
    cells(80.0, [&](int cx, int cz) { // lone remains in the wilderness
        const auto roll = hash(cx, 9, cz, seed_ ^ 0x3157U);
        if (roll % 100U >= 60U) return;
        const double x = cx * 80.0 + 16.0 + (roll >> 8U) % 48U, z = cz * 80.0 + 16.0 + (roll >> 15U) % 48U;
        const auto b = biome(x, z);
        if (b.city > 0.02 || b.burnt > 0.02 || newLand(x, z) < 1.0) return;
        double low = 1.0e9, high = -1.0e9;
        for (const auto corner : {glm::dvec2(-5, -5), glm::dvec2(5, -5), glm::dvec2(-5, 5), glm::dvec2(5, 5), glm::dvec2(0, 0)}) {
            const double h = height(x + corner.x, z + corner.y);
            low = std::min(low, h);
            high = std::max(high, h);
        }
        if (high - low > 4.0) return;
        const double ground = (low + high) * 0.5;
        const auto pick = (roll >> 22U) % 100U;
        if (pick < 45U) add(RuinKind::Tower, x, z, ground, glm::dvec2(4.0 + (roll >> 7U) % 2U), 13.0 + (roll >> 12U) % 13U, Material::Concrete, roll);
        else if (pick < 75U) add(RuinKind::Columns, x, z, ground, glm::dvec2(6.0), 6.0, Material::Masonry, roll);
        else add(RuinKind::Building, x, z, ground, {5.0, 5.0}, Storey * 2 + 1.5, Material::Brick, roll);
    });
    return result;
}

int Ruin::finds() const {
    switch (kind) {
    case RuinKind::Building: return 3;
    case RuinKind::Tower: case RuinKind::Bunker: case RuinKind::Mound: return 2;
    case RuinKind::Columns: break;
    }
    return 1;
}

// Distances are approximate but change by about one per unit, which is what the field
// needs for smooth collision. Openings are subtracted with min, parts joined with max.
void Ruin::shape(double wx, double wz, const Visitor& visit) const {
    const double x = wx - base.x, z = wz - base.z;
    const double ax = std::abs(x), az = std::abs(z), r = std::sqrt(x * x + z * z);
    const bool round = kind == RuinKind::Tower || kind == RuinKind::Mound;
    const double outside = round ? r - half.x : std::max(ax - half.x, az - half.y); // negative within the walls
    if (outside > Skirt) return;
    const auto noise = [&](double size, std::uint32_t salt) { return noise2(wx / size, wz / size, roll ^ salt); };

    // Rubble spills around every ruin and thins out with distance.
    double heap = (noise(3.1, 1U) + 0.15) * 2.0 * (1.0 - ramp(0.0, Skirt, outside));
    if (outside < -HalfWall) heap *= 0.5;
    if (kind == RuinKind::Bunker) heap = 2.2 * (1.0 - ramp(0.5, Skirt, outside)) * (outside > 0.0); // earth banked up
    if (kind == RuinKind::Mound) heap = height * (1.0 - r * r / ((half.x + 3.0) * (half.x + 3.0))) + noise(2.6, 2U) * 1.3;
    const double mix = noise(2.1, 3U);
    const auto loose = kind == RuinKind::Bunker ? Material::Soil : (mix > 0.62 ? Material::Scrap : (mix < -0.2 ? Material::Brick : wall));

    // The break line: ragged, and lower toward the side that collapsed.
    const double lean = unit(roll, 3) * 6.2832;
    const double side = (x * std::cos(lean) + z * std::sin(lean)) / std::max(half.x, half.y);
    double top = height - (noise(3.7, 4U) + 1.0) * 1.8 - std::max(0.0, side) * height * 0.45;
    if (kind == RuinKind::Bunker) top = height + 2.0;
    if (kind == RuinKind::Building || kind == RuinKind::Tower) top = std::max(top, 2.0);
    struct Bite { glm::dvec3 center; double radius; };
    std::array<Bite, 3> bites{};
    for (unsigned i = 0; i < bites.size(); ++i) {
        const auto h = hash(static_cast<int>(i), 1, 0, roll);
        const double turn = unit(h, 0) * 6.2832;
        bites[i] = {{std::cos(turn) * half.x, (0.35 + 0.65 * unit(h, 8)) * height, std::sin(turn) * half.y}, 2.0 + unit(h, 16) * 2.2};
    }
    // Pillars stand on a five unit grid; some snapped short.
    const double px = std::round(x / 5.0), pz = std::round(z / 5.0);
    const double pillar = 0.95 - std::hypot(x - px * 5.0, z - pz * 5.0);
    const auto pillarRoll = hash(static_cast<int>(px), 2, static_cast<int>(pz), roll);
    const double pillarTop = pillarRoll % 4U == 0U ? -2.0 : 1.5 + unit(pillarRoll, 8) * height;

    const bool alongX = az - half.y > ax - half.x;                 // which wall this point is nearest to
    const double along = alongX ? x + half.x : z + half.y, length = 2.0 * (alongX ? half.x : half.y);
    const int door = static_cast<int>((roll >> 5U) & 3U), face = alongX ? (z > 0 ? 0 : 1) : (x > 0 ? 2 : 3);
    const double doorway = std::abs(alongX ? x : z) - 1.3;
    const double window = along < 1.5 || along > length - 1.5 ? 1.0 : std::abs(within(along, Storey) - 2.5) - 1.0;

    const int from = static_cast<int>(base.y) - 8, to = static_cast<int>(base.y + std::max(height, heap)) + 3;
    for (int y = from; y <= to; ++y) {
        const double v = y - base.y;
        double solid = -3.0, carve = 3.0;
        const auto join = [&](double part) { solid = std::max(solid, part); };
        if (kind == RuinKind::Building || kind == RuinKind::Bunker) {
            double shell = HalfWall - std::abs(outside);
            const double storey = kind == RuinKind::Bunker ? height + 0.5 : Storey;
            if (kind == RuinKind::Building) shell = std::min(shell, std::max(window, std::abs(within(v, Storey) - 2.5) - 1.0));
            else if (face != door) shell = std::min(shell, std::max(std::abs(alongX ? x : z) - 2.5, std::abs(v - 1.8) - 0.5)); // firing slit
            if (face == door) shell = std::min(shell, std::max(doorway, std::abs(v - 1.9) - 1.5));
            join(shell);
            // Floors, with a collapsed slab making a ramp to the next one.
            const double level = std::floor(v / storey + 0.5);
            double slab = std::min(0.55 - std::abs(v - level * storey), HalfWall - outside);
            if (kind == RuinKind::Building) {
                const double story = std::floor((v - 0.6) / Storey), flip = static_cast<int>(story) % 2 == 0 ? 1.0 : -1.0;
                const double lane = std::abs(x - flip * (half.x - 2.0)) - 1.2;
                const double t = (z * flip + 3.4) / 6.8, plane = story * Storey + 0.5 + Storey * t;
                const double stairs = std::min({(plane - v) * 0.85, (v - plane + 1.5) * 0.85, -lane, (std::abs(t - 0.5) - 0.5) * -6.8});
                // The slab above opens over the lane of the ramp below it.
                const double under = static_cast<int>(level - 1.0) % 2 == 0 ? 1.0 : -1.0;
                const double gapLane = std::abs(x - under * (half.x - 2.0)) - 1.3, gapT = z * under;
                if (level >= 1.0) slab = std::min(slab, std::max(gapLane, std::abs(gapT - 0.4) - 2.8));
                if (v > 0.6 && (story + 1.0) * Storey < height - 1.0) join(stairs);
            } else if (v > height + 1.2) slab = -3.0;
            if (level >= 0.0) join(slab);
        } else if (kind == RuinKind::Tower) {
            const double flare = std::max(0.0, 1.0 - v / 6.0) * 0.5;
            double shell = HalfWall + flare - std::abs(outside);
            const double turn = within(std::atan2(z, x) / 1.5708, 1.0) * 1.5708 * half.x, slit = std::abs(turn - 0.785 * half.x) - 0.8;
            shell = std::min(shell, std::max(slit, std::abs(within(v, 6.0) - 4.0) - 1.1));
            const bool front = door == 0 ? x > az : door == 1 ? -x > az : door == 2 ? z > ax : -z > ax;
            if (front) shell = std::min(shell, std::max((door < 2 ? az : ax) - 1.3, std::abs(v - 1.9) - 1.5));
            join(shell);
            const double level = std::floor(v / 6.0 + 0.5); // half of each upper floor has fallen in
            double slab = std::min(0.55 - std::abs(v - level * 6.0), HalfWall - outside);
            if (level >= 1.0) slab = std::min(slab, (static_cast<int>(level) % 2 == 0 ? x : z) + 0.5);
            if (level >= 0.0) join(slab);
        } else if (kind == RuinKind::Columns) {
            if (outside < 1.0) join(std::min(pillar, (pillarTop - v) * 0.8));
            join(std::min(0.5 - v, 0.6 - outside)); // paved platform
        }
        if (v > 0.5 && kind != RuinKind::Mound) {
            solid = std::min(solid, (top - v) * 0.8);
            if (kind == RuinKind::Building || kind == RuinKind::Tower)
                for (const auto& bite : bites) solid = std::min(solid, glm::length(glm::dvec3(x, v, z) - bite.center) - bite.radius);
        }
        auto material = wall;
        if (v < 0.5 && kind != RuinKind::Mound) join(std::min(0.5 - v, 0.6 - outside)); // foundation
        if (heap > 0.15 && v > -3.0 && (heap - v) * 0.75 > solid) { solid = (heap - v) * 0.75; material = loose; }
        if (outside < -HalfWall && v > 0.0 && kind != RuinKind::Mound) carve = std::max(outside + HalfWall, 0.5 - v); // no hills indoors
        if (solid > -3.0 || carve < 3.0) visit(y, solid, carve, material);
    }
}
} // namespace ashfall
