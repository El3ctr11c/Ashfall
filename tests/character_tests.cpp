#include "ashfall/character.hpp"
#include "support.hpp"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
using namespace ashfall;
namespace {
void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
glm::vec3 at(const Pose& pose, const CharacterModel& model, Bone bone) {
    const auto i = static_cast<std::size_t>(bone);
    return glm::vec3(pose.bones[i] * glm::vec4(model.joints[i], 1));
}
CharacterModel figure() {
    CharacterModel m;
    m.layers = 1;
    const auto joint = [&](Bone bone, glm::vec3 p) { m.joints[static_cast<std::size_t>(bone)] = p; };
    joint(Bone::Hips, {0, 0.95F, 0}); joint(Bone::Spine, {0, 1.05F, 0}); joint(Bone::Chest, {0, 1.25F, 0}); joint(Bone::Head, {0, 1.45F, 0});
    for (const bool left : {true, false}) {
        const float z = left ? -1.0F : 1.0F;
        joint(left ? Bone::UpperArmL : Bone::UpperArmR, {0, 1.35F, 0.12F * z}); joint(left ? Bone::ForearmL : Bone::ForearmR, {0, 1.15F, 0.2F * z});
        joint(left ? Bone::HandL : Bone::HandR, {0, 0.95F, 0.27F * z}); joint(left ? Bone::ThighL : Bone::ThighR, {0, 0.93F, 0.08F * z});
        joint(left ? Bone::ShinL : Bone::ShinR, {0, 0.5F, 0.08F * z}); joint(left ? Bone::FootL : Bone::FootR, {0, 0.08F, 0.08F * z});
        joint(left ? Bone::HairUpperL : Bone::HairUpperR, {-0.1F, 1.5F, 0.1F * z}); joint(left ? Bone::HairLowerL : Bone::HairLowerR, {-0.1F, 1.0F, 0.1F * z});
    }
    m.vertices = {{{0, 0, 0}, {0, 0, 0}, {0, 0, 0, 0}, {255, 0, 0, 0}}, {{0, 1, 0}, {0, 1, 0}, {3, 0, 0, 0}, {255, 0, 0, 0}}, {{0, 1, 1}, {1, 1, 0}, {3, 2, 0, 0}, {200, 55, 0, 0}}};
    m.indices = {0, 1, 2};
    m.pixels.assign(256U * 256U * 4U, 200);
    return m;
}
std::string bytes(const CharacterModel& m) {
    std::string out = "ASHCHAR1";
    const auto put = [&](const void* data, std::size_t size) { out.append(static_cast<const char*>(data), size); };
    const std::array<std::uint32_t, 4> counts = {static_cast<std::uint32_t>(m.vertices.size()), static_cast<std::uint32_t>(m.indices.size()), 1, BoneCount};
    put(counts.data(), sizeof(counts)); put(m.joints.data(), sizeof(m.joints));
    put(m.vertices.data(), m.vertices.size() * sizeof(CharacterVertex)); put(m.indices.data(), m.indices.size() * 2); put(m.pixels.data(), m.pixels.size());
    return out;
}
void testFiles() {
    TempDirectory temp;
    const auto path = temp.path / "hero.char";
    const auto write = [&](const std::string& data) { std::ofstream(path, std::ios::binary) << data; };
    const auto refused = [&](const std::string& data) {
        write(data);
        try { (void)CharacterModel::load(path); } catch (const std::exception&) { return true; }
        return false;
    };
    const auto good = bytes(figure());
    write(good);
    const auto loaded = CharacterModel::load(path);
    check(loaded.name == "hero" && loaded.vertices.size() == 3 && loaded.indices.size() == 3 && loaded.joints == figure().joints && loaded.pixels.back() == 200, "Character file did not load");
    check(findCharacters(temp.path).size() == 1 && findCharacters(temp.path / "none").empty(), "Character files were not listed");
    check(refused(good.substr(0, good.size() - 1)) && refused("") && refused("not a model at all"), "A cut short character was accepted");
    auto broken = figure(); broken.indices[2] = 3; check(refused(bytes(broken)), "Bad triangle accepted");
    broken = figure(); broken.vertices[0].bones[0] = BoneCount; check(refused(bytes(broken)), "Bad bone accepted");
    broken = figure(); broken.vertices[0].weights[0] = 9; check(refused(bytes(broken)), "Bad weights accepted");
    broken = figure(); broken.vertices[0].position.x = NAN; check(refused(bytes(broken)), "Bad position accepted");
}
void testAnimation() {
    const auto model = figure();
    PlayerState state;
    state.y = 60; state.yaw = 90; state.pitch = 0; // facing +Z
    TempDirectory temp;
    SaveStore store(temp.path / "w.db", 7);
    World world(store, 2, 1);
    flattenArena(world);
    state.x = 0; state.z = -6; state.y = 50.6;
    Player player(state);
    for (int i = 0; i < 60; ++i) player.step(world, {}, 1.0 / 120);
    check(player.grounded(), "Test player is not standing");
    CharacterAnimator animator;
    animator.update(player, false, false, 0.016);
    auto pose = animator.pose(model);
    check(at(pose, model, Bone::HandR).x < -0.1F && at(pose, model, Bone::HandL).x > 0.1F, "Facing +Z, the right hand belongs at -X");
    check(glm::dot(glm::normalize(-glm::vec3(pose.tool[2])), glm::vec3(0, 0, 1)) > 0.5F, "The tool does not point ahead");

    float most = -9, least = 9, lowest = 9;
    for (int i = 0; i < 180; ++i) {
        player.step(world, {1, 0, false, true}, 1.0 / 120);
        animator.update(player, true, true, 1.0 / 120);
        pose = animator.pose(model);
        for (const auto& bone : pose.bones) for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) check(std::isfinite(bone[c][r]), "Pose is not finite");
        if (i < 60) continue;
        const float gap = at(pose, model, Bone::FootL).z - at(pose, model, Bone::FootR).z;
        most = std::max(most, gap); least = std::min(least, gap);
        lowest = std::min({lowest, at(pose, model, Bone::FootL).y, at(pose, model, Bone::FootR).y});
    }
    check(most > 0.3F && least < -0.3F, "Running does not alternate the legs");
    check(lowest > -0.1F, "Running pushes the feet into the ground");
    check(at(pose, model, Bone::HairLowerL).z < at(pose, model, Bone::HairUpperL).z, "Hair does not trail behind");

    // Orbiting the view around a standing character must leave it alone, so its face can be seen.
    const auto facing = [&] { const auto p = animator.pose(model); return glm::normalize(glm::cross(at(p, model, Bone::ThighR) - at(p, model, Bone::ThighL), glm::vec3(0, -1, 0))); };
    for (int i = 0; i < 240; ++i) { player.step(world, {}, 1.0 / 120); animator.update(player, false, false, 1.0 / 120); }
    check(!animator.engaged() && facing().z > 0.95F, "Character does not face ahead");
    for (int i = 0; i < 120; ++i) { player.look(1.5, 0, 1.0); animator.update(player, false, false, 1.0 / 120); }
    check(facing().z > 0.95F, "Orbiting the view turned the character");
    for (int i = 0; i < 60; ++i) { player.step(world, {1, 0, false, false}, 1.0 / 120); animator.update(player, false, false, 1.0 / 120); }
    check(facing().z < -0.95F, "Character does not face where it walks");
    player.state().yaw = 90;
    for (int i = 0; i < 60; ++i) animator.update(player, false, true, 1.0 / 120);
    check(facing().z > 0.95F, "Acting does not turn the character toward the view");

    player.state().pitch = 60;
    for (int i = 0; i < 60; ++i) animator.update(player, true, true, 1.0 / 60);
    const auto tool = glm::normalize(-glm::vec3(animator.pose(model).tool[2]));
    check(glm::dot(tool, glm::vec3(player.direction())) > 0.98F, "The tool does not follow the aim");
    player.damage(1000);
    for (int i = 0; i < 120; ++i) animator.update(player, false, false, 1.0 / 60);
    check(at(animator.pose(model), model, Bone::Head).y < 0.5F, "The dead stay standing");

    // The camera sits behind the player but never inside the ground.
    Player walker(state);
    ChaseCamera camera;
    for (int i = 0; i < 120; ++i) { walker.step(world, {}, 1.0 / 120); camera.update(world, walker, true, 1.0 / 120); }
    check(camera.position().z < walker.state().z - 2.0 && !camera.crowded(), "Camera is not behind the player");
    for (int pitch = -80; pitch <= 80; pitch += 10) for (int turn = 0; turn < 360; turn += 45) {
        walker.state().pitch = static_cast<float>(pitch); walker.state().yaw = static_cast<float>(turn);
        camera.update(world, walker, true, 1.0 / 60);
        check(!world.solid(camera.position()), "Camera entered the ground");
    }
    walker.state().pitch = 0;
    for (int i = 0; i < 120; ++i) camera.update(world, walker, false, 1.0 / 60, ChaseCamera::Near);
    check(glm::length(camera.position() - walker.eye()) < 1.7 && !camera.crowded(), "Close view is not close");
    walker.state().pitch = -50;
    for (int i = 0; i < 120; ++i) camera.update(world, walker, true, 1.0 / 60);
    const auto hit = raycast(world, walker.eye(), walker.direction(), 60);
    check(hit && glm::length(hit->position - camera.aim()) < 0.05, "Crosshair is not where the player aims");
}
}
void testCharacter() { testFiles(); testAnimation(); }
