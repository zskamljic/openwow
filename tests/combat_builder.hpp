#pragma once

// Builds an SMSG_ATTACKERSTATEUPDATE payload the way the server does (AzerothCore's
// Unit::SendAttackStateUpdate), so the tests are written against the wire layout and not against
// our own reader. Shared by combat_test.cpp and the session tests (which deliver it to a
// client::Session a fixture logged in). The parts are collected and assembled by done(), because
// the school count precedes the school list.

#include "ow/core/bytes.hpp"
#include "ow/net/combat.hpp"        // hit_flag
#include "ow/net/movement.hpp"      // writePackedGuid
#include "ow/net/update_object.hpp" // readPackedGuid (reads)

#include <cstdint>
#include <vector>

namespace ow::test {

struct StateUpdateBuilder {
    struct School {
        std::uint32_t mask;
        float damage;
        std::uint32_t amount;
    };

    explicit StateUpdateBuilder(std::uint32_t info, std::uint64_t from, std::uint64_t to)
        : hitInfo(info), attacker(from), target(to) {}

    StateUpdateBuilder& damage(std::uint32_t amount, std::uint32_t overkill = 0) {
        m_damage = amount;
        m_overkill = overkill;
        return *this;
    }
    StateUpdateBuilder& school(std::uint32_t mask, float damage, std::uint32_t amount) {
        m_schools.push_back({.mask = mask, .damage = damage, .amount = amount});
        return *this;
    }
    StateUpdateBuilder& absorbed(std::uint32_t amount) {
        m_absorbed.push_back(amount);
        return *this;
    }
    StateUpdateBuilder& resisted(std::uint32_t amount) {
        m_resisted.push_back(amount);
        return *this;
    }
    StateUpdateBuilder& tail(std::uint8_t state, std::uint32_t spellId = 0) {
        m_victimState = state;
        m_spellId = spellId;
        return *this;
    }
    StateUpdateBuilder& blocked(std::uint32_t amount) {
        m_blocked = amount;
        return *this;
    }
    // The debug tail (hit_flag::Debug): a u32, twelve floats and a u32.
    StateUpdateBuilder& debugTail() {
        m_debug = true;
        return *this;
    }
    [[nodiscard]] std::vector<std::uint8_t> done() const {
        ow::core::ByteWriter w;
        w.put(hitInfo);
        ow::net::writePackedGuid(w, attacker);
        ow::net::writePackedGuid(w, target);
        w.put(m_damage);
        w.put(m_overkill);
        w.put(static_cast<std::uint8_t>(m_schools.size()));
        for (const auto& s : m_schools) {
            w.put(s.mask).put(s.damage).put(s.amount);
        }
        for (const auto a : m_absorbed) {
            w.put(a);
        }
        for (const auto r : m_resisted) {
            w.put(r);
        }
        w.put(m_victimState);
        w.put(std::uint32_t{0}); // attacker state
        w.put(m_spellId);
        if (hitFlag(ow::net::hit_flag::Block)) {
            w.put(m_blocked);
        }
        if (hitFlag(ow::net::hit_flag::RageGain)) {
            w.put(std::uint32_t{0});
        }
        if (m_debug) {
            w.put(std::uint32_t{0});
            for (int i = 0; i < 12; ++i) {
                w.put(0.5f);
            }
            w.put(std::uint32_t{0});
        }
        return std::move(w).data();
    }

private:
    [[nodiscard]] bool hitFlag(std::uint32_t flag) const { return (hitInfo & flag) != 0; }

    std::uint32_t hitInfo = 0;
    std::uint64_t attacker = 0, target = 0;
    std::uint32_t m_damage = 0, m_overkill = 0;
    std::vector<School> m_schools;
    std::vector<std::uint32_t> m_absorbed, m_resisted;
    std::uint8_t m_victimState = 0;
    std::uint32_t m_spellId = 0, m_blocked = 0;
    bool m_debug = false;
};

} // namespace ow::test
