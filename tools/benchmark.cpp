#include "ashfall/terrain.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

struct Settings {
    unsigned chunks = 128;
    std::uint32_t seed = 713;
};

std::uint32_t number(std::string_view text, std::string_view option) {
    std::uint32_t result{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        throw std::invalid_argument(std::string(option) + " requires an unsigned decimal integer");
    }
    return result;
}

ashfall::ChunkPos sample(unsigned index) {
    // A repeatable route through all four quadrants. Spacing crosses the broad
    // noise/climate scales instead of measuring only the immediate spawn biome.
    constexpr int stride = 17;
    const int x = static_cast<int>(index % 100U) - 50;
    const int z = static_cast<int>(index / 100U) - 50;
    const unsigned permuted = (index * 37U) % 100U;
    return {x * stride, (z + static_cast<int>(permuted)) * stride};
}

std::size_t exposedFaces(const ashfall::ChunkData& chunk) {
    using namespace ashfall;
    constexpr std::array<BlockPos, 6> directions = {{{-1, 0, 0}, {1, 0, 0},
        {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}}};
    std::size_t count = 0;
    for (int y = 0; y < WorldHeight; ++y) {
        for (int z = 0; z < ChunkSize; ++z) {
            for (int x = 0; x < ChunkSize; ++x) {
                if (chunk.get(x, y, z) == Block::Air) continue;
                for (const auto d : directions) {
                    if (chunk.get(x + d.x, y + d.y, z + d.z) == Block::Air) ++count;
                }
            }
        }
    }
    return count;
}

void hashByte(std::uint64_t& checksum, std::uint8_t value) {
    checksum ^= value;
    checksum *= 1099511628211ULL;
}

void checksumMesh(std::uint64_t& checksum, const ashfall::ChunkData& chunk,
                  const ashfall::Mesh& mesh) {
    for (const auto block : chunk.blocks) hashByte(checksum, static_cast<std::uint8_t>(block));
    for (const auto vertex : mesh.vertices) {
        hashByte(checksum, vertex.x); hashByte(checksum, vertex.y);
        hashByte(checksum, vertex.z); hashByte(checksum, vertex.material);
        hashByte(checksum, vertex.face); hashByte(checksum, vertex.shade);
    }
    for (const auto index : mesh.indices) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            hashByte(checksum, static_cast<std::uint8_t>(index >> shift));
        }
    }
}

double mean(const std::vector<double>& times) {
    double sum = 0.0;
    for (double time : times) sum += time;
    return sum / static_cast<double>(times.size());
}

double p95(std::vector<double> times) {
    std::sort(times.begin(), times.end());
    // Nearest-rank percentile, valid for single-sample runs too.
    const std::size_t rank = (times.size() * 95U + 99U) / 100U;
    return times[rank - 1];
}

void benchmark(const Settings& settings) {
    using namespace ashfall;
    const Terrain terrain(settings.seed);
    std::uint64_t checksum = 14695981039346656037ULL;
    // Four untimed columns remove first-use allocator and instruction-cache costs.
    for (unsigned i = 0; i < 4; ++i) {
        const auto chunk = terrain.generate({static_cast<int>(i) - 2, -1});
        const auto mesh = buildMesh(chunk);
        checksumMesh(checksum, chunk, mesh);
    }

    std::vector<double> generation, meshing;
    generation.reserve(settings.chunks);
    meshing.reserve(settings.chunks);
    std::size_t quads = 0, unmerged = 0, meshBytes = 0, maxMeshBytes = 0, maxCapacityBytes = 0;
    for (unsigned i = 0; i < settings.chunks; ++i) {
        const auto start = Clock::now();
        const auto chunk = terrain.generate(sample(i));
        const auto generated = Clock::now();
        const auto mesh = buildMesh(chunk);
        const auto meshed = Clock::now();
        generation.push_back(std::chrono::duration<double, std::milli>(generated - start).count());
        meshing.push_back(std::chrono::duration<double, std::milli>(meshed - generated).count());
        quads += mesh.quads();
        unmerged += exposedFaces(chunk);
        const std::size_t bytes = mesh.vertices.size() * sizeof(Vertex) +
                                  mesh.indices.size() * sizeof(std::uint32_t);
        const std::size_t capacity = mesh.vertices.capacity() * sizeof(Vertex) +
                                     mesh.indices.capacity() * sizeof(std::uint32_t);
        meshBytes += bytes;
        maxMeshBytes = std::max(maxMeshBytes, bytes);
        maxCapacityBytes = std::max(maxCapacityBytes, capacity);
        checksumMesh(checksum, chunk, mesh);
    }

    const double count = settings.chunks;
    std::cout << "Ashfall CPU terrain benchmark\n"
              << "Seed: " << settings.seed << " | generator: " << GeneratorVersion
              << " | columns: " << settings.chunks << " | size: "
              << ChunkSize << 'x' << WorldHeight << 'x' << ChunkSize << '\n';
#ifdef NDEBUG
    std::cout << "Build: release (NDEBUG)";
#else
    std::cout << "Build: assertions enabled; use Release for comparable timings";
#endif
    std::cout << " | one thread | 4 warmup columns excluded\n" << std::fixed << std::setprecision(3)
              << "Generation: mean " << mean(generation) << " ms | p95 " << p95(generation) << " ms\n"
              << "Meshing:    mean " << mean(meshing) << " ms | p95 " << p95(meshing) << " ms\n"
              << std::setprecision(1)
              << "Geometry: " << static_cast<double>(quads) / count << " greedy quads/column | "
              << static_cast<double>(unmerged) / count << " unmerged visible faces/column\n"
              << "Greedy reduction: " << (unmerged ? (1.0 - static_cast<double>(quads) / static_cast<double>(unmerged)) * 100.0 : 0.0)
              << "% of visible quads\n"
              << "Mesh payload: mean " << static_cast<double>(meshBytes) / count / 1024.0
              << " KiB/column | peak " << static_cast<double>(maxMeshBytes) / 1024.0 << " KiB\n"
              << "Peak CPU vector capacity: " << static_cast<double>(maxCapacityBytes) / 1024.0
              << " KiB (excludes allocator metadata)\n"
              << "Voxel snapshot: " << sizeof(ChunkData) << " bytes/column including halo\n"
              << "Checksum: " << std::hex << checksum << std::dec << '\n'
              << "CPU timings exclude validation/checksums, storage, streaming, and rendering.\n"
              << "These measurements do not establish in-game FPS.\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        Settings settings;
        for (int i = 1; i < argc; ++i) {
            const std::string_view option(argv[i]);
            if (option == "--help") {
                std::cout << "Usage: ashfall_bench [--chunks N] [--seed N]\n"
                          << "  --chunks N   Columns to generate and mesh, 1..10000 (default 128)\n"
                          << "  --seed N     Unsigned 32-bit world seed (default 713)\n"
                          << "  --help       Show this help\n";
                return 0;
            }
            if (option != "--chunks" && option != "--seed") {
                throw std::invalid_argument("Unknown option: " + std::string(option));
            }
            if (++i == argc) throw std::invalid_argument("Missing value for " + std::string(option));
            const auto value = number(argv[i], option);
            if (option == "--chunks") {
                if (value == 0 || value > 10'000) throw std::invalid_argument("--chunks must be between 1 and 10000");
                settings.chunks = value;
            } else {
                settings.seed = value;
            }
        }
        benchmark(settings);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Benchmark failed: " << e.what() << '\n';
        return 1;
    }
}
