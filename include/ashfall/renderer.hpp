#pragma once
#include "ashfall/character.hpp"
#include "ashfall/creatures.hpp"
#include <memory>
#include <span>
#include <string>
namespace ashfall {
struct RenderStats {
    std::size_t drawCalls{}, triangles{}, meshBytes{};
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
