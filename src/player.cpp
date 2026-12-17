#include "ashfall/player.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ashfall {
namespace {
constexpr double WalkSpeed = 4.6;
constexpr double SprintSpeed = 7.2;
constexpr double Gravity = 24.0;
constexpr double JumpSpeed = 8.8;
constexpr double StickSpeed = 5.0;   // holds the player to the ground when walking downhill
constexpr double SafeLanding = 13.0; // about a 3.5 unit drop
constexpr double FallDamage = 6.0;   // per unit of speed beyond a safe landing
constexpr double RecoveryDelay = 6.0, RecoveryRate = 3.0;
constexpr double SculptTick = 0.05;  // terrain changes in steps so meshes can keep up
constexpr double SculptRate = 7.0;   // density per second in soft ground

bool finite(glm::dvec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

void Player::look(double dx, double dy, double sensitivity) {
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(sensitivity)) return;
    const double yaw = static_cast<double>(state_.yaw) + dx * sensitivity;
    const double pitch = static_cast<double>(state_.pitch) - dy * sensitivity;
    if (!std::isfinite(yaw) || !std::isfinite(pitch)) return;
    state_.yaw = static_cast<float>(std::remainder(yaw, 360.0));
    state_.pitch = static_cast<float>(std::clamp(pitch, -89.0, 89.0));
}

void Player::step(const World& world, MovementInput input, double dt) {
    if (!std::isfinite(dt) || dt <= 0.0) return;
    // The application uses a 120 Hz fixed step; the bound protects other callers.
    dt = std::min(dt, 0.1);
    const double yaw = static_cast<double>(state_.yaw) * std::numbers::pi / 180.0;
    const glm::dvec3 forward(std::cos(yaw), 0.0, std::sin(yaw));
    const glm::dvec3 right(-std::sin(yaw), 0.0, std::cos(yaw));
    const double inputForward = std::isfinite(input.forward) ? std::clamp(input.forward, -1.0F, 1.0F) : 0.0;
    const double inputRight = std::isfinite(input.right) ? std::clamp(input.right, -1.0F, 1.0F) : 0.0;
    glm::dvec3 desired = forward * inputForward + right * inputRight;
    const double length = glm::length(desired);
    if (length > 1.0) desired /= length;
    desired *= input.sprint ? SprintSpeed : WalkSpeed;
    velocity_.x = desired.x + push_.x;
    velocity_.z = desired.z + push_.z;
    push_ *= std::exp(-6.0 * dt);
    hurt_ = std::max(0.0, hurt_ - dt * 2.5);
    sinceHurt_ += dt;
    if (!dead() && sinceHurt_ > RecoveryDelay) heal(RecoveryRate * dt);

    const bool jumping = input.jump && grounded_;
    const bool sticking = grounded_ && !jumping;
    const bool boosting = input.jump && !jumpHeld_ && !grounded_ && !boosted_ && amount(Item::Thrusters) >= 1.0;
    jumpHeld_ = input.jump;
    if (grounded_) boosted_ = false;
    if (boosting) boosted_ = true;
    if (jumping || boosting) velocity_.y = JumpSpeed;
    else if (sticking) velocity_.y = -StickSpeed;
    else velocity_.y = std::max(velocity_.y - Gravity * dt, -50.0);

    auto position = feet();
    const auto before = position;
    auto contact = moveBody(world, position, velocity_ * dt, Radius, Height);
    if (sticking && !contact.ground) {
        // Small dips should not launch the player; only real edges start a fall.
        auto lower = position;
        if (moveBody(world, lower, {0, -0.25, 0}, Radius, Height).ground) {
            position = lower;
            contact.ground = true;
        }
    }
    grounded_ = contact.ground && velocity_.y <= 0.0;
    if (grounded_) {
        const double excess = -velocity_.y - SafeLanding;
        if (excess > 0.0) damage(excess * FallDamage);
        velocity_.y = 0.0;
        walked_ += std::hypot(position.x - before.x, position.z - before.z);
    } else if (sticking) {
        velocity_.y = 0.0; // walked off an edge: start the fall from rest
    } else if (contact.ceiling) {
        velocity_.y = std::min(velocity_.y, 0.0);
    } else if (contact.wall) {
        velocity_.y = std::max(velocity_.y, -12.0); // scraping down a slope breaks the fall
    }
    state_.x = std::clamp(position.x, -WorldLimit + 2.0, WorldLimit - 2.0);
    state_.y = std::clamp(position.y, 0.0, WorldHeight + 200.0);
    state_.z = std::clamp(position.z, -WorldLimit + 2.0, WorldLimit - 2.0);
}

glm::dvec3 Player::eye() const { return {state_.x, state_.y + 1.62, state_.z}; }

glm::dvec3 Player::direction() const {
    const double yaw = static_cast<double>(state_.yaw) * std::numbers::pi / 180.0;
    const double pitch = static_cast<double>(state_.pitch) * std::numbers::pi / 180.0;
    return {std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)};
}

SculptResult Player::sculpt(World& world, SculptMode mode, const std::optional<RayHit>& hit, double dt) {
    if (dead() || !hit || hit->distance > Reach || !std::isfinite(dt) || dt <= 0.0) return {};
    pending_ = std::min(pending_ + dt, 4.0 * SculptTick);
    if (pending_ < SculptTick) return {};
    Brush brush;
    brush.mode = mode;
    brush.center = hit->position;
    brush.radius = brush_;
    brush.rate = SculptRate * pending_;
    if (mode == SculptMode::Dig) brush.rate *= 1.0 + 0.35 * amount(Item::Drill);
    brush.soil = amount(Item::Soil);
    brush.body = feet();
    pending_ = 0.0;
    if (mode == SculptMode::Flatten) {
        if (!plane_) {
            // Near-level ground snaps to level, which is what building usually needs.
            const bool level = hit->normal.y > 0.9;
            plane_ = Plane{hit->position, level ? glm::dvec3(0, 1, 0) : hit->normal};
        }
        brush.radius = brush_ * 1.5;
        brush.normal = plane_->normal;
        brush.center -= plane_->normal * glm::dot(brush.center - plane_->point, plane_->normal);
        if (glm::length(brush.center - eye()) > Reach + 1.0) return {};
    }
    auto result = world.sculpt(brush);
    amount(Item::Soil) = std::clamp(amount(Item::Soil) + result.soil, 0.0, SoilCapacity);
    gain(Item::Iron, result.iron);
    gain(Item::Crystal, result.crystal);
    gain(Item::Scrap, result.scrap);
    return result;
}

void Player::resizeBrush(double change) {
    if (std::isfinite(change)) brush_ = std::clamp(brush_ + change, 1.0, 3.0);
}

double Player::gain(Item item, double wanted) {
    if (!std::isfinite(wanted) || wanted <= 0.0) return 0.0;
    const double fits = std::clamp(info(item).limit - amount(item), 0.0, wanted); // never takes away from an overfull stack
    amount(item) += fits;
    return fits;
}

bool Player::canCraft(const Recipe& recipe) const {
    if (amount(recipe.result) + 1.0 > info(recipe.result).limit) return false;
    return std::all_of(recipe.needs.begin(), recipe.needs.end(), [&](const Ingredient& need) { return amount(need.item) >= need.amount; });
}

std::string Player::craft(const Recipe& recipe) {
    if (dead()) return {};
    const std::string name(info(recipe.result).name);
    if (amount(recipe.result) + 1.0 > info(recipe.result).limit) return "NO ROOM FOR ANOTHER " + name;
    if (!canCraft(recipe)) {
        std::string text = name + " NEEDS";
        for (const auto& need : recipe.needs) if (need.amount > 0.0)
            text += (&need == recipe.needs.data() ? " " : ", ") + std::to_string(static_cast<int>(need.amount)) + " " + std::string(info(need.item).name);
        return text;
    }
    for (const auto& need : recipe.needs) amount(need.item) -= need.amount;
    amount(recipe.result) += 1.0;
    return "BUILT: " + name;
}

std::string Player::craft(Item item) {
    const auto recipe = std::find_if(Recipes.begin(), Recipes.end(), [item](const Recipe& r) { return r.result == item; });
    return recipe == Recipes.end() ? std::string() : craft(*recipe);
}

std::string Player::useMedkit() {
    if (dead()) return {};
    if (amount(Item::Medkit) < 1.0) return "NO MEDKITS - CRAFT ONE WITH TAB";
    if (state_.health >= MaxHealth) return "YOU ARE NOT HURT";
    amount(Item::Medkit) -= 1.0;
    heal(50.0);
    return "PATCHED UP";
}

std::string Player::collect(const SculptResult& result) {
    Loot total;
    for (const auto& prop : result.fallen) {
        const auto found = loot(prop.kind, prop.position);
        total.crystal += found.crystal;
        total.scrap += found.scrap;
        total.electronics += found.electronics;
    }
    std::string text;
    for (const auto& [item, wanted] : {std::pair{Item::Crystal, total.crystal}, std::pair{Item::Scrap, total.scrap}, std::pair{Item::Electronics, total.electronics}}) {
        if (wanted <= 0.0) continue;
        const int got = static_cast<int>(gain(item, wanted));
        text += (text.empty() ? "" : "   ") + (got > 0 ? "+" + std::to_string(got) + " " + std::string(info(item).name) : std::string(info(item).name) + " FULL");
    }
    return text;
}

std::string Player::placeBeacon(const std::optional<RayHit>& hit) {
    if (dead()) return {};
    if (amount(Item::Beacon) < 1.0) return "NO BEACONS - PRESS R TO BUILD ONE";
    if (!hit || hit->distance > Reach || hit->normal.y < 0.6) return "AIM AT FLATTER GROUND NEARBY";
    if (state_.beacons.size() >= BeaconLimit) return "TOO MANY BEACONS";
    amount(Item::Beacon) -= 1.0;
    state_.beacons.push_back(hit->position);
    return "BEACON SET - YOU WILL RISE HERE";
}

std::string Player::takeBeacon(const World& world) {
    if (dead()) return {};
    double reach = 4.0;
    if (const auto wall = raycast(world, eye(), direction(), reach)) reach = wall->distance + 0.3;
    for (std::size_t i = 0; i < state_.beacons.size(); ++i) {
        // Closest approach of the view ray to the middle of the post.
        const auto offset = state_.beacons[i] + glm::dvec3(0, 0.7, 0) - eye();
        const double along = glm::dot(offset, direction());
        if (along < 0.0 || along > reach || glm::length(offset - direction() * along) > 0.6) continue;
        state_.beacons.erase(state_.beacons.begin() + static_cast<std::ptrdiff_t>(i));
        amount(Item::Beacon) += 1.0;
        return "BEACON PACKED UP";
    }
    return {};
}

void Player::settleBeacons(const World& world, double dt) {
    for (auto& beacon : state_.beacons) {
        if (!world.loaded(beacon.x, beacon.z)) continue;
        if (world.solid(beacon + glm::dvec3(0, 0.25, 0))) beacon.y = std::min(beacon.y + 4.0 * dt, WorldHeight - 4.0);
        else if (!world.solid(beacon - glm::dvec3(0, 0.1, 0))) beacon.y = std::max(0.0, beacon.y - 8.0 * dt);
    }
}

void Player::damage(double amount, glm::dvec3 push) {
    if (dead() || !std::isfinite(amount) || amount <= 0.0 || !finite(push)) return;
    amount *= 1.0 - 0.15 * this->amount(Item::Plating);
    state_.health = std::max(0.0, state_.health - amount);
    push_ += push;
    hurt_ = 1.0;
    sinceHurt_ = 0.0;
}

void Player::launch(double speed) {
    if (dead() || !std::isfinite(speed) || speed <= 0.0) return;
    velocity_.y = std::max(velocity_.y, 0.0) + speed;
    grounded_ = false;
}

void Player::heal(double amount) {
    if (dead() || !std::isfinite(amount) || amount <= 0.0) return;
    state_.health = std::min(MaxHealth, state_.health + amount);
}

void Player::respawn(glm::dvec3 position) {
    state_.x = position.x; state_.y = position.y; state_.z = position.z;
    state_.health = MaxHealth;
    resetMotion();
}

void Player::resetMotion() {
    velocity_ = push_ = glm::dvec3(0.0);
    hurt_ = 0.0;
    grounded_ = false;
    pending_ = 0.0;
    plane_.reset();
}
} // namespace ashfall
