// CPU cost of generating and meshing terrain columns, without graphics or storage.
#include "ashfall/terrain.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using namespace ashfall;
    using Clock = std::chrono::steady_clock;
    if (argc > 1 && std::string(argv[1]) == "--help") { std::puts("Usage: ashfall_bench [seed]  (measures 128 columns)"); return 0; }
    const Terrain terrain(argc > 1 ? static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 713U);
    constexpr int Columns = 128;
    std::vector<double> generation, meshing;
    std::size_t triangles = 0, bytes = 0;
    for (int i = -4; i < Columns; ++i) { // negative rounds warm up
        const ChunkPos pos{(i * 37 % 100) * 17, i * 5};
        const auto a = Clock::now();
        const auto data = terrain.generate(pos);
        const auto props = terrain.props(pos, data);
        const auto b = Clock::now();
        const auto mesh = buildMesh(data);
        const auto c = Clock::now();
        if (i < 0) continue;
        generation.push_back(std::chrono::duration<double, std::milli>(b - a).count());
        meshing.push_back(std::chrono::duration<double, std::milli>(c - b).count());
        triangles += mesh.indices.size() / 3;
        bytes += mesh.vertices.size() * sizeof(Vertex) + mesh.indices.size() * sizeof(std::uint32_t);
    }
    const auto report = [](const char* name, std::vector<double> times) {
        std::sort(times.begin(), times.end());
        double total = 0.0;
        for (const double t : times) total += t;
        std::printf("%-11s mean %.3f ms | p95 %.3f ms\n", name, total / static_cast<double>(times.size()), times[times.size() * 95 / 100]);
    };
    report("Generation", generation);
    report("Meshing", meshing);
    std::printf("Per column  %zu triangles, %.1f KiB\n", triangles / Columns, static_cast<double>(bytes) / Columns / 1024.0);
}
