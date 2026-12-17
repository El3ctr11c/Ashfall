#pragma once
#include "ashfall/world.hpp"
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>

struct TempDirectory {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("ashfall-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDirectory() { std::filesystem::create_directories(path); }
    ~TempDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

// Turns the four columns around the origin into a level floor at y = 50 under open sky.
inline void flattenArena(ashfall::World& world) {
    using namespace ashfall;
    for (const double x : {-8.0, 8.0}) for (const double z : {-8.0, 8.0}) world.loadSpawn(x, z);
    for (int z = -18; z <= 18; z += 3) for (int x = -18; x <= 18; x += 3) {
        if (!world.loaded(x, z)) continue;
        for (int y = 56; y <= 92; y += 4) { Brush dig; dig.center = {x, y, z}; dig.radius = 6.0; world.sculpt(dig); }
        for (int y = 32; y <= 46; y += 4) {
            Brush fill;
            fill.mode = SculptMode::Raise;
            fill.center = {x, y, z};
            fill.radius = 6.0;
            world.sculpt(fill);
        }
    }
    for (int pass = 0; pass < 3; ++pass) for (int z = -16; z <= 16; z += 2) for (int x = -16; x <= 16; x += 2) {
        if (!world.loaded(x, z)) continue;
        Brush level;
        level.mode = SculptMode::Flatten;
        level.center = {x, 50, z};
        level.radius = 8.0;
        world.sculpt(level);
    }
}
