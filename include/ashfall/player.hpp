#pragma once
#include "ashfall/world.hpp"
#include <glm/glm.hpp>
#include <optional>
#include <string>
namespace ashfall {
struct MovementInput {
    float forward{}, right{};
    bool jump{}, sprint{};
};
struct RayHit { BlockPos block, adjacent; Block material; double distance; };
[[nodiscard]] std::optional<RayHit> raycast(const World& world, glm::dvec3 origin,
                                           glm::dvec3 direction, double reach = 5.0);
// Moves an upright box along one axis and stops it at solid voxels. Distances
// must stay below one voxel. Returns whether terrain blocked the movement.
bool moveBox(const World& world, glm::dvec3& position, int axis, double distance, double radius, double height);
class Player {
public:
    static constexpr double MaxHealth = 100.0;
    static constexpr double Radius = 0.30;
    static constexpr double Height = 1.80;
    explicit Player(PlayerState state) : state_(state) {}
    void look(double dx, double dy, double sensitivity);
    void step(const World& world, MovementInput input, double dt);
    [[nodiscard]] glm::dvec3 eye() const;
    [[nodiscard]] glm::dvec3 direction() const;
    [[nodiscard]] const PlayerState& state() const { return state_; }
    PlayerState& state() { return state_; }
    [[nodiscard]] bool intersects(BlockPos pos) const;
    [[nodiscard]] bool grounded() const { return grounded_; }
    // Hold to mine with material-dependent duration. Returns status on completion.
    std::string mine(World& world, const std::optional<RayHit>& hit, bool held, double dt);
    std::string place(World& world, const std::optional<RayHit>& hit);
    std::string craftPlanks(); // one log -> four planks
    std::string craftGlass(); // two sand + one ore -> one glass (prototype recipe)
    [[nodiscard]] float miningProgress() const;
    void resetMotion();
    void damage(double amount, glm::dvec3 push = glm::dvec3(0.0));
    void heal(double amount);
    void respawn(glm::dvec3 position); // full health; inventory is kept
    [[nodiscard]] bool dead() const { return state_.health <= 0.0; }
    [[nodiscard]] float hurtFlash() const { return static_cast<float>(hurt_); } // 1 fading to 0
private:
    PlayerState state_;
    glm::dvec3 velocity_{}, push_{};
    double hurt_ = 0.0, sinceHurt_ = 1.0e3;
    bool grounded_ = false;
    std::optional<BlockPos> miningTarget_;
    Block miningMaterial_ = Block::Air;
    float miningTime_ = 0.0F, miningRequired_ = 1.0F;
};
} // namespace ashfall
