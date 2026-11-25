#include "loot_run.hpp"

#include "ow/client/interact.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/unit.hpp"

#include <cmath>
#include <format>
#include <limits>
#include <print>

namespace owbot {

namespace uf = ow::net::uf;
using ow::object::Object;

namespace {

constexpr int kBackpackSlots = 16;
constexpr float kPickRadius = 250.0f;

float distance(const Object& a, const Object& b) {
    const auto& p = a.position();
    const auto& q = b.position();
    return std::hypot(p.x - q.x, p.y - q.y, p.z - q.z);
}

} // namespace

void LootRun::giveUp(ow::client::Session& s, const char* why) {
    std::println("loot: {:#x}: {}", m_target, why);
    s.closeLoot();
    m_target = 0;
    next(--m_attemptsLeft > 0 ? Step::Pick : Step::Done);
}

void LootRun::pick(ow::client::Session& s, const Object& self) {
    const Object* best = nullptr;
    float bestDistance = std::numeric_limits<float>::max();
    s.objects().forEach([&](const Object& o) {
        if (o.type() != ow::net::ObjectTypeId::Unit || m_tried.contains(o.guid())) {
            return;
        }
        if (ow::object::isDead(o) || o.u32(uf::UNIT_NPC_FLAGS) != 0) {
            return;
        }
        if (const float d = distance(self, o); d < kPickRadius && d < bestDistance) {
            best = &o;
            bestDistance = d;
        }
    });
    if (best == nullptr) {
        std::println("loot: no creature left within {} yards", kPickRadius);
        next(Step::Done);
        return;
    }
    m_target = best->guid();
    m_tried.insert(m_target);
    std::println("loot: killing {:#x} (entry {}, {:.1f} yd)", m_target, best->u32(uf::OBJECT_FIELD_ENTRY),
                 bestDistance);
    s.setSelection(m_target);
    s.say(".damage 100000"); // DealDamage credits us, so the corpse has loot (`.die` does not)
    next(Step::WaitDead);
}

void LootRun::take(ow::client::Session& s, const Object& self) {
    const auto& open = s.lootWindow();
    if (!open) {
        giveUp(s, "the loot window closed");
        return;
    }
    const auto& window = *open;
    m_before.clear();
    for (int i = 0; i < kBackpackSlots; ++i) {
        const std::uint64_t item = self.u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_PACK_SLOT_1 + 2 * i));
        if (const Object* o = (item != 0) ? s.objects().find(item) : nullptr) {
            m_before[item] = o->u32(uf::ITEM_FIELD_STACK_COUNT);
        }
    }
    if (window.money != 0) {
        s.lootMoney();
    }
    m_wantedEntry = 0;
    for (const auto& row : window.slots) {
        if (row && s.lootItem(row->slot) && m_wantedEntry == 0) {
            m_wantedEntry = row->itemId;
        }
    }
    if (m_wantedEntry == 0) {
        {
            giveUp(s, "no item we may take");
        }
        return;
    }
    next(Step::WaitBag);
}

void LootRun::waitBag(ow::client::Session& s, const Object& self) {
    for (int i = 0; i < kBackpackSlots; ++i) {
        const std::uint64_t item = self.u64(static_cast<std::uint16_t>(uf::PLAYER_FIELD_PACK_SLOT_1 + 2 * i));
        const Object* o = (item != 0) ? s.objects().find(item) : nullptr;
        if (o == nullptr || o->u32(uf::OBJECT_FIELD_ENTRY) != m_wantedEntry) {
            continue;
        }
        // A new item, or more in a stack we already had: what we looted, not what we carried.
        if (const auto old = m_before.find(item);
            old == m_before.end() || old->second != o->u32(uf::ITEM_FIELD_STACK_COUNT)) {
            std::println("loot: PASS: item {} is in backpack slot {} (item guid {:#x})", m_wantedEntry, i, item);
            m_passed = true;
            s.closeLoot();
            next(Step::Done);
            return;
        }
    }
    if (waited(5.0)) {
        std::println("loot: FAIL: item {} never reached the backpack fields", m_wantedEntry);
        s.closeLoot();
        next(Step::Done);
    }
}

bool LootRun::update(ow::client::Session& s) {
    const auto& objects = s.objects();
    const Object* self = objects.find(objects.activePlayer());
    if (self == nullptr) {
        return m_step != Step::Done;
    }
    // No app here to move us: a teleport the session acknowledged is where we are now.
    if (auto teleport = s.takeTeleport()) {
        m_teleportedTo = teleport->position;
    }
    switch (m_step) {
    case Step::Settle:
        if (waited(3.0)) {
            next(Step::Pick);
        }
        break;
    case Step::Pick: pick(s, *self); break;
    case Step::WaitDead:
    case Step::Teleport:
    case Step::Open:
        if (const Object* target = objects.find(m_target)) {
            onTarget(s, *self, *target);
        } else {
            giveUp(s, "gone");
        }
        break;
    case Step::Take: take(s, *self); break;
    case Step::WaitBag: waitBag(s, *self); break;
    case Step::Done: return false;
    }
    return true;
}

void LootRun::arrive(ow::client::Session& s, const Object& self, const Object& target) {
    bool near = false;
    if (m_teleportedTo) {
        const auto& p = target.position();
        const auto& q = *m_teleportedTo;
        near = std::hypot(q.x - p.x, q.y - p.y, q.z - p.z) <= ow::client::lootRange(self, target);
    }
    if (!near) {
        if (waited(5.0)) {
            giveUp(s, "the teleport did not bring us within loot range");
        }
        return;
    }
    if (!waited(1.0)) {
        return; // let the server see the teleport ack first
    }
    const auto what = ow::client::unitInteraction(self, target, false, 0, s.isGroupMember(target));
    if (what != ow::client::Interaction::Loot || !s.interact(m_target, what)) {
        giveUp(s, "right-click would not loot it");
        return;
    }
    next(Step::Open);
}

void LootRun::onTarget(ow::client::Session& s, const Object& self, const Object& target) {
    switch (m_step) {
    case Step::WaitDead:
        if (ow::object::isDead(target) &&
            (target.u32(uf::UNIT_DYNAMIC_FLAGS) & ow::client::kDynamicFlagLootable) != 0) {
            const auto& p = target.position();
            s.say(std::format(".go xyz {:.2f} {:.2f} {:.2f}", p.x, p.y, p.z));
            m_teleportedTo.reset();
            next(Step::Teleport);
        } else if (waited(5.0)) {
            giveUp(s, ow::object::isDead(target) ? "dead, but not lootable" : "still alive");
        }
        break;
    case Step::Teleport: arrive(s, self, target); break;
    case Step::Open:
        if (const auto& window = s.lootWindow()) {
            std::println("loot: window for {:#x}: {} copper", window->guid, window->money);
            for (const auto& row : window->slots) {
                if (row) {
                    std::println("  slot {}: item {} x{} (slot type {})", row->slot, row->itemId, row->count,
                                 row->slotType);
                }
            }
            next(Step::Take);
        } else if (waited(4.0)) {
            giveUp(s, "no loot window");
        }
        break;
    default: break;
    }
}

} // namespace owbot
