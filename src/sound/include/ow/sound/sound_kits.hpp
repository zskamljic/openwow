#pragma once

// SoundEntries.dbc as the client plays it (T-0127; docs/re/sound.md): a kit is up to ten files under one
// directory, each with a weight, and a volume. Which file a play takes is the client's shuffle bag (0x004CBAC0):
// each file's remaining count starts at its weight, a pick takes a random file by remaining count (never the one
// picked last, unless the bag had to be refilled twice) and spends one, and an empty bag refills from the weights.

#include "ow/core/strings.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::db {
class Database;
}

namespace ow::sound {

inline constexpr std::uint32_t kKitLoops = 0x200; // SoundEntries flags: a kit played on a channel loops (0x004C6A40)

struct SoundKit {
    std::uint32_t id = 0;
    std::uint32_t type = 0;
    std::string name;
    std::vector<std::string> files; // full archive paths, directory + file
    std::array<std::uint32_t, 10> weights{};
    std::array<std::int32_t, 10> remaining{}; // the bag (the runtime kit's +0x70)
    std::int32_t last = -1;                   // the file picked last (+0x44)
    float volume = 1.0f;
    std::uint32_t flags = 0;
    float minDistance = 0.0f;
    float distanceCutoff = 0.0f;
};

// The file index a play of `kit` takes, or nullopt when it has none (orig: 0x004CBAC0 in its random mode 2, the
// one 0x004C5990 sets; the file-cache checks there, 0x004217A0, are not made).
[[nodiscard]] std::optional<std::size_t> pickKitFile(SoundKit& kit, std::mt19937& random);

class SoundKits {
public:
    explicit SoundKits(const db::Database& db);

    // The kit `id`, nullptr for an id the table does not have (0x004CC180).
    [[nodiscard]] SoundKit* find(std::uint32_t id);
    // The id of the kit called `name`, case-insensitively, 0 for none (0x004CCAA0, through the name hash).
    [[nodiscard]] std::uint32_t idByName(std::string_view name) const;

private:
    std::unordered_map<std::uint32_t, SoundKit> m_kits;
    std::unordered_map<std::string, std::uint32_t, core::CaseInsensitiveHash, core::CaseInsensitiveEqual> m_names;
};

} // namespace ow::sound
