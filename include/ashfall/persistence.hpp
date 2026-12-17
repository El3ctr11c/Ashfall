#pragma once
#include "ashfall/types.hpp"
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
namespace ashfall {
// All calls belong to the simulation thread. One atomic transaction checkpoints
// player, inventory, time, and pending terrain edits; procedural blocks are implicit.
class SaveStore {
public:
    SaveStore(const std::filesystem::path& path, std::uint32_t requestedSeed);
    ~SaveStore();
    SaveStore(const SaveStore&) = delete;
    SaveStore& operator=(const SaveStore&) = delete;
    [[nodiscard]] std::uint32_t seed() const;
    [[nodiscard]] std::optional<PlayerState> loadPlayer() const;
    [[nodiscard]] std::vector<Edit> loadEdits(ChunkPos pos) const; // includes halo
    void save(std::span<const Edit> edits, const PlayerState& player);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace ashfall
