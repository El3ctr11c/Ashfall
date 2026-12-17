#include "ashfall/creatures.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace ashfall {
namespace {
constexpr double Gravity = 24.0;
constexpr double HuskDamage = 14.0, EmberDamage = 18.0;
constexpr double BlastRadius = 3.6, BlastReach = 6.0, BlastDamage = 130.0;
constexpr double StrikeDamage = 20.0, SlugDamage = 60.0, ParryDamage = 100.0;
constexpr double ProjectileRadius = 0.25;
constexpr double ForgetDistance = 48.0;
constexpr glm::vec3 Blood{0.62F, 0.03F, 0.03F}, Fire{1.0F, 0.55F, 0.15F};

glm::dvec3 unit(glm::dvec3 v, glm::dvec3 fallback = {1, 0, 0}) {
    const double length = glm::length(v);
    return length > 1.0e-9 ? v / length : fallback;
}

// Squared distance from a point to an upright box standing at `base`.
double boxDistance2(glm::dvec3 point, glm::dvec3 base, double radius, double height) {
    const glm::dvec3 nearest = glm::clamp(point, base - glm::dvec3(radius, 0, radius),
                                          base + glm::dvec3(radius, height, radius));
    const glm::dvec3 delta = point - nearest;
    return glm::dot(delta, delta);
}

std::optional<double> rayBox(glm::dvec3 origin, glm::dvec3 direction, glm::dvec3 lo, glm::dvec3 hi) {
    double enter = 0.0, leave = std::numeric_limits<double>::infinity();
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(direction[axis]) < 1.0e-12) {
            if (origin[axis] < lo[axis] || origin[axis] > hi[axis]) return std::nullopt;
            continue;
        }
        double a = (lo[axis] - origin[axis]) / direction[axis];
        double b = (hi[axis] - origin[axis]) / direction[axis];
        if (a > b) std::swap(a, b);
        enter = std::max(enter, a);
        leave = std::min(leave, b);
        if (enter > leave) return std::nullopt;
    }
    return enter;
}

// Caves stay dark all day; everything at the surface follows the sun.
bool deep(const World& world, glm::dvec3 p) { return p.y < world.terrain().height(p.x, p.z) - 6.0; }
} // namespace

const CreatureInfo& info(CreatureKind kind) {
    static constexpr std::array<CreatureInfo, 2> Kinds = {{
        {"HUSK",  0.35, 1.90, 60.0, 3.1},
        {"EMBER", 0.40, 0.80, 40.0, 4.0},
    }};
    return Kinds.at(static_cast<std::size_t>(kind));
}

Creature& Creatures::spawn(CreatureKind kind, glm::dvec3 position) {
    Creature creature;
    creature.kind = kind;
    creature.position = position;
    creature.health = info(kind).health;
    creature.cooldown = 1.0; // never attack on the frame of arrival
    creatures_.push_back(creature);
    return creatures_.back();
}

void Creatures::clear() {
    creatures_.clear();
    projectiles_.clear();
    particles_.clear();
    spawnTimer_ = 4.0;
}

void Creatures::burst(glm::dvec3 position, glm::vec3 color, int count, double speed, bool glowing) {
    for (int i = 0; i < count && particles_.size() < ParticleLimit; ++i) {
        const glm::dvec3 direction(roll(-1, 1), roll(-0.2, 1.2), roll(-1, 1));
        particles_.push_back({position + direction * 0.15, direction * roll(0.4, 1.0) * speed,
                              color * static_cast<float>(roll(0.6, 1.1)), static_cast<float>(roll(0.03, 0.09)),
                              static_cast<float>(roll(0.5, 1.4)), glowing});
    }
}

void Creatures::trySpawn(const World& world, const Player& player) {
    if (creatures_.size() >= Limit) return;
    const double angle = roll(0.0, 2.0 * std::numbers::pi), distance = roll(14.0, 26.0);
    const auto origin = player.feet();
    const int x = static_cast<int>(std::floor(origin.x + std::cos(angle) * distance));
    const int z = static_cast<int>(std::floor(origin.z + std::sin(angle) * distance));
    if (!world.loaded(x, z)) return;
    const int top = std::min(static_cast<int>(origin.y) + 12, WorldHeight - 4);
    const int bottom = std::max(static_cast<int>(origin.y) - 12, 1);
    for (int y = top; y >= bottom; --y) {
        const auto floor = world.sample(x, y, z), above = world.sample(x, y + 1, z);
        if (!floor.solid() || above.solid() || world.sample(x, y + 2, z).solid() || world.sample(x, y + 3, z).solid()) continue;
        const glm::dvec3 base(x, y + floor.value() / (floor.value() - above.value()), z);
        const bool underground = deep(world, base);
        const bool surface = !underground && world.exposure(base + glm::dvec3(0, 0.5, 0)) > 0.99;
        if (!underground && !(surface && night(player.state().dayTime))) continue;
        if (surface && roll(0, 1) < 0.35) spawn(CreatureKind::Ember, base + glm::dvec3(0, 4, 0));
        else spawn(CreatureKind::Husk, base);
        return;
    }
}

void Creatures::stepHusk(const World& world, Player& player, Creature& c, double dt) {
    const auto& kind = info(c.kind);
    const glm::dvec3 offset = player.feet() - c.position;
    const glm::dvec3 flat(offset.x, 0, offset.z);
    const double distance = glm::length(flat);
    glm::dvec3 wish(0.0);
    if (!player.dead()) {
        if (distance > 0.05) c.yaw = std::atan2(flat.z, flat.x);
        const bool level = std::abs(offset.y) < 1.8;
        if (c.windup > 0.0) {
            c.windup -= dt; // rooted while swinging, which leaves time to step back
            if (c.windup <= 0.0) {
                c.windup = 0.0;
                c.cooldown = 1.0;
                if (distance < 1.6 && level) player.damage(HuskDamage, unit(flat) * 7.0);
            }
        } else if (distance < 1.3 && level) {
            if (c.cooldown <= 0.0) c.windup = 0.35;
        } else {
            wish = unit(flat) * kind.speed;
        }
    }
    c.velocity.x = wish.x + c.push.x;
    c.velocity.z = wish.z + c.push.z;
    c.velocity.y = std::max(c.velocity.y - Gravity * dt, -20.0);
    if (c.grounded && c.velocity.y <= 0.0) c.velocity.y = -4.0; // stay on downhill slopes
    const glm::dvec3 before = c.position;
    const bool wasGrounded = c.grounded;
    const auto contact = moveBody(world, c.position, c.velocity * dt, kind.radius, kind.height);
    c.grounded = contact.ground && c.velocity.y <= 0.0;
    if (c.grounded || (wasGrounded && c.velocity.y < 0.0)) c.velocity.y = 0.0;
    if (contact.ceiling) c.velocity.y = std::min(c.velocity.y, 0.0);
    if (contact.wall && c.grounded && glm::length(wish) > 0.0) c.velocity.y = 8.5; // try to clear the obstacle
    c.stride += std::hypot(c.position.x - before.x, c.position.z - before.z);
}

void Creatures::stepEmber(const World& world, const Player& player, Creature& c, double dt) {
    const auto& kind = info(c.kind);
    const glm::dvec3 center = c.position + glm::dvec3(0, kind.height / 2, 0);
    const glm::dvec3 offset = player.eye() - center;
    const double distance = glm::length(offset);
    glm::dvec3 wish(0.0);
    c.stride += dt;
    if (!player.dead()) {
        c.yaw = std::atan2(offset.z, offset.x);
        const glm::dvec3 away = unit(glm::dvec3(-offset.x, 0, -offset.z));
        const glm::dvec3 orbit(-away.z, 0, away.x);
        const glm::dvec3 post = player.eye() + away * 9.0 + orbit * 3.0 + glm::dvec3(0, 2.5, 0);
        const glm::dvec3 toPost = post - center;
        if (glm::length(toPost) > 0.5) wish = unit(toPost) * kind.speed;
        if (c.windup > 0.0) {
            c.windup -= dt;
            if (c.windup <= 0.0) {
                c.windup = 0.0;
                c.cooldown = roll(2.0, 3.2);
                projectiles_.push_back({center, unit(offset) * 11.0, 5.0, false});
            }
        } else if (c.cooldown <= 0.0 && distance < 24.0 && !raycast(world, center, offset, distance)) {
            c.windup = 0.6;
        }
    }
    c.velocity += (wish - c.velocity) * std::min(1.0, dt * 2.5);
    const auto contact = moveBody(world, c.position, (c.velocity + c.push) * dt, kind.radius, kind.height);
    if (contact.wall || contact.ceiling || contact.ground) c.velocity *= 0.9;
}

void Creatures::stepProjectiles(World& world, Player& player, double dt) {
    std::vector<glm::dvec3> blasts; // resolved after the loop
    for (auto& shot : projectiles_) {
        shot.life -= dt;
        if (shot.charge) shot.velocity.y -= 14.0 * dt;
        // Fast parried shots are subdivided so they cannot skip through a target.
        const int steps = std::max(1, static_cast<int>(std::ceil(glm::length(shot.velocity) * dt / 0.2)));
        for (int i = 0; i < steps && shot.life > 0.0; ++i) {
            shot.position += shot.velocity * (dt / steps);
            const bool ground = world.solid(shot.position);
            bool hit = ground;
            if (shot.charge) {
                for (const auto& c : creatures_) {
                    const auto& kind = info(c.kind);
                    hit |= boxDistance2(shot.position, c.position, kind.radius, kind.height) < ProjectileRadius * ProjectileRadius;
                }
                if (hit) { blasts.push_back(shot.position); shot.life = 0.0; }
                continue;
            }
            if (shot.reflected) {
                for (auto& c : creatures_) {
                    const auto& kind = info(c.kind);
                    if (c.health <= 0.0 || boxDistance2(shot.position, c.position, kind.radius, kind.height) >
                                               ProjectileRadius * ProjectileRadius) continue;
                    wound(c, ParryDamage, unit(shot.velocity));
                    hit = true;
                    break;
                }
            } else if (!player.dead() && boxDistance2(shot.position, player.feet(), Player::Radius, Player::Height) <
                                             ProjectileRadius * ProjectileRadius) {
                player.damage(EmberDamage, unit(glm::dvec3(shot.velocity.x, 0, shot.velocity.z)) * 5.0);
                hit = true;
            }
            if (hit) {
                if (ground) {
                    Brush crater;
                    crater.center = shot.position;
                    crater.radius = 1.4;
                    debris(world.sculpt(crater));
                }
                burst(shot.position, Fire, 14, 5.0, true);
                shot.life = 0.0;
            }
        }
    }
    std::erase_if(projectiles_, [](const Projectile& shot) { return shot.life <= 0.0; });
    for (const auto& center : blasts) explode(world, player, center);
}

void Creatures::stepParticles(const World& world, double dt) {
    for (auto& p : particles_) {
        p.life -= static_cast<float>(dt);
        p.velocity.y -= Gravity * 0.7 * dt;
        const glm::dvec3 next = p.position + p.velocity * dt;
        if (world.solid(next)) p.velocity = glm::dvec3(0.0); // splatter sticks
        else p.position = next;
    }
    std::erase_if(particles_, [](const Particle& p) { return p.life <= 0.0F; });
}

void Creatures::step(World& world, Player& player, double dt) {
    if (!std::isfinite(dt) || dt <= 0.0) return;
    dt = std::min(dt, 0.05); // keeps every sweep in moveBox below one voxel
    spawnTimer_ -= dt;
    if (spawnTimer_ <= 0.0) {
        spawnTimer_ = 3.0;
        if (spawning_ && !player.dead()) trySpawn(world, player);
    }
    const auto home = player.feet();
    std::erase_if(creatures_, [&](const Creature& c) {
        return !world.loaded(c.position.x, c.position.z) || glm::length(c.position - home) > ForgetDistance;
    });
    lightTimer_ -= dt;
    if (lightTimer_ <= 0.0) {
        lightTimer_ = 0.2;
        for (auto& c : creatures_) c.exposure = static_cast<float>(world.exposure(c.position + glm::dvec3(0, 1, 0)));
    }
    const bool sunlit = !night(player.state().dayTime);
    for (std::size_t i = 0; i < creatures_.size(); ++i) {
        auto& c = creatures_[i];
        c.cooldown = std::max(0.0, c.cooldown - dt);
        c.hurt = std::max(0.0, c.hurt - dt);
        c.push *= std::exp(-6.0 * dt);
        // Neighbors drift apart rather than stacking into a single silhouette.
        for (std::size_t j = 0; j < creatures_.size(); ++j) {
            const glm::dvec3 gap = c.position - creatures_[j].position;
            if (i != j && glm::dot(gap, gap) < 0.81) c.push += unit({gap.x, 0, gap.z}, {i < j ? 1.0 : -1.0, 0, 0}) * (8.0 * dt);
        }
        if (c.kind == CreatureKind::Husk) stepHusk(world, player, c, dt);
        else stepEmber(world, player, c, dt);
        if (sunlit && spawning_ && c.exposure > 0.6F) {
            c.health -= 15.0 * dt; // daylight burns off whatever the night left behind
            if (roll(0, 1) < dt * 12.0) burst(c.position + glm::dvec3(0, 1, 0), Fire, 1, 2.0, true);
        }
    }
    stepProjectiles(world, player, dt);
    reap();
    stepParticles(world, dt);
}

void Creatures::reap() {
    for (const auto& c : creatures_) {
        if (c.health > 0.0) continue;
        burst(c.position + glm::dvec3(0, info(c.kind).height / 2, 0),
              c.kind == CreatureKind::Husk ? Blood : Fire, 45, 7.0, c.kind == CreatureKind::Ember);
    }
    std::erase_if(creatures_, [](const Creature& c) { return c.health <= 0.0; });
}

void Creatures::wound(Creature& c, double amount, glm::dvec3 direction) {
    c.health -= amount;
    c.hurt = 0.12;
    c.windup = 0.0; // a hit interrupts the attack it is answering
    c.push += glm::dvec3(direction.x, 0, direction.z) * 7.0;
    burst(c.position + glm::dvec3(0, info(c.kind).height * 0.65, 0), Blood, 12, 5.0);
}

std::optional<CreatureHit> Creatures::aim(const World& world, const Player& player, double reach) const {
    const auto origin = player.eye(), direction = player.direction();
    if (const auto wall = raycast(world, origin, direction, reach)) reach = wall->distance;
    std::optional<CreatureHit> best;
    for (std::size_t i = 0; i < creatures_.size(); ++i) {
        const auto& c = creatures_[i];
        const auto& kind = info(c.kind);
        const auto distance = rayBox(origin, direction, c.position - glm::dvec3(kind.radius, 0, kind.radius),
                                     c.position + glm::dvec3(kind.radius, kind.height, kind.radius));
        if (c.health > 0.0 && distance && *distance <= reach && (!best || *distance < best->distance)) best = CreatureHit{i, *distance};
    }
    return best;
}

std::string Creatures::reward(Player& player, const Creature& c) {
    if (c.health > 0.0) return {};
    player.gain(Item::Iron, 1.0);
    return std::string(info(c.kind).name) + " DESTROYED / +1 IRON";
}

std::string Creatures::strike(const World& world, Player& player) {
    if (player.dead()) return {};
    const auto target = aim(world, player, StrikeReach);
    if (!target) return {};
    auto& c = creatures_[target->index];
    wound(c, StrikeDamage, player.direction());
    if (c.health <= 0.0) player.heal(20.0); // only close kills heal, rewarding the risk
    return reward(player, c);
}

bool Creatures::parry(const Player& player) {
    if (player.dead()) return false;
    for (auto& shot : projectiles_) {
        const glm::dvec3 offset = shot.position - player.eye();
        if (shot.reflected || shot.charge || glm::length(offset) > 4.0 || glm::dot(unit(offset), player.direction()) < 0.6) continue;
        shot.reflected = true;
        shot.velocity = player.direction() * 32.0;
        shot.position = player.eye() + player.direction() * 0.5;
        shot.life = 3.0;
        burst(shot.position, {1.0F, 0.95F, 0.8F}, 10, 4.0, true);
        return true;
    }
    return false;
}

std::string Creatures::fireSlug(World& world, Player& player) {
    if (player.dead()) return {};
    if (player.amount(Item::Iron) < 1.0) return "NEED 1 IRON TO FIRE";
    player.amount(Item::Iron) -= 1.0;
    const auto target = aim(world, player, SlugReach);
    double length = SlugReach;
    if (target) length = target->distance;
    else if (const auto wall = raycast(world, player.eye(), player.direction(), SlugReach)) length = wall->distance;
    for (double d = 1.0; d < length; d += 0.6) {
        if (particles_.size() >= ParticleLimit) break;
        particles_.push_back({player.eye() + player.direction() * d - glm::dvec3(0, 0.12, 0), {}, Fire, 0.03F, 0.18F, true});
    }
    burst(player.eye() + player.direction() * std::max(0.0, length - 0.1), Fire, 10, 5.0, true);
    if (!target && length < SlugReach) {
        Brush hole;
        hole.center = player.eye() + player.direction() * length;
        hole.radius = 1.1;
        debris(world.sculpt(hole));
    }
    if (!target) return {};
    auto& c = creatures_[target->index];
    wound(c, SlugDamage, player.direction());
    return reward(player, c);
}

std::string Creatures::throwCharge(Player& player) {
    if (player.dead()) return {};
    if (player.amount(Item::Charge) < 1.0) return "NO CHARGES - PRESS G TO BUILD ONE";
    player.amount(Item::Charge) -= 1.0;
    Projectile shot;
    shot.position = player.eye() + player.direction() * 0.6;
    shot.velocity = player.direction() * 16.0 + glm::dvec3(0, 2.5, 0);
    shot.life = 10.0;
    shot.charge = true;
    projectiles_.push_back(shot);
    return {};
}

void Creatures::explode(World& world, Player& player, glm::dvec3 center) {
    Brush crater;
    crater.center = center;
    crater.radius = BlastRadius;
    debris(world.sculpt(crater)); // blasted ground is lost, not collected
    const auto strength = [&](glm::dvec3 target) { return std::clamp(1.0 - glm::length(target - center) / BlastReach, 0.0, 1.0); };
    for (auto& c : creatures_) {
        const auto middle = c.position + glm::dvec3(0, info(c.kind).height / 2, 0);
        if (const double s = strength(middle); s > 0.0) wound(c, BlastDamage * s, unit(middle - center));
    }
    const auto middle = player.feet() + glm::dvec3(0, Player::Height / 2, 0);
    const auto away = middle - center;
    if (const double s = strength(middle); s > 0.0) player.damage(70.0 * s, unit({away.x, 0, away.z}) * (14.0 * s));
    burst(center, Fire, 70, 13.0, true);
    burst(center, {0.45F, 0.26F, 0.20F}, 60, 10.0);
}

void Creatures::debris(const SculptResult& result) {
    for (const auto& prop : result.fallen) {
        const glm::vec3 color = prop.kind == PropKind::Tree ? glm::vec3(0.55F, 0.10F, 0.10F) :
                                prop.kind == PropKind::BurntTree || prop.kind == PropKind::Stump ? glm::vec3(0.12F, 0.10F, 0.11F) :
                                prop.kind == PropKind::Crystal ? glm::vec3(0.35F, 0.90F, 0.95F) : glm::vec3(0.42F, 0.37F, 0.44F);
        for (int i = 0; i < 4; ++i) burst(prop.position + glm::dvec3(0, 0.5 + i * 0.6, 0), color, 8, 4.0, prop.kind == PropKind::Crystal);
    }
}
} // namespace ashfall
