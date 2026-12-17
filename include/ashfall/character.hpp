#pragma once
#include "ashfall/player.hpp"
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
namespace ashfall {
// Every character is reduced to this skeleton by tools/export_character.py, so one set of
// animations drives all of them. Parents come before children. Keep both lists in step.
enum class Bone : std::uint8_t {
    Hips, Spine, Chest, Head,
    UpperArmL, ForearmL, HandL, UpperArmR, ForearmR, HandR,
    ThighL, ShinL, FootL, ThighR, ShinR, FootR,
    HairUpperL, HairLowerL, HairUpperR, HairLowerR, Count
};
constexpr std::size_t BoneCount = static_cast<std::size_t>(Bone::Count);
struct CharacterVertex {
    glm::vec3 position; // model space: +X forward, +Y up, origin between the feet
    glm::vec3 texture;  // u, v, layer
    std::array<std::uint8_t, 4> bones, weights; // weights add up to 255
};
static_assert(sizeof(CharacterVertex) == 32);
struct CharacterModel {
    static constexpr int TextureSize = 256;
    std::string name;
    std::vector<CharacterVertex> vertices;
    std::vector<std::uint16_t> indices;
    std::array<glm::vec3, BoneCount> joints{};
    int layers{};
    std::vector<std::uint8_t> pixels; // RGBA layers, bottom row first
    static CharacterModel load(const std::filesystem::path& path);
};
[[nodiscard]] std::vector<std::filesystem::path> findCharacters(const std::filesystem::path& directory);

struct Pose {
    std::array<glm::mat4, BoneCount> bones; // model space, relative to the player's feet
    glm::mat4 tool{1.0F}; // held tool: -Z points where it aims
};
// Walk, run, jump, aim, and fall are computed from how the player actually moved.
// Normally the character faces where it walks and the view orbits freely around it.
// Acting (digging, fighting, using a tool) turns it toward the view for a moment.
class CharacterAnimator {
public:
    void update(const Player& player, bool working, bool acting, double dt);
    [[nodiscard]] bool engaged() const { return engagedFor_ > 0.0; }
    [[nodiscard]] Pose pose(const CharacterModel& model) const;
    void reset() { *this = {}; }
private:
    bool started_ = false;
    glm::dvec3 last_{};
    double walked_{}, time_{};
    double bodyYaw_{}, aimYaw_{}, aimPitch_{};       // radians; aimYaw_ is relative to the body
    double speed_{}, heading_{}, phase_{}, climb_{}; // heading_: travel relative to the body
    double engagedFor_{};                            // seconds left facing the view
    double air_{}, work_{}, fallen_{}, ready_{};     // blends, 0 to 1
    glm::dvec2 hair_{}, hairVelocity_{};             // swing back/forth and sideways
};
// Over-the-shoulder camera that stays out of the ground.
class ChaseCamera {
public:
    static constexpr double Far = 3.5, Near = 1.5;
    void update(const World& world, const Player& player, bool engaged, double dt, double distance = Far);
    [[nodiscard]] glm::dvec3 position() const { return position_; }
    [[nodiscard]] glm::dvec3 aim() const { return aim_; } // what the player's own view ray hits
    [[nodiscard]] bool crowded() const { return distance_ < 0.9; } // too close to show the character
    void reset() { *this = {}; }
private:
    glm::dvec3 position_{}, aim_{};
    double distance_ = 0.0, aimDistance_ = 0.0, shoulder_ = 0.4;
};
} // namespace ashfall
