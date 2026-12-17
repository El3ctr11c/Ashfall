#include "ashfall/config.hpp"
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace ashfall {
namespace {
std::string trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
double number(const std::string& value, double low, double high) {
    std::size_t end = 0;
    const double result = std::stod(value, &end);
    if (end != value.size() || !std::isfinite(result) || result < low || result > high)
        throw std::runtime_error("value outside allowed range: " + value);
    return result;
}
int integer(const std::string& value, int low, int high) {
    const double result = number(value, low, high);
    if (std::floor(result) != result) throw std::runtime_error("expected integer: " + value);
    return static_cast<int>(result);
}
bool boolean(const std::string& value) {
    if (value == "true" || value == "1") return true;
    if (value == "false" || value == "0") return false;
    throw std::runtime_error("expected true or false: " + value);
}
}
Config Config::load(const std::filesystem::path& path, bool required) {
    Config c;
    std::ifstream file(path);
    if (!file) {
        if (required || std::filesystem::exists(path)) throw std::runtime_error("Cannot read config: " + path.string());
        return c;
    }
    std::string line;
    int lineNumber = 0;
    std::unordered_set<std::string> seen;
    while (std::getline(file, line)) {
        ++lineNumber;
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;
        try {
            const auto equal = line.find('=');
            if (equal == std::string::npos) throw std::runtime_error("expected key = value");
            const auto key = trim(line.substr(0, equal));
            const auto value = trim(line.substr(equal + 1));
            if (!seen.insert(key).second) throw std::runtime_error("duplicate key: " + key);
            if (key == "width") c.width = integer(value, 640, 3840);
            else if (key == "height") c.height = integer(value, 360, 2160);
            else if (key == "view_radius") c.viewRadius = integer(value, 2, 12);
            else if (key == "workers") c.workers = static_cast<unsigned>(integer(value, 1, 4));
            else if (key == "render_scale") c.renderScale = static_cast<float>(number(value, 0.35, 1.0));
            else if (key == "color_levels") {
                c.colorLevels = integer(value, 0, 64);
                if (c.colorLevels == 1) throw std::runtime_error("color_levels must be 0 (off) or 2-64");
            }
            else if (key == "dither") c.dither = boolean(value);
            else if (key == "creatures") c.creatures = boolean(value);
            else if (key == "character" && !value.empty()) c.character = value;
            else if (key == "third_person") c.thirdPerson = boolean(value);
            else if (key == "vsync") c.vsync = boolean(value);
            else if (key == "sensitivity") c.sensitivity = number(value, 0.01, 1.0);
            else if (key == "autosave_seconds") c.autosaveSeconds = number(value, 5, 600);
            else if (key == "day_length_seconds") c.dayLengthSeconds = number(value, 60, 86400);
            else if (key == "seed") {
                const double seed = number(value, 0, std::numeric_limits<std::uint32_t>::max());
                if (std::floor(seed) != seed) throw std::runtime_error("seed must be an integer");
                c.seed = static_cast<std::uint32_t>(seed);
            }
            else if (key == "save_path" && !value.empty()) c.savePath = value;
            else throw std::runtime_error("unknown or empty setting: " + key);
        } catch (const std::exception& e) {
            throw std::runtime_error(path.string() + ":" + std::to_string(lineNumber) + ": " + e.what());
        }
    }
    return c;
}
} // namespace ashfall
