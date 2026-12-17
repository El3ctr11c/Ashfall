#pragma once

#include <glm/glm.hpp>
#include <array>
#include <cmath>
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
// 1 was the block world, 2 smooth terrain, and 3 adds ruins and their biomes.
inline constexpr std::uint32_t GeneratorVersion = 3;

enum class Material : std::uint8_t { Ash, Moss, Sand, Soil, Rock, Iron, Crystal, Bedrock, // saved worlds store these numbers: only append
                                       Concrete, Brick, Masonry, Pavement, Scorched, Scrap, Count };
inline constexpr std::size_t MaterialCount = static_cast<std::size_t>(Material::Count);
struct MaterialInfo {
    std::string_view name;
    std::array<std::uint8_t, 3> color;
    float hardness; // divides digging speed; negative cannot be dug
};
extern const std::array<MaterialInfo, MaterialCount> Materials;
inline const MaterialInfo& info(Material m) { return Materials.at(static_cast<std::size_t>(m)); }

// Saves store these numbers: only append.
enum class Item : std::uint8_t { Soil, Iron, Crystal, Beacon, Charge, Scrap, Electronics, Medkit, Drill, Plating, Thrusters,
                                  Revolver, Shotgun, Nailgun, Railgun, Launcher, Count };
inline constexpr std::size_t ItemCount = static_cast<std::size_t>(Item::Count);
using Inventory = std::array<double, ItemCount>; // soil and ore are volumes, the rest whole counts
struct ItemInfo {
    std::string_view name, note;
    double limit; // most that can be carried; for upgrades, the highest level
};
extern const std::array<ItemInfo, ItemCount> Items;
inline const ItemInfo& info(Item item) { return Items.at(static_cast<std::size_t>(item)); }
inline constexpr double SoilCapacity = 500.0;

struct Ingredient { Item item{}; double amount{}; }; // zero amount is unused
struct Recipe { Item result{}; std::array<Ingredient, 3> needs{}; };
inline constexpr std::size_t RecipeCount = 11, GearRecipes = 6; // gear first, then guns
extern const std::array<Recipe, RecipeCount> Recipes;

// With a building tool the right mouse button uses it and the left one digs.
// With a gun both buttons fire. Saves store the selection: only append.
enum class Tool : std::uint8_t { Raise, Flatten, Beacon, Charge, Medkit, Revolver, Shotgun, Nailgun, Railgun, Launcher, Count };
inline constexpr int ToolCount = static_cast<int>(Tool::Count), BuildToolCount = 5, GunCount = ToolCount - BuildToolCount;
inline constexpr std::size_t CarriedCount = static_cast<std::size_t>(Item::Revolver); // items before the guns
inline constexpr bool isGun(Tool tool) { return static_cast<int>(tool) >= BuildToolCount && tool < Tool::Count; }
inline constexpr Item gunItem(Tool gun) { return static_cast<Item>(static_cast<int>(gun) - BuildToolCount + static_cast<int>(CarriedCount)); }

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

// One point of the terrain field. Density approximates the distance to the
// surface in world units: positive inside the ground, negative in open air.
struct Sample {
    static constexpr double Scale = 42.0; // clamps at about three units
    static constexpr std::uint8_t EditedBit = 0x80;
    std::int8_t density = -127;
    std::uint8_t tag = 0; // material plus EditedBit
    bool operator==(const Sample&) const = default;
    [[nodiscard]] bool solid() const { return density > 0; }
    [[nodiscard]] bool edited() const { return (tag & EditedBit) != 0; }
    [[nodiscard]] Material material() const { return static_cast<Material>(tag & 0x7fU); }
    [[nodiscard]] double value() const { return density / Scale; }
    static std::int8_t encode(double density) {
        return static_cast<std::int8_t>(std::lround(glm::clamp(density * Scale, -127.0, 127.0)));
    }
};

// Samples sit on integer world coordinates. The one-sample halo lets a column be
// meshed and collided with no matter which neighbors are resident.
struct ChunkData {
    std::array<Sample, PaddedWidth * PaddedHeight * PaddedWidth> samples{};
    static constexpr std::size_t index(int x, int y, int z) {
        return static_cast<std::size_t>((y + 1) * PaddedWidth * PaddedWidth + (z + 1) * PaddedWidth + x + 1);
    }
    [[nodiscard]] const Sample& get(int x, int y, int z) const { return samples[index(x, y, z)]; }
    void set(int x, int y, int z, Sample s) { samples[index(x, y, z)] = s; }
};

// Saved change to one sample; the key packs its position within the owning column.
struct SampleEdit { std::uint16_t key{}; Sample sample; };
inline std::uint16_t editKey(int x, int y, int z) {
    return static_cast<std::uint16_t>((y * ChunkSize + z) * ChunkSize + x);
}
inline constexpr int EditKeys = WorldHeight * ChunkSize * ChunkSize;

struct Vertex {
    static constexpr float Scale = 256.0F; // positions are fixed point, x and z offset by one
    std::uint16_t x{}, y{}, z{};
    std::uint8_t material{};
    std::uint8_t exposure{}; // 255 under open sky, falling with depth below cover
};
static_assert(sizeof(Vertex) == 8);
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

// Scenery rooted to the ground. A prop exists until the ground it grew from is edited.
enum class PropKind : std::uint8_t { Tree, Spire, Rock, Crystal,
                                     BurntTree, Stump, Wire, Sandbags, Rubble, ScrapHeap, Machine, Wreck, Lamp };
struct Prop {
    glm::vec3 position{}; // column-local
    float scale = 1.0F, yaw = 0.0F;
    PropKind kind{};
    [[nodiscard]] bool standing(const ChunkData& data) const;
};
[[nodiscard]] double propRadius(const Prop& prop); // zero does not obstruct movement
struct Loot { double crystal{}, scrap{}, electronics{}; };
[[nodiscard]] Loot loot(PropKind kind, glm::dvec3 position); // the same every time for one prop
[[nodiscard]] inline bool searchable(PropKind kind) {
    return kind == PropKind::Crystal || kind == PropKind::ScrapHeap || kind == PropKind::Machine || kind == PropKind::Wreck;
}
struct MeshUpdate { ChunkPos pos; Mesh mesh; std::vector<Prop> props; };

struct PlayerState {
    double x = 0.5, y = 60.0, z = 0.5;
    float yaw = -90.0F, pitch = 0.0F;
    Inventory inventory{};
    int selected = 0;
    double health = 100.0; // zero means waiting to respawn
    double dayTime = 0.12; // normalized day, persisted with the player
    std::vector<glm::dvec3> beacons; // newest last; that one is the respawn point
};
inline constexpr std::size_t BeaconLimit = 32;
} // namespace ashfall
