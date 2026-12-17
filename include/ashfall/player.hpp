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
class Player {
public:
    static constexpr double MaxHealth = 100.0;
    static constexpr double Radius = 0.35;
    static constexpr double Height = 1.80;
    static constexpr double Reach = 7.0;
    explicit Player(PlayerState state) : state_(std::move(state)) {}
    void look(double dx, double dy, double sensitivity);
    void step(const World& world, MovementInput input, double dt);
    [[nodiscard]] glm::dvec3 feet() const { return {state_.x, state_.y, state_.z}; }
    [[nodiscard]] glm::dvec3 eye() const;
    [[nodiscard]] glm::dvec3 direction() const;
    [[nodiscard]] const PlayerState& state() const { return state_; }
    PlayerState& state() { return state_; }
    [[nodiscard]] double amount(Item item) const { return state_.inventory[static_cast<std::size_t>(item)]; }
    double& amount(Item item) { return state_.inventory[static_cast<std::size_t>(item)]; }
    [[nodiscard]] bool grounded() const { return grounded_; }
    // Works the ground while a button is held. Soil is collected or spent as it moves.
    SculptResult sculpt(World& world, SculptMode mode, const std::optional<RayHit>& hit, double dt);
    void releaseTool() { plane_.reset(); } // the next Flatten picks a new plane
    void resizeBrush(double change);
    [[nodiscard]] double brush() const { return brush_; }
    double gain(Item item, double wanted); // respects the carrying limit; returns what fit
    [[nodiscard]] bool canCraft(const Recipe& recipe) const;
    std::string craft(const Recipe& recipe);
    std::string craft(Item item);
    std::string useMedkit();
    std::string collect(const SculptResult& result); // loot from props that came loose
    std::string placeBeacon(const std::optional<RayHit>& hit);
    std::string takeBeacon(const World& world); // the one being looked at, if any
    void settleBeacons(const World& world, double dt); // they fall when undermined
    void resetMotion();
    void damage(double amount, glm::dvec3 push = glm::dvec3(0.0));
    void launch(double speed); // thrown upward, as by a nearby blast
    void heal(double amount);
    void respawn(glm::dvec3 position); // full health; inventory is kept
    [[nodiscard]] bool dead() const { return state_.health <= 0.0; }
    [[nodiscard]] float hurtFlash() const { return static_cast<float>(hurt_); } // 1 fading to 0
    [[nodiscard]] double walked() const { return walked_; } // drives the held tool's sway
private:
    PlayerState state_;
    glm::dvec3 velocity_{}, push_{};
    double hurt_ = 0.0, sinceHurt_ = 1.0e3, walked_ = 0.0;
    bool grounded_ = false, jumpHeld_ = false, boosted_ = false;
    double brush_ = 1.8, pending_ = 0.0;
    struct Plane { glm::dvec3 point, normal; };
    std::optional<Plane> plane_;
};
} // namespace ashfall
