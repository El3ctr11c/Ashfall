#include "ashfall/types.hpp"

namespace ashfall {
const std::array<ItemInfo, ItemCount> Items = {{
    {"SOIL", "RAISES AND FLATTENS GROUND", SoilCapacity},
    {"IRON", "ORE AND AMMUNITION. PRESS F TO FIRE ONE", 200.0},
    {"CRYSTAL", "GROWS IN CAVES. POWERS BEACONS", 100.0},
    {"BEACON", "LIGHTS THE DARK. YOU RISE AT THE NEWEST", 20.0},
    {"CHARGE", "THROW IT. STAND BACK", 20.0},
    {"SCRAP METAL", "FROM WRECKS, HEAPS, AND RUSTED RUBBLE", 200.0},
    {"ELECTRONICS", "PARTS FROM MACHINES LEFT IN RUINS", 100.0},
    {"MEDKIT", "RESTORES 50 HEALTH", 10.0},
    {"DRILL MOTOR", "DIGS 35% FASTER PER LEVEL", 3.0},
    {"ARMOR PLATE", "BLOCKS 15% OF DAMAGE PER LEVEL", 3.0},
    {"THRUSTERS", "JUMP AGAIN IN MIDAIR", 1.0},
}};
const std::array<Recipe, RecipeCount> Recipes = {{
    {Item::Beacon, {{{Item::Iron, 3}, {Item::Crystal, 2}}}},
    {Item::Charge, {{{Item::Iron, 2}, {Item::Crystal, 1}}}},
    {Item::Medkit, {{{Item::Scrap, 2}, {Item::Crystal, 1}}}},
    {Item::Drill, {{{Item::Scrap, 6}, {Item::Electronics, 3}, {Item::Iron, 2}}}},
    {Item::Plating, {{{Item::Scrap, 10}, {Item::Iron, 4}}}},
    {Item::Thrusters, {{{Item::Scrap, 8}, {Item::Electronics, 6}, {Item::Crystal, 3}}}},
}};

Loot loot(PropKind kind, glm::dvec3 p) {
    const auto luck = (static_cast<std::uint32_t>(static_cast<int>(std::floor(p.x))) * 0x9e3779b9U ^
                       static_cast<std::uint32_t>(static_cast<int>(std::floor(p.z))) * 0xc2b2ae35U) >> 24U;
    switch (kind) {
    case PropKind::Crystal: return {2.0, 0.0, 0.0};
    case PropKind::ScrapHeap: return {0.0, 2.0 + luck % 3U, luck % 4U == 0U ? 1.0 : 0.0};
    case PropKind::Machine: return {0.0, 1.0, 2.0 + luck % 2U};
    case PropKind::Wreck: return {0.0, 4.0 + luck % 3U, luck % 2U == 0U ? 1.0 : 0.0};
    default: return {};
    }
}
} // namespace ashfall
