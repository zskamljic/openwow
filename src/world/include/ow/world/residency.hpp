#pragma once

// Which cached GPU things (texture slots, models) may be freed. Users acquire and release a key; a key
// nobody holds goes idle, stamped with the device frame it went idle in. It is not freed at once: a
// creature that respawns or a tile on the unload boundary takes it back for free within the grace
// period. collect() returns the keys that may go now - idle long enough, or, under pressure, the
// oldest idle ones whose last frame has finished on the GPU. No GPU here, so the policy is testable.

#include <cstddef>
#include <cstdint>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ow::world {

// How long something nobody holds stays loaded: ~30 s at 60 fps.
inline constexpr std::uint64_t kIdleGraceFrames = 1800;

template <typename Key> class Residency {
public:
    // One more user of `key` (new, or idle and now revived).
    void acquire(const Key& key) {
        auto& e = m_entries[key];
        if (e.refs++ == 0 && e.idle) {
            m_idle.erase({e.idleSince, key});
            e.idle = false;
        }
    }
    // One user fewer; the last one leaves `key` idle since `frame` (the frame that may still use it).
    // Unknown keys are ignored.
    void release(const Key& key, std::uint64_t frame) {
        const auto it = m_entries.find(key);
        if (it == m_entries.end() || it->second.refs == 0) {
            return;
        }
        if (--it->second.refs == 0) {
            it->second.idle = true;
            it->second.idleSince = frame;
            m_idle.emplace(frame, key);
        }
    }
    // The keys to free at device frame `now`, oldest first, forgotten here: every key idle for `grace`
    // frames or more, then up to `pressure` more of the oldest idle ones that no frame in flight can
    // still use (idle since a frame at least `framesInFlight` before `now`).
    std::vector<Key> collect(std::uint64_t now, std::uint64_t framesInFlight, std::uint64_t grace,
                             std::size_t pressure = 0) {
        std::vector<Key> out;
        for (auto it = m_idle.begin(); it != m_idle.end();) {
            const auto since = it->first;
            if (since + framesInFlight > now) {
                break; // newer ones are not finished either
            }
            const bool expired = since + grace <= now;
            if (!expired && pressure == 0) {
                break;
            }
            if (!expired) {
                --pressure;
            }
            out.push_back(it->second);
            m_entries.erase(it->second);
            it = m_idle.erase(it);
        }
        return out;
    }

    [[nodiscard]] std::uint32_t refs(const Key& key) const {
        const auto it = m_entries.find(key);
        return it == m_entries.end() ? 0 : it->second.refs;
    }
    [[nodiscard]] std::size_t idleCount() const { return m_idle.size(); }
    [[nodiscard]] std::size_t size() const { return m_entries.size(); }

private:
    struct Entry {
        std::uint32_t refs = 0;
        bool idle = false;
        std::uint64_t idleSince = 0;
    };
    std::unordered_map<Key, Entry> m_entries;
    std::set<std::pair<std::uint64_t, Key>> m_idle; // (idle since, key): oldest first
};

} // namespace ow::world
