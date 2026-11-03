#pragma once

// owbot --loot N: the end-to-end check of the loot protocol (T-0330) against a real server. Up to N times:
// pick the nearest living creature without NPC flags, kill it with the GM command `.damage` (the account must be
// a GM), teleport onto the corpse with `.go xyz`, right-click it (unitInteraction, then Session::interact),
// take the money and every item we may take, and watch our backpack fields (PLAYER_FIELD_PACK_SLOT_1..16)
// for an item of the looted entry. Stops after the first corpse that had an item, which is the pass.

#include "ow/client/session.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>

namespace owbot {

class LootRun {
public:
    explicit LootRun(int attempts) : m_attemptsLeft(attempts) {}
    // One step; call it every loop iteration. Returns false once the run is over.
    bool update(ow::client::Session& s);
    // An item of the looted entry arrived in the backpack.
    [[nodiscard]] bool passed() const { return m_passed; }

private:
    enum class Step : std::uint8_t { Settle, Pick, WaitDead, Teleport, Open, Take, WaitBag, Done };
    using Clock = std::chrono::steady_clock;
    void next(Step step) {
        m_step = step;
        m_since = Clock::now();
    }
    [[nodiscard]] bool waited(double seconds) const {
        return std::chrono::duration<double>(Clock::now() - m_since).count() >= seconds;
    }
    void giveUp(ow::client::Session& s, const char* why);
    void pick(ow::client::Session& s, const ow::object::Object& self);
    void take(ow::client::Session& s, const ow::object::Object& self);
    void waitBag(ow::client::Session& s, const ow::object::Object& self);
    // Once teleported onto the corpse: right-click it.
    void arrive(ow::client::Session& s, const ow::object::Object& self, const ow::object::Object& target);
    // The steps about the creature itself: waiting for it to die, the teleport, the loot window.
    void onTarget(ow::client::Session& s, const ow::object::Object& self, const ow::object::Object& target);

    Step m_step = Step::Settle;
    Clock::time_point m_since = Clock::now();
    int m_attemptsLeft;
    std::uint64_t m_target = 0;
    std::set<std::uint64_t> m_tried;
    std::uint32_t m_wantedEntry = 0;
    std::map<std::uint64_t, std::uint32_t> m_before; // backpack item guid -> stack count, before taking
    std::optional<ow::net::Vec3> m_teleportedTo;     // where the last `.go xyz` put us
    bool m_passed = false;
};

} // namespace owbot
