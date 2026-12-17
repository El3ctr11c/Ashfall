#include "ashfall/character.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <numbers>
#include <stdexcept>

namespace ashfall {
namespace {
constexpr std::array<char, 8> Magic = {'A', 'S', 'H', 'C', 'H', 'A', 'R', '1'};
constexpr double Pi = std::numbers::pi;
constexpr double RunSpeed = 7.2;
constexpr std::size_t at(Bone bone) { return static_cast<std::size_t>(bone); }
constexpr std::array<Bone, BoneCount> Parents = {
    Bone::Count, Bone::Hips, Bone::Spine, Bone::Chest,
    Bone::Chest, Bone::UpperArmL, Bone::ForearmL, Bone::Chest, Bone::UpperArmR, Bone::ForearmR,
    Bone::Hips, Bone::ThighL, Bone::ShinL, Bone::Hips, Bone::ThighR, Bone::ShinR,
    Bone::Head, Bone::HairUpperL, Bone::Head, Bone::HairUpperR};
double wrap(double angle) { return std::remainder(angle, 2.0 * Pi); }
double ease(double value, double target, double rate, double dt) { return value + (target - value) * (1.0 - std::exp(-rate * dt)); }
// Positive pitch swings a hanging limb forward and tips the head up.
glm::quat pitch(double angle) { return glm::angleAxis(static_cast<float>(angle), glm::vec3(0, 0, 1)); }
glm::quat yaw(double angle) { return glm::angleAxis(static_cast<float>(-angle), glm::vec3(0, 1, 0)); } // positive turns right
glm::quat roll(double angle) { return glm::angleAxis(static_cast<float>(angle), glm::vec3(1, 0, 0)); }
glm::quat between(glm::vec3 from, glm::vec3 to) {
    const glm::vec3 axis = glm::cross(from, to);
    const float length = glm::length(axis);
    if (length < 1.0e-5F) return glm::quat(1, 0, 0, 0);
    return glm::angleAxis(std::atan2(length, glm::dot(from, to)), axis / length);
}
} // namespace

CharacterModel CharacterModel::load(const std::filesystem::path& path) {
    const auto fail = [&](const char* why) { throw std::runtime_error("Character " + path.string() + ": " + why); };
    std::ifstream file(path, std::ios::binary);
    if (!file) fail("cannot be opened");
    const auto read = [&](void* to, std::size_t bytes) {
        if (!file.read(static_cast<char*>(to), static_cast<std::streamsize>(bytes))) fail("is cut short");
    };
    std::array<char, 8> magic{};
    std::array<std::uint32_t, 4> counts{}; // vertices, indices, layers, bones
    read(magic.data(), magic.size());
    if (magic != Magic) fail("is not an exported character; run tools/export_character.py");
    read(counts.data(), sizeof(counts));
    if (counts[0] == 0 || counts[0] > 65535 || counts[1] == 0 || counts[1] > 300'000 || counts[1] % 3 != 0 ||
        counts[2] == 0 || counts[2] > 32 || counts[3] != BoneCount) fail("has unsupported sizes; export it again");
    CharacterModel model;
    model.name = path.stem().string();
    model.layers = static_cast<int>(counts[2]);
    model.vertices.resize(counts[0]);
    model.indices.resize(counts[1]);
    model.pixels.resize(std::size_t{counts[2]} * TextureSize * TextureSize * 4);
    read(model.joints.data(), sizeof(model.joints));
    read(model.vertices.data(), model.vertices.size() * sizeof(CharacterVertex));
    read(model.indices.data(), model.indices.size() * sizeof(std::uint16_t));
    read(model.pixels.data(), model.pixels.size());
    const auto sane = [](glm::vec3 v) { return glm::all(glm::lessThan(glm::abs(v), glm::vec3(100.0F))); }; // false for NaN
    for (const auto& joint : model.joints) if (!sane(joint)) fail("has a damaged skeleton");
    for (const auto& v : model.vertices) {
        int weight = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            weight += v.weights[i];
            if (v.bones[i] >= BoneCount) fail("refers to a missing bone");
        }
        if (weight != 255 || !sane(v.position) || !sane(v.texture)) fail("has a damaged vertex");
    }
    for (const auto index : model.indices) if (index >= model.vertices.size()) fail("has a damaged triangle");
    return model;
}
std::vector<std::filesystem::path> findCharacters(const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> found;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error))
        if (entry.path().extension() == ".char") found.push_back(entry.path());
    std::sort(found.begin(), found.end());
    return found;
}

void CharacterAnimator::update(const Player& player, bool working, bool acting, double dt) {
    if (!std::isfinite(dt) || dt <= 0.0) return;
    dt = std::min(dt, 0.1);
    const double look = static_cast<double>(player.state().yaw) * Pi / 180.0;
    if (!started_ || glm::length(player.feet() - last_) > 4.0) { // first frame, respawn, or reload
        reset();
        started_ = true;
        last_ = player.feet();
        walked_ = player.walked();
        bodyYaw_ = look;
    }
    time_ += dt;
    const auto velocity = (player.feet() - last_) / dt;
    last_ = player.feet();
    const double pace = std::hypot(velocity.x, velocity.z);
    speed_ = ease(speed_, std::min(pace, RunSpeed), 10.0, dt);
    climb_ = ease(climb_, std::clamp(velocity.y, -14.0, 14.0), 10.0, dt);
    air_ = ease(air_, player.grounded() || player.dead() ? 0.0 : 1.0, 12.0, dt);
    work_ = ease(work_, working ? 1.0 : 0.0, 14.0, dt);
    engagedFor_ = working || acting ? 1.2 : std::max(0.0, engagedFor_ - dt);
    ready_ = ease(ready_, engaged() ? 1.0 : 0.0, 12.0, dt);
    fallen_ = ease(fallen_, player.dead() ? 1.0 : 0.0, 7.0, dt);

    // Face the view while engaged, otherwise the direction of travel. Standing still changes nothing.
    const double before = bodyYaw_;
    const bool moving = pace > 0.4;
    if (!player.dead() && (engaged() || moving)) {
        const double facing = engaged() ? look : std::atan2(velocity.z, velocity.x);
        bodyYaw_ = wrap(bodyYaw_ + wrap(facing - bodyYaw_) * (1.0 - std::exp(-11.0 * dt)));
    }
    // The head glances along with the view, but looks ahead again once the view comes around in front.
    const double side = wrap(look - bodyYaw_);
    const bool glancing = engaged() || std::abs(side) < 1.2;
    const double follow = engaged() ? 30.0 : 7.0;
    aimYaw_ = ease(aimYaw_, glancing ? std::clamp(side, -1.4, 1.4) : 0.0, follow, dt);
    aimPitch_ = ease(aimPitch_, glancing ? static_cast<double>(player.state().pitch) * Pi / 180.0 : 0.0, follow, dt);

    // While engaged, legs turn toward the direction of travel and step backwards beyond a right angle.
    double direction = 1.0;
    if (moving && engaged()) {
        double heading = wrap(std::atan2(velocity.z, velocity.x) - bodyYaw_);
        if (std::abs(heading) > 1.75) { heading = wrap(heading + Pi); direction = -1.0; }
        heading_ = ease(heading_, heading, 10.0, dt);
    } else heading_ = ease(heading_, 0.0, 6.0, dt);
    const double stepped = std::clamp(player.walked() - walked_, 0.0, 2.0);
    walked_ = player.walked();
    phase_ = std::fmod(phase_ + direction * stepped * 2.0 * Pi / (1.7 + 0.22 * speed_), 2.0 * Pi);

    // Long hair trails on a damped spring; small steps keep it stable at any frame rate.
    const double turnRate = std::clamp(wrap(bodyYaw_ - before) / dt, -8.0, 8.0);
    const glm::dvec2 rest(-0.075 * speed_ * direction * std::cos(heading_) + 0.03 * std::min(climb_, 0.0), -0.05 * turnRate);
    for (double left = dt; left > 0.0; left -= 1.0 / 120.0) {
        const double h = std::min(left, 1.0 / 120.0);
        hairVelocity_ += ((rest - hair_) * 70.0 - hairVelocity_ * 9.0) * h;
        hair_ = glm::clamp(hair_ + hairVelocity_ * h, glm::dvec2(-0.9, -0.5), glm::dvec2(0.3, 0.5));
    }
}

Pose CharacterAnimator::pose(const CharacterModel& model) const {
    std::array<glm::quat, BoneCount> local;
    local.fill(glm::quat(1, 0, 0, 0));
    const auto set = [&](Bone bone, glm::quat rotation) { local[at(bone)] = rotation; };
    const double alive = 1.0 - fallen_, grounded = (1.0 - air_) * alive;
    const double gait = std::clamp(speed_ / RunSpeed, 0.0, 1.0) * grounded;
    const double stride = std::min(1.0, gait * 1.5); // walking already takes long steps
    const double swing = std::sin(phase_), lift = std::cos(phase_);
    const double breath = std::sin(time_ * 2.0) * 0.015 * alive;
    const double lean = -0.16 * gait * std::cos(heading_);

    set(Bone::Hips, yaw(heading_ * stride) * pitch(lean * 0.5));
    set(Bone::Spine, yaw(-heading_ * stride * 0.5) * pitch(lean * 0.5 + aimPitch_ * 0.12 * alive));
    set(Bone::Chest, yaw(-heading_ * stride * 0.5 + aimYaw_ * 0.25 * alive + swing * 0.10 * stride) * pitch(aimPitch_ * 0.12 * alive + breath));
    set(Bone::Head, yaw(aimYaw_ * 0.6 * alive - swing * 0.10 * stride) * pitch(aimPitch_ * 0.4 * alive - lean - breath));
    const auto leg = [&](Bone thigh, Bone shin, Bone foot, double s, double c, double airThigh, double airShin) {
        const double hip = s * (0.42 + 0.22 * gait) * stride + airThigh * air_;
        const double knee = -(std::max(0.0, c) * (0.55 + 0.75 * gait) + 0.10) * stride + airShin * air_;
        set(thigh, pitch(hip));
        set(shin, pitch(knee));
        set(foot, pitch(-(hip + knee) * 0.5));
    };
    leg(Bone::ThighL, Bone::ShinL, Bone::FootL, swing, lift, 0.75, -1.0);
    leg(Bone::ThighR, Bone::ShinR, Bone::FootR, -swing, -lift, 0.05, -0.65);
    set(Bone::UpperArmL, roll(0.5 * air_ + 0.7 * fallen_) * pitch(-swing * 0.65 * stride + 0.04));
    set(Bone::ForearmL, pitch(0.18 * alive + 0.75 * gait + 0.4 * air_));
    set(Bone::UpperArmR, roll(-0.7 * fallen_) * pitch((0.10 + 0.45 * work_ + swing * 0.12 * stride) * alive));
    for (const auto& [upper, lower] : {std::pair{Bone::HairUpperL, Bone::HairLowerL}, std::pair{Bone::HairUpperR, Bone::HairLowerR}}) {
        // Cancel the head's tilt so hair keeps hanging down.
        set(upper, roll(hair_.y) * pitch(hair_.x * 0.7 - aimPitch_ * 0.55 * alive));
        set(lower, roll(hair_.y * 0.8) * pitch(hair_.x * 0.8 + std::sin(phase_ * 2.0) * 0.06 * stride));
    }

    std::array<glm::quat, BoneCount> turned;
    std::array<glm::vec3, BoneCount> place;
    const float dip = static_cast<float>((0.035 * std::abs(swing) + 0.02) * stride);
    const auto joint = [&](Bone bone) { return model.joints[at(bone)]; };
    glm::vec3 aim(0);
    for (std::size_t i = 0; i < BoneCount; ++i) {
        if (Parents[i] == Bone::Count) {
            turned[i] = local[i];
            place[i] = model.joints[i] - glm::vec3(0, dip, 0);
        } else {
            const auto parent = at(Parents[i]);
            turned[i] = turned[parent] * local[i];
            place[i] = place[parent] + turned[parent] * (model.joints[i] - model.joints[parent]);
        }
        if (static_cast<Bone>(i) == Bone::ForearmR) {
            // The tool arm points at the target, carried lower while idle.
            const double up = aimPitch_ * ready_, across = aimYaw_ * ready_;
            const glm::vec3 target(std::cos(up) * std::cos(across), std::sin(up) - 0.35 * (1.0 - work_) - 0.55 * (1.0 - ready_), std::cos(up) * std::sin(across));
            const glm::vec3 straight = glm::normalize(joint(Bone::HandR) - joint(Bone::ForearmR) + glm::vec3(0, -1.0e-6F, 0));
            const auto pointed = between(straight, glm::normalize(target + glm::vec3(1.0e-4F, 0, 0)));
            turned[i] = glm::slerp(pointed, turned[i], static_cast<float>(fallen_));
            aim = turned[i] * straight;
        }
    }
    // Yaw zero faces +X. The dead tip over backwards onto the ground.
    glm::mat4 root = glm::rotate(glm::mat4(1.0F), static_cast<float>(-bodyYaw_), glm::vec3(0, 1, 0));
    root = glm::translate(root, glm::vec3(0, 0.14F * static_cast<float>(fallen_), 0));
    root = glm::rotate(root, static_cast<float>(fallen_ * Pi * 0.5), glm::vec3(0, 0, 1));
    Pose result;
    for (std::size_t i = 0; i < BoneCount; ++i)
        result.bones[i] = root * glm::translate(glm::mat4(1.0F), place[i]) * glm::mat4_cast(turned[i]) * glm::translate(glm::mat4(1.0F), -model.joints[i]);
    const glm::vec3 side = glm::normalize(glm::cross(aim, std::abs(aim.y) < 0.98F ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
    const glm::vec3 grip = place[at(Bone::HandR)] + aim * 0.06F;
    constexpr float ToolScale = 0.62F; // the first-person model is oversized for the hand
    result.tool = root * glm::scale(glm::mat4(glm::vec4(side, 0), glm::vec4(glm::cross(side, aim), 0), glm::vec4(-aim, 0), glm::vec4(grip, 1)), glm::vec3(ToolScale));
    return result;
}

void ChaseCamera::update(const World& world, const Player& player, bool engaged, double dt, double distance) {
    constexpr double Margin = 0.25, AimReach = 60.0;
    const auto forward = player.direction();
    const double look = static_cast<double>(player.state().yaw) * Pi / 180.0;
    const glm::dvec3 right(-std::sin(look), 0.0, std::cos(look));
    const auto pivot = player.eye();
    shoulder_ = ease(shoulder_, engaged ? 0.85 : 0.40, 6.0, dt); // closer to centered while orbiting
    const auto offset = -forward * distance + right * (shoulder_ * (distance < 2.0 ? 0.6 : 1.0)) + glm::dvec3(0, 0.02, 0);
    const double length = glm::length(offset);
    const auto way = offset / length;
    const auto wall = raycast(world, pivot, way, length + Margin);
    const double room = std::clamp((wall ? wall->distance : length + Margin) - Margin, 0.0, length);
    // Pull in at once when something is in the way, then drift back out.
    distance_ = distance_ <= 0.0 || room < distance_ ? room : ease(distance_, room, 5.0, dt);
    position_ = pivot + way * distance_;
    const auto hit = raycast(world, pivot, forward, AimReach);
    const double reach = hit ? hit->distance : AimReach;
    aimDistance_ = aimDistance_ <= 0.0 ? reach : ease(aimDistance_, reach, 20.0, dt);
    aim_ = pivot + forward * aimDistance_;
}
} // namespace ashfall
