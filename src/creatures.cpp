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
constexpr double StrikeDamage = 20.0, ParryDamage = 100.0, NailDamage = 7.0;
constexpr double ChargeSelfDamage = 70.0, RocketSelfDamage = 25.0; // rockets may be ridden
constexpr double CloseKill = 5.0;  // kills nearer than this heal, rewarding the risk
constexpr double CoinSize = 0.45;  // generous, since coins are small and moving
constexpr float BeamLife = 0.14F;
constexpr std::size_t BeamLimit = 64;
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
    beams_.clear();
    news_.clear();
    holding_ = false;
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
                projectiles_.push_back({center, unit(offset) * 11.0, 5.0});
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
    std::vector<std::pair<glm::dvec3, double>> blasts; // resolved after the loop
    for (auto& shot : projectiles_) {
        const bool explosive = shot.kind == ShotKind::Charge || shot.kind == ShotKind::Rocket;
        if (shot.kind == ShotKind::Rocket) {
            if (roll(0, 1) < dt * 60.0) burst(shot.position, holding_ ? glm::vec3(0.5F, 0.8F, 1.0F) : Fire, 1, 1.0, true);
            if (holding_) continue;
        }
        shot.life -= dt;
        if (shot.kind == ShotKind::Charge || shot.kind == ShotKind::Coin) shot.velocity.y -= 14.0 * dt;
        // Fast parried shots are subdivided so they cannot skip through a target.
        const int steps = std::max(1, static_cast<int>(std::ceil(glm::length(shot.velocity) * dt / 0.2)));
        for (int i = 0; i < steps && shot.life > 0.0; ++i) {
            shot.position += shot.velocity * (dt / steps);
            const bool ground = world.solid(shot.position);
            bool hit = ground;
            if (shot.kind == ShotKind::Coin) {
                if (ground) shot.life = 0.0;
                continue;
            }
            if (explosive) {
                for (const auto& c : creatures_) {
                    const auto& kind = info(c.kind);
                    hit |= boxDistance2(shot.position, c.position, kind.radius, kind.height) < ProjectileRadius * ProjectileRadius;
                }
                if (hit) { blasts.emplace_back(shot.position, shot.kind == ShotKind::Rocket ? RocketSelfDamage : ChargeSelfDamage); shot.life = 0.0; }
                continue;
            }
            const bool nail = shot.kind == ShotKind::Nail;
            if (nail || shot.kind == ShotKind::Parried) {
                for (auto& c : creatures_) {
                    const auto& kind = info(c.kind);
                    if (c.health <= 0.0 || boxDistance2(shot.position, c.position, kind.radius, kind.height) >
                                               ProjectileRadius * ProjectileRadius) continue;
                    wound(c, nail ? NailDamage : ParryDamage, unit(shot.velocity), nail ? 0.5 : 7.0);
                    news_ += reward(player, c);
                    hit = true;
                    break;
                }
            } else if (!player.dead() && boxDistance2(shot.position, player.feet(), Player::Radius, Player::Height) <
                                             ProjectileRadius * ProjectileRadius) {
                player.damage(EmberDamage, unit(glm::dvec3(shot.velocity.x, 0, shot.velocity.z)) * 5.0);
                hit = true;
            }
            if (hit) {
                if (ground && !nail) {
                    Brush crater;
                    crater.center = shot.position;
                    crater.radius = 1.4;
                    debris(world.sculpt(crater));
                }
                burst(shot.position, Fire, nail ? 2 : 14, nail ? 2.5 : 5.0, true);
                shot.life = 0.0;
            }
        }
    }
    std::erase_if(projectiles_, [](const Projectile& shot) { return shot.life <= 0.0; });
    for (const auto& [center, selfDamage] : blasts) explode(world, player, center, selfDamage);
}

void Creatures::stepParticles(const World& world, double dt) {
    for (auto& p : particles_) {
        p.life -= static_cast<float>(dt);
        p.velocity.y -= Gravity * 0.7 * dt;
        const glm::dvec3 next = p.position + p.velocity * dt;
        if (world.solid(next)) p.velocity = glm::dvec3(0.0); // splatter sticks
        else p.position = next;
    }
    for (auto& beam : beams_) beam.life -= static_cast<float>(dt);
    std::erase_if(beams_, [](const Beam& beam) { return beam.life <= 0.0F; });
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

void Creatures::wound(Creature& c, double amount, glm::dvec3 direction, double push) {
    c.health -= amount;
    c.hurt = 0.12;
    c.windup = 0.0; // a hit interrupts the attack it is answering
    c.push += glm::dvec3(direction.x, 0, direction.z) * push;
    burst(c.position + glm::dvec3(0, info(c.kind).height * 0.65, 0), Blood, std::clamp(static_cast<int>(amount / 2.0), 2, 12), 5.0);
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

std::string Creatures::reward(Player& player, Creature& c) {
    if (c.health > 0.0 || c.paid) return {};
    c.paid = true;
    news_.clear(); // only the latest kill is announced
    if (glm::length(c.position - player.feet()) < CloseKill) player.heal(20.0);
    player.gain(Item::Iron, 1.0);
    return std::string(info(c.kind).name) + " DESTROYED / +1 IRON";
}

std::string Creatures::strike(const World& world, Player& player) {
    if (player.dead()) return {};
    const auto target = aim(world, player, StrikeReach);
    if (!target) return {};
    auto& c = creatures_[target->index];
    wound(c, StrikeDamage, player.direction());
    return reward(player, c);
}

bool Creatures::parry(const Player& player) {
    if (player.dead()) return false;
    for (auto& shot : projectiles_) {
        const glm::dvec3 offset = shot.position - player.eye();
        if (shot.kind != ShotKind::Fireball || glm::length(offset) > 4.0 || glm::dot(unit(offset), player.direction()) < 0.6) continue;
        shot.kind = ShotKind::Parried;
        shot.velocity = player.direction() * 32.0;
        shot.position = player.eye() + player.direction() * 0.5;
        shot.life = 3.0;
        burst(shot.position, {1.0F, 0.95F, 0.8F}, 10, 4.0, true);
        return true;
    }
    return false;
}

void Creatures::shoot(World& world, Player& player, glm::dvec3 direction, Hitscan shot) {
    if (player.dead()) return;
    glm::dvec3 origin = player.eye();
    glm::dvec3 from = origin + direction * 1.3 + unit(glm::cross(direction, glm::dvec3(0, 1, 0))) * 0.28 - glm::dvec3(0, 0.20, 0);
    constexpr int MaxBounces = 8;
    for (int bounce = 0; bounce <= MaxBounces; ++bounce) {
        double end = shot.reach;
        bool ground = false;
        if (const auto wall = raycast(world, origin, direction, end)) { end = wall->distance; ground = true; }
        Projectile* struck = nullptr;
        for (auto& other : projectiles_) {
            if (other.life <= 0.0 || (other.kind != ShotKind::Coin && other.kind != ShotKind::Charge && other.kind != ShotKind::Rocket)) continue;
            const glm::dvec3 offset = other.position - origin;
            const double along = glm::dot(offset, direction);
            if (along < 0.3 || along >= end || glm::length(offset - direction * along) > CoinSize) continue;
            end = along;
            ground = false;
            struck = &other;
        }
        const auto distanceTo = [&](const Creature& c) -> std::optional<double> {
            const auto& kind = info(c.kind);
            if (c.health <= 0.0) return std::nullopt;
            const auto d = rayBox(origin, direction, c.position - glm::dvec3(kind.radius, 0, kind.radius), c.position + glm::dvec3(kind.radius, kind.height, kind.radius));
            return d && *d <= end ? d : std::nullopt;
        };
        const auto hurt = [&](Creature& c, double distance) {
            const double height = (origin + direction * distance).y - c.position.y;
            const bool head = c.kind == CreatureKind::Husk && height > info(c.kind).height * 0.72;
            wound(c, shot.damage * (head ? shot.weakSpot : 1.0), direction, shot.push);
            news_ += reward(player, c);
        };
        if (shot.pierces) {
            for (auto& c : creatures_) if (const auto d = distanceTo(c)) hurt(c, *d);
        } else {
            Creature* nearest = nullptr;
            for (auto& c : creatures_) if (const auto d = distanceTo(c)) { nearest = &c; end = *d; }
            if (nearest) { hurt(*nearest, end); struck = nullptr; ground = false; }
        }
        const glm::dvec3 to = origin + direction * end;
        if (beams_.size() < BeamLimit) beams_.push_back({from, to, shot.color, shot.width, BeamLife});
        if (!struck) {
            if (!ground) return;
            burst(to - direction * 0.1, Fire, 4, 5.0, true);
            for (int i = 0; i < shot.tunnel && shot.carve > 0.0; ++i) {
                Brush hole;
                hole.center = to + direction * (i * shot.carve * 0.8);
                hole.radius = shot.carve;
                debris(world.sculpt(hole));
            }
            return;
        }
        struck->life = 0.0;
        const glm::dvec3 place = struck->position;
        const auto kind = struck->kind;
        std::erase_if(projectiles_, [](const Projectile& other) { return other.life <= 0.0; });
        if (kind != ShotKind::Coin) { explode(world, player, place, kind == ShotKind::Rocket ? RocketSelfDamage : ChargeSelfDamage); return; }
        burst(place, {1.0F, 0.85F, 0.3F}, 8, 5.0, true);
        shot.damage *= 2.0;
        // Another coin first, so a chain keeps growing, then whatever is alive.
        std::optional<glm::dvec3> target;
        double best = shot.reach;
        const auto consider = [&](glm::dvec3 candidate) {
            const double distance = glm::length(candidate - place);
            if (distance < 0.3 || distance >= best || raycast(world, place, candidate - place, distance)) return;
            best = distance;
            target = candidate;
        };
        for (const auto& other : projectiles_) if (other.kind == ShotKind::Coin) consider(other.position);
        if (!target) for (const auto& c : creatures_) if (c.health > 0.0) consider(c.position + glm::dvec3(0, info(c.kind).height * 0.6, 0));
        origin = from = place;
        if (target) direction = unit(*target - place);
    }
}

std::string Creatures::throwCharge(Player& player) {
    if (player.dead()) return {};
    if (player.amount(Item::Charge) < 1.0) return "NO CHARGES - PRESS G TO BUILD ONE";
    player.amount(Item::Charge) -= 1.0;
    Projectile shot;
    shot.position = player.eye() + player.direction() * 0.6;
    shot.velocity = player.direction() * 16.0 + glm::dvec3(0, 2.5, 0);
    shot.life = 10.0;
    shot.kind = ShotKind::Charge;
    projectiles_.push_back(shot);
    return {};
}

void Creatures::explode(World& world, Player& player, glm::dvec3 center, double selfDamage) {
    Brush crater;
    crater.center = center;
    crater.radius = BlastRadius;
    debris(world.sculpt(crater)); // blasted ground is lost, not collected
    const auto strength = [&](glm::dvec3 target) { return std::clamp(1.0 - glm::length(target - center) / BlastReach, 0.0, 1.0); };
    for (auto& c : creatures_) {
        const auto middle = c.position + glm::dvec3(0, info(c.kind).height / 2, 0);
        if (const double s = strength(middle); s > 0.0 && c.health > 0.0) {
            wound(c, BlastDamage * s, unit(middle - center));
            news_ += reward(player, c);
        }
    }
    const auto middle = player.feet() + glm::dvec3(0, Player::Height / 2, 0);
    const auto away = middle - center;
    if (const double s = strength(middle); s > 0.0) {
        player.damage(selfDamage * s, unit({away.x, 0, away.z}) * (14.0 * s * std::hypot(unit(away).x, unit(away).z)));
        player.launch(17.0 * s * unit(away, {0, 1, 0}).y); // a blast underfoot throws the player into the air
    }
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
