#pragma once
#include "ashfall/character.hpp"
#include "ashfall/weapons.hpp"
#include <cmath>
#include <memory>
#include <span>
#include <string>
namespace ashfall {
struct RenderStats {
    std::size_t drawCalls{}, triangles{}, meshBytes{};
};
struct UiRect {
    float x{}, y{}, w{}, h{};
    [[nodiscard]] bool contains(glm::vec2 p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
};
// Where the inventory screen puts things, shared by drawing and mouse input.
struct InventoryLayout {
    int width{}, height{};
    static constexpr float Wide = 612, Tall = 344, Card = 92, CardTall = 62, RowTall = 41;
    [[nodiscard]] UiRect panel() const { return {std::floor((static_cast<float>(width) - Wide) / 2), std::floor((static_cast<float>(height) - Tall) / 2), Wide, Tall}; }
    [[nodiscard]] UiRect item(std::size_t i) const {
        return {panel().x + 12 + static_cast<float>(i % 3) * (Card + 4), panel().y + 46 + static_cast<float>(i / 3) * (CardTall + 4), Card, CardTall};
    }
    [[nodiscard]] UiRect recipe(std::size_t i) const { return {panel().x + 312, panel().y + 46 + static_cast<float>(i) * (RowTall + 3), 288, RowTall}; }
    [[nodiscard]] UiRect tab(std::size_t page) const { return {panel().x + 312 + static_cast<float>(page) * 72, panel().y + 12, 68, 24}; }
    // The workbench shows gear on its first page and guns on its second.
    [[nodiscard]] static std::size_t first(int page) { return page == 0 ? 0 : GearRecipes; }
    [[nodiscard]] static std::size_t rows(int page) { return page == 0 ? GearRecipes : RecipeCount - GearRecipes; }
};
struct HudState {
    double fps{}, frameMs{};
    WorldStats world;
    std::string message, credit; // credit appears on the pause screen
    std::optional<RayHit> target;
    std::string_view enemy; // creature under the crosshair, empty when none
    float enemyHealth = 0.0F; // fraction
    double brush = 1.8, time = 0.0;
    bool working = false; // a terrain tool is running
    std::string prompt; // what E would do here
    bool inventory = false;
    int page = 0; // of the workbench
    glm::vec2 cursor{-1.0F}; // in framebuffer pixels, while the inventory is open
    std::array<float, GunCount> ready{}; // how far each gun has recovered
    int coins = 0;
    float recoil = 0.0F, zoom = 1.0F;
    bool flash = false; // a gun has just fired
    bool paused = false, help = true, debug = false;
    int radius = 4;
};
// Retro presentation applied to the 3D scene; the HUD stays at window resolution.
struct RenderStyle {
    float scale = 0.5F;   // 0.5 turns every scene pixel into an even 2x2 block
    int colorLevels = 20; // levels per channel, zero for full colour
    bool dither = true;
};
// Third-person view of the player; leave it out to see through their eyes.
struct CharacterView {
    glm::dvec3 camera{}, aim{}; // aim is where the crosshair belongs in the world
    Pose pose;
    float exposure = 1.0F; // daylight reaching the player
    bool visible = true;
};
class Renderer {
public:
    explicit Renderer(const Terrain& terrain); // current OpenGL 3.1+ context, GLEW initialized
    ~Renderer();
    void setTerrain(const Terrain& terrain); // shapes the distant landscape
    void setCharacter(const CharacterModel& model); // replaces the previous one
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    void sync(std::vector<MeshUpdate> updates, std::span<const ChunkPos> resident);
    void draw(const Player& player, int width, int height, const RenderStyle& style, const HudState& hud,
              const Creatures* creatures = nullptr, const CharacterView* character = nullptr);
    [[nodiscard]] RenderStats stats() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace ashfall
