#pragma once
#include "ashfall/types.hpp"
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
namespace ashfall {
struct ColumnRecord { ChunkPos pos; std::vector<SampleEdit> edits; };
// All calls belong to the simulation thread. One atomic transaction checkpoints
// player, inventory, time, and changed terrain columns; untouched terrain is regenerated.
class SaveStore {
public:
    SaveStore(const std::filesystem::path& path, std::uint32_t requestedSeed);
    ~SaveStore();
    SaveStore(const SaveStore&) = delete;
    SaveStore& operator=(const SaveStore&) = delete;
    [[nodiscard]] std::uint32_t seed() const;
    // Areas already played in before the generator changed; see Terrain.
    [[nodiscard]] const std::vector<glm::ivec2>& settled() const;
    [[nodiscard]] std::optional<PlayerState> loadPlayer() const;
    [[nodiscard]] std::vector<SampleEdit> loadColumn(ChunkPos pos) const;
    void save(std::span<const ColumnRecord> columns, const PlayerState& player);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace ashfall
