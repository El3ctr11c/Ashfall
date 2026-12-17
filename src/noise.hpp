// Internal to the terrain generator. Changing anything here changes every world.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace ashfall {
// Integer hashing keeps the generator independent of platform RNG libraries.
inline std::uint32_t hash(int x, int y, int z, std::uint32_t seed) {
    auto h = seed ^ (static_cast<std::uint32_t>(x) * 0x9e3779b9U);
    h ^= static_cast<std::uint32_t>(y) * 0x85ebca6bU;
    h ^= static_cast<std::uint32_t>(z) * 0xc2b2ae35U;
    h ^= h >> 16U; h *= 0x7feb352dU;
    h ^= h >> 15U; h *= 0x846ca68bU;
    return h ^ (h >> 16U);
}

inline double lattice(int x, int y, int z, std::uint32_t seed) {
    return static_cast<double>(hash(x, y, z, seed) & 0xffffU) / 32767.5 - 1.0;
}

inline double smooth(double t) { return t * t * (3.0 - 2.0 * t); }
inline double mix(double a, double b, double t) { return a + (b - a) * t; }

inline double noise2(double x, double z, std::uint32_t seed) {
    const int ix = static_cast<int>(std::floor(x));
    const int iz = static_cast<int>(std::floor(z));
    const double tx = smooth(x - ix), tz = smooth(z - iz);
    return mix(mix(lattice(ix, 0, iz, seed), lattice(ix + 1, 0, iz, seed), tx),
               mix(lattice(ix, 0, iz + 1, seed), lattice(ix + 1, 0, iz + 1, seed), tx), tz);
}

inline double noise3(double x, double y, double z, std::uint32_t seed) {
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const int iz = static_cast<int>(std::floor(z));
    const double tx = smooth(x - ix), ty = smooth(y - iy), tz = smooth(z - iz);
    const double a = mix(lattice(ix, iy, iz, seed), lattice(ix + 1, iy, iz, seed), tx);
    const double b = mix(lattice(ix, iy + 1, iz, seed), lattice(ix + 1, iy + 1, iz, seed), tx);
    const double c = mix(lattice(ix, iy, iz + 1, seed), lattice(ix + 1, iy, iz + 1, seed), tx);
    const double d = mix(lattice(ix, iy + 1, iz + 1, seed), lattice(ix + 1, iy + 1, iz + 1, seed), tx);
    return mix(mix(a, b, ty), mix(c, d, ty), tz);
}

inline double ramp(double low, double high, double value) {
    return smooth(std::clamp((value - low) / (high - low), 0.0, 1.0));
}
} // namespace ashfall
