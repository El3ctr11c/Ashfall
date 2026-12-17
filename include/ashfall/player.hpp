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
class Player {
public:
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
private:
    PlayerState state_;
    glm::dvec3 velocity_{};
    bool grounded_ = false;
    std::optional<BlockPos> miningTarget_;
    Block miningMaterial_ = Block::Air;
    float miningTime_ = 0.0F, miningRequired_ = 1.0F;
};
} // namespace ashfall
