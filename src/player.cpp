#include "ashfall/player.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace ashfall {
namespace {
constexpr double ContactEpsilon = 1.0e-7;
constexpr double Reach = 5.0;
constexpr double WalkSpeed = 4.2;
constexpr double SprintSpeed = 6.4;
constexpr double Gravity = 24.0;
constexpr double JumpSpeed = 8.5;
constexpr double SafeLanding = 13.0; // about a 3.5 block drop
constexpr double FallDamage = 6.0;   // per unit of speed beyond a safe landing
constexpr double RecoveryDelay = 6.0, RecoveryRate = 3.0;

bool finite(glm::dvec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool currentTarget(const World& world, const Player& player, const RayHit& hit) {
    if (!world.loaded(hit.block.x, hit.block.z) || !std::isfinite(hit.distance) ||
        hit.distance < 0.0 || hit.distance > Reach ||
        world.block(hit.block.x, hit.block.y, hit.block.z) != hit.material) return false;
    const auto actual = raycast(world, player.eye(), player.direction(), Reach);
    return actual && actual->block == hit.block && actual->adjacent == hit.adjacent;
}

std::size_t slot(Block block) { return static_cast<std::size_t>(block); }
} // namespace

// The displacement is kept below one voxel by callers. Resolve against
// every occupied cell in the proposed box so a diagonal corner cannot tunnel.
bool moveBox(const World& world, glm::dvec3& position, int axis, double distance, double radius, double height) {
    if (distance == 0.0) return false;
    position[axis] += distance;
    const glm::dvec3 minimum = position - glm::dvec3(radius, 0.0, radius);
    const glm::dvec3 maximum = position + glm::dvec3(radius, height, radius);
    const glm::ivec3 first(glm::floor(minimum + ContactEpsilon));
    const glm::ivec3 last(glm::floor(maximum - ContactEpsilon));
    const double extent = axis == 1 ? (distance > 0.0 ? height : 0.0) : radius;
    bool blocked = false;
    for (int y = first.y; y <= last.y; ++y) {
        for (int z = first.z; z <= last.z; ++z) {
            for (int x = first.x; x <= last.x; ++x) {
                if (!info(world.block(x, y, z)).solid) continue;
                const int coordinate = axis == 0 ? x : (axis == 1 ? y : z);
                if (distance > 0.0) {
                    position[axis] = std::min(position[axis], coordinate - extent - ContactEpsilon);
                } else {
                    position[axis] = std::max(position[axis], coordinate + 1.0 + extent + ContactEpsilon);
                }
                blocked = true;
            }
        }
    }
    return blocked;
}

std::optional<RayHit> raycast(const World& world, glm::dvec3 origin,
                             glm::dvec3 direction, double reach) {
    if (!finite(origin) || !finite(direction) || !std::isfinite(reach) ||
        reach < 0.0 || reach > 1024.0 ||
        std::abs(origin.x) > WorldLimit || std::abs(origin.z) > WorldLimit ||
        std::abs(origin.y) > WorldLimit) return std::nullopt;
    const double length = glm::length(direction);
    if (!std::isfinite(length) || length < 1.0e-12) return std::nullopt;
    direction /= length;
    glm::ivec3 cell(glm::floor(origin));
    glm::ivec3 step{};
    glm::dvec3 next{}, delta{};
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(direction[axis]) < 1.0e-15) {
            step[axis] = 0;
            next[axis] = delta[axis] = std::numeric_limits<double>::infinity();
        } else {
            step[axis] = direction[axis] > 0.0 ? 1 : -1;
            delta[axis] = std::abs(1.0 / direction[axis]);
            const double boundary = cell[axis] + (step[axis] > 0 ? 1.0 : 0.0);
            next[axis] = std::max(0.0, (boundary - origin[axis]) / direction[axis]);
        }
    }

    double distance = 0.0;
    BlockPos adjacent{cell.x, cell.y, cell.z};
    while (distance <= reach) {
        if (!world.loaded(cell.x, cell.z)) return std::nullopt;
        const Block material = world.block(cell.x, cell.y, cell.z);
        if (info(material).solid) {
            return RayHit{{cell.x, cell.y, cell.z}, adjacent, material, distance};
        }
        const int axis = next.x <= next.y && next.x <= next.z ? 0 : (next.y <= next.z ? 1 : 2);
        distance = next[axis];
        if (distance > reach) break;
        adjacent = {cell.x, cell.y, cell.z};
        cell[axis] += step[axis];
        next[axis] += delta[axis];
    }
    return std::nullopt;
}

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
    // The application uses a 120 Hz fixed step. A bounded dt also protects callers
    // resuming after a debugger stop from huge sweeps and unbounded collision work.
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
    if (input.jump && grounded_) velocity_.y = JumpSpeed;
    velocity_.y = std::max(velocity_.y - Gravity * dt, -50.0);
    grounded_ = false;

    glm::dvec3 position(state_.x, state_.y, state_.z);
    const double largest = std::max({std::abs(velocity_.x), std::abs(velocity_.y), std::abs(velocity_.z)}) * dt;
    const int steps = std::max(1, static_cast<int>(std::ceil(largest / 0.2)));
    const double substep = dt / steps;
    for (int i = 0; i < steps; ++i) {
        for (const int axis : {0, 2, 1}) {
            const double movement = velocity_[axis] * substep;
            if (moveBox(world, position, axis, movement, Radius, Height)) {
                if (axis == 1 && movement < 0.0) {
                    grounded_ = true;
                    const double excess = -velocity_.y - SafeLanding;
                    if (excess > 0.0) damage(excess * FallDamage);
                }
                velocity_[axis] = 0.0;
            }
        }
    }
    state_.x = std::clamp(position.x, -WorldLimit + Radius + 1.0, WorldLimit - Radius - 1.0);
    state_.y = position.y;
    state_.z = std::clamp(position.z, -WorldLimit + Radius + 1.0, WorldLimit - Radius - 1.0);
}

glm::dvec3 Player::eye() const { return {state_.x, state_.y + 1.62, state_.z}; }

glm::dvec3 Player::direction() const {
    const double yaw = static_cast<double>(state_.yaw) * std::numbers::pi / 180.0;
    const double pitch = static_cast<double>(state_.pitch) * std::numbers::pi / 180.0;
    return {std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)};
}

bool Player::intersects(BlockPos pos) const {
    return state_.x + Radius > pos.x && state_.x - Radius < pos.x + 1.0 &&
           state_.y + Height > pos.y && state_.y < pos.y + 1.0 &&
           state_.z + Radius > pos.z && state_.z - Radius < pos.z + 1.0;
}

std::string Player::mine(World& world, const std::optional<RayHit>& hit, bool held, double dt) {
    if (!held || !hit || !std::isfinite(dt) || dt <= 0.0 || !currentTarget(world, *this, *hit) ||
        info(hit->material).hardness < 0.0F || !info(hit->material).solid) {
        miningTarget_.reset();
        miningTime_ = 0.0F;
        return {};
    }
    const auto& material = info(hit->material);
    if (!miningTarget_ || *miningTarget_ != hit->block || miningMaterial_ != hit->material) {
        miningTarget_ = hit->block;
        miningMaterial_ = hit->material;
        miningTime_ = 0.0F;
        miningRequired_ = std::max(material.hardness, 0.05F);
    }
    if (state_.inventory[slot(material.drop)] == std::numeric_limits<std::uint32_t>::max()) {
        miningTarget_.reset();
        miningTime_ = 0.0F;
        return "INVENTORY FULL";
    }
    miningTime_ += static_cast<float>(std::min(dt, 0.1));
    if (miningTime_ < miningRequired_) return {};
    miningTarget_.reset();
    miningTime_ = 0.0F;
    if (!world.setBlock(hit->block, Block::Air)) return {};
    ++state_.inventory[slot(material.drop)];
    return "COLLECTED " + std::string(info(material.drop).name);
}

std::string Player::place(World& world, const std::optional<RayHit>& hit) {
    if (!hit || !currentTarget(world, *this, *hit)) return {};
    const BlockPos target = hit->adjacent;
    if (!world.loaded(target.x, target.z) || target.y <= 0 || target.y >= WorldHeight) return "OUTSIDE BUILD AREA";
    if (std::abs(target.x - hit->block.x) + std::abs(target.y - hit->block.y) +
        std::abs(target.z - hit->block.z) != 1) return {};
    if (world.block(target.x, target.y, target.z) != Block::Air) return "SPACE OCCUPIED";
    if (intersects(target)) return "TOO CLOSE TO PLACE";
    if (state_.selected < 0 || state_.selected >= static_cast<int>(Hotbar.size())) return {};
    const Block selected = Hotbar[static_cast<std::size_t>(state_.selected)];
    auto& amount = state_.inventory[slot(selected)];
    if (amount == 0) return "NO " + std::string(info(selected).name);
    if (!world.setBlock(target, selected)) return {};
    --amount;
    return "PLACED " + std::string(info(selected).name);
}

std::string Player::craftPlanks() {
    auto& logs = state_.inventory[slot(Block::Log)];
    auto& planks = state_.inventory[slot(Block::Planks)];
    if (logs == 0) return "NEED 1 LOG";
    if (planks > std::numeric_limits<std::uint32_t>::max() - 4U) return "INVENTORY FULL";
    --logs;
    planks += 4;
    return "CRAFTED 4 PLANKS";
}

std::string Player::craftGlass() {
    auto& sand = state_.inventory[slot(Block::Sand)];
    auto& ore = state_.inventory[slot(Block::Ore)];
    auto& glass = state_.inventory[slot(Block::Glass)];
    if (sand < 2 || ore == 0) return "NEED 2 SAND AND 1 ORE";
    if (glass == std::numeric_limits<std::uint32_t>::max()) return "INVENTORY FULL";
    sand -= 2;
    --ore;
    ++glass;
    return "CRAFTED 1 GLASS";
}

float Player::miningProgress() const {
    return miningTarget_ ? std::clamp(miningTime_ / miningRequired_, 0.0F, 1.0F) : 0.0F;
}

void Player::damage(double amount, glm::dvec3 push) {
    if (dead() || !std::isfinite(amount) || amount <= 0.0 || !finite(push)) return;
    state_.health = std::max(0.0, state_.health - amount);
    push_ += push;
    hurt_ = 1.0;
    sinceHurt_ = 0.0;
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
    miningTarget_.reset();
    miningTime_ = 0.0F;
}
} // namespace ashfall
