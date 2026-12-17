#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
namespace ashfall {
struct Config {
    int width = 1280, height = 720;
    int viewRadius = 4;
    unsigned workers = 1;
    float renderScale = 0.5F;
    int colorLevels = 20; // per channel; zero disables reduction
    bool dither = true;
    bool vsync = true;
    bool creatures = true; // false keeps the world peaceful
    double sensitivity = 0.10;
    double autosaveSeconds = 30.0;
    double dayLengthSeconds = 1200.0;
    std::string character = "neto"; // file name in assets/characters, without .char
    bool thirdPerson = true;        // only applies when a character is available
    std::uint32_t seed = 420;
    std::filesystem::path savePath = "saves/frontier.sqlite3";
    static Config load(const std::filesystem::path& path, bool required = false);
};
} // namespace ashfall
