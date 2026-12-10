#include "ow/app/spell_bar.hpp"

#include "ow/app/companions.hpp"
#include "ow/app/icons.hpp"
#include "ow/app/macro.hpp"
#include "ow/app/palette.hpp"
#include "ow/client/session.hpp"
#include "ow/core/format.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/net/spell.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/net/update_object.hpp"
#include "ow/object/item.hpp"
#include "ow/object/skills.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/world/player.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <initializer_list>
#include <iterator>
#include <ranges>

namespace ow::app {

namespace {

using glm::vec4;
using palette::kBorder;
using palette::kText;

constexpr vec4 kSlot{0.04f, 0.05f, 0.08f, 0.78f};
constexpr vec4 kSlotEmpty{0.04f, 0.05f, 0.08f, 0.35f};
constexpr vec4 kCooldownShade{0.0f, 0.0f, 0.0f, 0.65f};
constexpr vec4 kKeyText{0.75f, 0.75f, 0.75f, 1.0f};
constexpr vec4 kBarBack{0.0f, 0.0f, 0.0f, 0.6f};
// CastingBarFrame's colours: casting, done, failed (CastingBarFrame.lua's SetStatusBarColor calls).
constexpr vec4 kCasting{1.0f, 0.7f, 0.0f, 1.0f};
constexpr vec4 kCastDone{0.0f, 1.0f, 0.0f, 1.0f};
constexpr vec4 kCastFailed{1.0f, 0.0f, 0.0f, 1.0f};
constexpr vec4 kError{1.0f, 0.1f, 0.1f, 1.0f};
constexpr vec4 kHarmful{1.0f, 0.45f, 0.4f, 1.0f};
// ActionButton_UpdateUsable's icon colours, and the hotkey's when out of range (ActionButton_OnUpdate).
constexpr vec4 kUsable{1.0f, 1.0f, 1.0f, 1.0f};
constexpr vec4 kNoPower{0.5f, 0.5f, 1.0f, 1.0f};
constexpr vec4 kUnusable{0.4f, 0.4f, 0.4f, 1.0f};
constexpr vec4 kOutOfRange{1.0f, 0.1f, 0.1f, 1.0f};

vec4 slotTint(const std::optional<std::uint8_t>& unusable) {
    if (!unusable) {
        return kUsable;
    }
    if (*unusable == net::cast_result::NoPower) {
        return kNoPower;
    }
    return kUnusable;
}

constexpr float kSlotSize = 40.0f, kSlotGap = 4.0f, kMargin = 16.0f;
constexpr float kPetSlotSize = 30.0f; // PetActionButton is smaller than an ActionButton
// The pet commands' and modes' icons, by id (PET_<name>_TEXTURE in GlobalStrings.lua; the names are the
// client's tables at 0x00A1A8C0 and "PASSIVE" + 0x20 * id, which GetPetActionInfo formats).
constexpr std::array<std::string_view, 4> kPetCommandIcons{
    "Interface\\Icons\\Spell_Nature_TimeStop",
    "Interface\\Icons\\Ability_Tracking",
    "Interface\\Icons\\Ability_GhoulFrenzy",
    "Interface\\Icons\\Spell_Shadow_Teleport",
}; // stay, follow, attack, dismiss
constexpr std::array<std::string_view, 3> kPetModeIcons{
    "Interface\\Icons\\Ability_Seal",
    "Interface\\Icons\\Ability_Defend",
    "Interface\\Icons\\Ability_Racial_BloodRage",
}; // passive, defensive, aggressive
constexpr float kCastW = 240.0f, kCastH = 18.0f;
constexpr std::uint32_t kEndingMs = 1000; // the done/failed bar holds, then fades (CastingBarFrame)
constexpr std::uint32_t kErrorMs = 3000;  // UIErrorsFrame's hold + fade
constexpr std::size_t kMaxErrors = 3;
// BuffFrame/TargetFrame: auras as icons with the time left under them; ours 8 to a row, as the client's.
constexpr float kAuraSize = 26.0f, kAuraGap = 3.0f, kAuraTextScale = 0.6f;
constexpr std::size_t kMaxAuras = 16, kOwnAurasPerRow = 8;
// A refusal this soon after our request answers it, so the GCD we started for it is taken back.
constexpr std::uint32_t kRefusalWindowMs = 5000;

void shadowed(ui::Draw2d& draw, const ui::Font& font, float x, float y, std::string_view text, vec4 color,
              float scale = 1.0f) {
    draw.text(font, x + 1, y + 1, text, {0, 0, 0, color.a}, scale);
    draw.text(font, x, y, text, color, scale);
}

// What fits in a slot: the name, or its initials ("Arcane Intellect" -> "AI"), or as much of it as fits.
std::string slotLabel(const ui::Font& font, std::string_view name, float width, float scale) {
    if (font.width(name, scale) <= width) {
        return std::string(name);
    }
    std::string initials;
    bool start = true;
    for (const char c : name) {
        if (c == ' ') {
            start = true;
        } else if (start) {
            initials += c;
            start = false;
        }
    }
    if (initials.size() > 1) {
        return initials;
    }
    std::string cut(name);
    while (!cut.empty() && font.width(cut, scale) > width) {
        cut.pop_back();
    }
    return cut;
}

// A time left as the client shows it, written into `buf` (no allocation): "2m", "14", "3.5".
using SecondsBuffer = core::FormatBuffer<16>;
std::string_view seconds(std::uint32_t ms, SecondsBuffer& buf) {
    if (ms >= 60'000) {
        return core::formatTo(buf, "{}m", (ms + 59'999) / 60'000);
    }
    if (ms >= 10'000) {
        return core::formatTo(buf, "{}", (ms + 999) / 1000);
    }
    return core::formatTo(buf, "{:.1f}", ms / 1000.0);
}

// The spell's name, or nothing for one Spell.dbc does not have (a view: draw() must not copy it).
std::string_view nameOf(const SpellInfo* info) {
    return (info != nullptr) ? std::string_view(info->name) : std::string_view{};
}

std::optional<std::size_t> slotOfKey(std::uint32_t key) {
    if (key >= SDLK_1 && key <= SDLK_9) {
        return key - SDLK_1;
    }
    if (key == SDLK_0) {
        return 9;
    }
    if (key == SDLK_MINUS) {
        return 10;
    }
    if (key == SDLK_EQUALS) {
        return 11;
    }
    return std::nullopt;
}

// The NOT_READY case of 0x00807F10: 0x00807DA0 looks for an entry still waiting on its event, matched by
// (spell, item, recovery) or by (category, category recovery); ITEM_NOT_READY has no such branch.
void clearWaitingCooldown(client::Session& session, const client::SpellEvent& e, const SpellInfo* info) {
    std::uint32_t item = 0;
    std::uint32_t category = info != nullptr ? info->category : 0;
    if (e.casterItem == e.caster) {
        session.clearEventCooldown(e.spellId, item, category);
        return;
    }
    if (const auto* object = session.objects().find(e.casterItem); object != nullptr) {
        item = object->u32(net::uf::OBJECT_FIELD_ENTRY);
    }
    if (const auto* stats = item != 0 ? session.cachedItemStats(item) : nullptr; stats != nullptr) {
        for (const auto& s : stats->spells) {
            if (s.id == e.spellId && static_cast<std::int32_t>(s.category) > 0) {
                category = s.category;
            }
        }
    }
    session.clearEventCooldown(e.spellId, item, category);
}

} // namespace

namespace {

// 0x0080C790's choice of hand for one ENCHANT_ITEM_TEMPORARY effect of enchantment `mine` (heldItemTarget): the only
// hand; the main hand without a temporary enchantment, else the off hand without one; of two hands with `mine` the one
// with less time left (the main hand on a tie); else the hand with `mine`; nullptr when neither has it.
const object::Object* chooseHand(const object::Object* main, const object::Object* off, std::uint32_t mine) {
    constexpr auto kTempEnchant = net::uf::ITEM_FIELD_ENCHANTMENT_2_1; // slot 1: id, duration, charges
    if (main == nullptr || off == nullptr) {
        return main != nullptr ? main : off;
    }
    const std::uint32_t onMain = main->u32(kTempEnchant);
    const std::uint32_t onOff = off->u32(kTempEnchant);
    if (onMain == 0 || (onOff != 0 && onOff != mine && onMain == mine)) {
        return main;
    }
    if (onOff == 0 || onMain != mine) {
        return onOff == 0 || onOff == mine ? off : nullptr;
    }
    if (onOff != mine) {
        return main;
    }
    const auto left = [](const object::Object& item) {
        return static_cast<std::int32_t>(item.u32(static_cast<std::uint16_t>(kTempEnchant + 1)));
    };
    return left(*main) > left(*off) ? off : main;
}

// A cast error's %s and %d filled in order (orig: Spell_C_CancelCast's VsnprintfBuf for MIN_SKILL and
// NEED_MORE_ITEMS, 0x00808200).
std::string withArguments(std::string text, std::initializer_list<std::string> args) {
    std::size_t from = 0;
    for (const auto& arg : args) {
        const auto at = text.find_first_of('%', from);
        if (at == std::string::npos || at + 1 >= text.size()) {
            break;
        }
        text.replace(at, 2, arg);
        from = at + arg.size();
    }
    return text;
}

template <typename Schema> const db::DbcStore<Schema>* optionalTable(const db::Database& db) {
    const auto table = db.table<Schema>();
    if (table) {
        return &table->get();
    }
    log::warn("spellbar: {}", table.error());
    return nullptr;
}

} // namespace

SpellBar::SpellBar(const db::Database& db, const vfs::FileSystem& fs)
    : m_book(db, fs), m_forms(optionalTable<db::schema::SpellShapeshiftForm>(db)),
      m_items(optionalTable<db::schema::Item>(db)), m_enchantments(optionalTable<db::schema::SpellItemEnchantment>(db)),
      m_skillLines(optionalTable<db::schema::SkillLine>(db)), m_subClasses(optionalTable<db::schema::ItemSubClass>(db)),
      m_subClassMasks(optionalTable<db::schema::ItemSubClassMask>(db)),
      m_classes(optionalTable<db::schema::ChrClasses>(db)), m_vehicles(optionalTable<db::schema::Vehicle>(db)),
      m_itemDisplays(optionalTable<db::schema::ItemDisplayInfo>(db)) {}

bool SpellBar::key(std::uint32_t keycode, bool shift, bool ctrl) {
    if (ctrl) {
        if (const auto slot = slotOfKey(keycode); slot && *slot < net::kPetActionSlots) {
            m_petPressed = slot; // CastPetAction(id), which the client runs on the key's release
            return true;
        }
        return false;
    }
    if (shift) {
        if (keycode >= SDLK_1 && keycode <= SDLK_6) {
            m_page = static_cast<int>(keycode - SDLK_1) + 1; // ChangeActionBarPage(n)
            return true;
        }
        if (keycode == SDLK_UP || keycode == SDLK_DOWN) {
            stepPage(keycode == SDLK_UP ? -1 : 1);
            return true;
        }
        return false;
    }
    const auto slot = slotOfKey(keycode);
    if (!slot) {
        return false;
    }
    m_pressed = slotOf(*slot);
    m_faceTarget = false;
    return true;
}

bool SpellBar::cancel(client::Session& session) {
    if (session.spells().castOf(session.playerGuid()) == nullptr) {
        // orig: Script_SpellStopCasting 0x00809EA0: with no cast to stop, the shooting stops.
        if (session.autoRepeat() == 0) {
            return false;
        }
        session.stopAutoRepeat(true);
        return true;
    }
    session.cancelCast();
    return true;
}

void SpellBar::error(std::string text, std::uint32_t now) {
    log::debug("spellbar: {}", text);
    if (m_errorSink) {
        m_errorSink(std::move(text));
        return;
    }
    m_errors.push_back({.text = std::move(text), .at = now});
    if (m_errors.size() > kMaxErrors) {
        m_errors.erase(m_errors.begin());
    }
}

namespace {

// Who a cast goes to: the target when it is one the spell takes; a helpful spell goes to ourselves
// otherwise (the client's autoSelfCast), and with no target at all, so does one that takes anyone.
const CastTarget* castTargetFor(const SpellInfo& info, const std::optional<CastTarget>& other, const CastTarget& mine) {
    switch (info.target) {
    case SpellTarget::None: return nullptr;
    case SpellTarget::Enemy: return other && targetFits(info, *other) ? &*other : nullptr;
    case SpellTarget::Friend: return other && other->friendly && targetFits(info, *other) ? &*other : &mine;
    case SpellTarget::Any:
        if (!other) {
            return &mine;
        }
        return targetFits(info, *other) ? &*other : nullptr;
    }
    return nullptr;
}

// The cooldowns cooldown() weighs: `end`, the ms until one is over, decides; `left` and `whole` are what is reported.
struct LongestCooldown {
    std::uint32_t now = 0;
    std::uint32_t end = 0, left = 0, whole = 0;
    void report(std::uint32_t until, std::uint32_t shownLeft, std::uint32_t shownWhole) {
        if (until > end) {
            end = until;
            left = shownLeft;
            whole = shownWhole;
        }
    }
    void consider(std::uint32_t start, std::uint32_t duration) {
        const auto gone = now - start;
        if (gone < duration) {
            report(duration - gone, duration - gone, duration);
        }
    }
};

// The category's: every spell of it waits out the CategoryRecoveryTime of the one that was cast.
// orig: the cooldown list walk 0x00807980 (an entry carries its spell's category and that time).
void considerCategory(LongestCooldown& longest, const client::Session& session, const Spellbook& book,
                      const SpellInfo& info, std::uint32_t spellId, const UnitState& me) {
    for (const auto& [other, c] : session.spells().cooldowns()) {
        if (other == spellId) {
            continue;
        }
        const auto* o = book.find(other);
        if (o != nullptr && o->category == info.category && o->categoryRecovery != 0) {
            longest.consider(c.start, categoryRecovery(*o, me));
        }
    }
}

// The ones we started (orig: the same walk, 0x00807980): the spell's own by spell and item; the category's by
// the category (an item's own when it gives one for this spell) or a SpellCategory with flag 2. One waiting for
// its event counts from now + 1 and reports a duration of 1.
void considerStarted(LongestCooldown& longest, const client::Session& session, const Spellbook& book,
                     const SpellInfo* info, std::uint32_t spellId, std::uint32_t item) {
    std::uint32_t category = info != nullptr ? info->category : 0;
    if (const auto* stats = item != 0 ? session.cachedItemStats(item) : nullptr) {
        for (const auto& s : stats->spells) {
            if (s.id == spellId && static_cast<std::int32_t>(s.category) > 0) {
                category = s.category;
            }
        }
    }
    constexpr std::uint32_t kCategoryMatchesAll = 2;
    const std::uint32_t now = longest.now;
    for (const auto& [other, c] : session.spells().startedCooldowns()) {
        const auto start = c.onEvent ? now + 1 : c.start;
        const auto at = [&](std::uint32_t duration) {
            const auto gone = now - start;
            if (static_cast<std::int32_t>(gone) < 0) { // waiting for the event
                longest.report(duration + 1, 1, 1);
            } else if (gone < duration) {
                longest.report(duration - gone, duration - gone, duration);
            }
        };
        if (other == spellId && c.item == item && (c.recovery != 0 || c.onEvent)) {
            at(c.recovery);
        }
        if (c.categoryRecovery != 0 && c.category != 0 &&
            (c.category == category || (book.categoryFlags(c.category) & kCategoryMatchesAll) != 0)) {
            at(c.categoryRecovery);
        }
    }
}

// The pet's list is walked the same way (0x00809000 -> 0x00807980), but only its own entries and its own GCD are
// visible. An entry waiting on an event also clears the "ready" flag the Lua API returns.
void considerPetCategory(LongestCooldown& longest, const client::Session& session, const Spellbook& book,
                         const SpellInfo& info, std::uint32_t spellId, const UnitState& me) {
    for (const auto& [other, c] : session.spells().petCooldowns()) {
        if (other == spellId) {
            continue;
        }
        const auto* o = book.find(other);
        if (o != nullptr && o->category == info.category && o->categoryRecovery != 0) {
            longest.consider(c.start, categoryRecovery(*o, me));
        }
    }
}

void considerPetStarted(LongestCooldown& longest, bool& enabled, const client::Session& session, const Spellbook& book,
                        const SpellInfo* info, std::uint32_t spellId) {
    const std::uint32_t category = info != nullptr ? info->category : 0;
    constexpr std::uint32_t kCategoryMatchesAll = 2;
    const std::uint32_t now = longest.now;
    for (const auto& [other, c] : session.spells().petStartedCooldowns()) {
        const auto start = c.onEvent ? now + 1 : c.start;
        const auto at = [&](std::uint32_t duration) {
            const auto gone = now - start;
            if (static_cast<std::int32_t>(gone) < 0) { // waiting for the event
                longest.report(duration + 1, 1, 1);
            } else if (gone < duration) {
                longest.report(duration - gone, duration - gone, duration);
            }
        };
        const bool own = other == spellId && c.item == 0 && (c.recovery != 0 || c.onEvent);
        const bool shared = c.categoryRecovery != 0 && c.category != 0 &&
                            (c.category == category || (book.categoryFlags(c.category) & kCategoryMatchesAll) != 0);
        if (c.onEvent && (own || shared)) {
            enabled = false;
        }
        if (own) {
            at(c.recovery);
        }
        if (shared) {
            at(c.categoryRecovery);
        }
    }
}

} // namespace

std::pair<std::uint32_t, std::uint32_t> SpellBar::cooldown(const client::Session& session, std::uint32_t spellId,
                                                           std::uint32_t now, std::uint32_t item) const {
    LongestCooldown longest{.now = now};
    const auto* info = m_book.find(spellId);
    const UnitState me = modifierCaster(session);
    if (const auto* c = session.spells().cooldownOf(spellId)) {
        // 0 is "the spell's own": the longer of its recovery and its category's, each with the cooldown modifiers.
        std::uint32_t duration = c->duration;
        if (duration == 0 && info != nullptr) {
            duration = std::max(recovery(*info, me), categoryRecovery(*info, me));
        }
        longest.consider(c->start, duration);
    }
    if ((info != nullptr) && info->category != 0) {
        considerCategory(longest, session, m_book, *info, spellId, me);
    }
    if (!session.spells().startedCooldowns().empty()) {
        considerStarted(longest, session, m_book, info, spellId, item);
    }
    if ((info != nullptr) && info->gcd != 0) {
        if (const auto it = m_gcd.find(info->gcdCategory); it != m_gcd.end()) {
            longest.consider(it->second.start, it->second.duration);
        }
    }
    return {longest.left, longest.whole};
}

// orig: Spell_C_HandleSpellGo @ 0x0080E1B0, for our own cast (0x0080F86D..0x0080FC2F). Without an item (its guid is
// the caster's): the recovery with op 11 and the category's through 0x007FEF60. Through an item (0x0080FA4A): only
// when the item's use spell is this one, with the item's ItemStats cooldown, category cooldown and category for its
// first on-use spell (0x00706C50), each falling back to the spell's raw value when negative (the category when
// below 1). The client takes an on-use enchantment's spell first (0x00706EC0); we do not read enchantments yet. An
// item not in the cache yet waits for it there (0x0080E060); we skip the cooldown. Nothing is kept when all three
// are 0.
void SpellBar::startCooldown(client::Session& session, const SpellInfo& info, const client::SpellEvent& go) {
    client::StartedCooldown c{.start = go.at};
    // orig: 0x00801220: an item's spell category with flag 4, else Attributes 0x02000000.
    constexpr std::uint32_t kCategoryOnEvent = 4;
    c.onEvent = (info.attributes[0] & kAttr0CooldownOnEvent) != 0;
    if (go.casterItem != go.caster) {
        const auto* object = session.objects().find(go.casterItem);
        c.item = object != nullptr ? object->u32(net::uf::OBJECT_FIELD_ENTRY) : 0;
        if (c.item == 0) {
            return;
        }
        const auto* stats = session.itemStats(c.item);
        if (stats == nullptr) {
            log::debug("spellbar: item {} is not in the item cache: no cooldown for spell {}", c.item, info.id);
            return;
        }
        if (useSpell(*stats, object, m_enchantments) != info.id) {
            return;
        }
        const auto* const use =
            std::ranges::find_if(stats->spells, [](const auto& s) { return s.id != 0 && s.trigger == 0; });
        if (use == stats->spells.end()) {
            return;
        }
        if ((m_book.categoryFlags(use->category) & kCategoryOnEvent) != 0) {
            c.onEvent = true;
        }
        c.recovery = use->cooldown < 0 ? info.recovery : static_cast<std::uint32_t>(use->cooldown);
        c.category = static_cast<std::int32_t>(use->category) < 1 ? info.category : use->category;
        c.categoryRecovery =
            use->categoryCooldown < 0 ? info.categoryRecovery : static_cast<std::uint32_t>(use->categoryCooldown);
    } else {
        const UnitState me = modifierCaster(session);
        c.recovery = recovery(info, me);
        c.category = info.category;
        c.categoryRecovery = categoryRecovery(info, me);
    }
    if (c.recovery == 0 && c.categoryRecovery == 0 && !c.onEvent) {
        return;
    }
    log::debug("spellbar: {} cooldown {} ms, category {} {} ms{}", info.name, c.recovery, c.category,
               c.categoryRecovery, c.onEvent ? ", from its event" : "");
    session.startCooldown(info.id, c);
}

// orig: the owner check at 0x0080FC4C sends the cooldown of a spell cast by our minion to the pet's list with
// 0x00805B10's flag 1. Except for that list, this is the same entry as startCooldown's spell branch.
void SpellBar::startPetCooldown(client::Session& session, const SpellInfo& info, const client::SpellEvent& go) {
    client::StartedCooldown c{.start = go.at};
    c.onEvent = (info.attributes[0] & kAttr0CooldownOnEvent) != 0;
    const UnitState me = modifierCaster(session);
    c.recovery = recovery(info, me);
    c.category = info.category;
    c.categoryRecovery = categoryRecovery(info, me);
    if (c.recovery == 0 && c.categoryRecovery == 0 && !c.onEvent) {
        return;
    }
    log::debug("spellbar: pet's {} cooldown {} ms, category {} {} ms{}", info.name, c.recovery, c.category,
               c.categoryRecovery, c.onEvent ? ", from its event" : "");
    session.startPetCooldown(info.id, c);
}

std::pair<std::uint32_t, std::uint32_t> SpellBar::cooldownWindow(const client::Session& session, std::uint32_t spellId,
                                                                 std::uint32_t item) const {
    const std::uint32_t now = session.now();
    const auto [left, whole] = cooldown(session, spellId, now, item);
    if (left == 0) {
        return {0, 0};
    }
    return {now - (whole - left), whole};
}

// orig: the GCD part of FUN_00805D70 @ 0x00805D70 (and 0x00805E00). An ordinary casting-speed modifier scales the
// modified 1500 ms of the global cooldown, rounded with the 0.5 float at 0x00AF523C and clamped to 1000..1500.
// Melee/ranged damage-class spells and abilities (the ability or ranged bits) keep the unscaled value.
std::uint32_t SpellBar::petGlobalCooldown(const client::Session& session, const SpellInfo& info, const UnitState& me) {
    const std::uint32_t base = globalCooldown(info, me);
    constexpr std::uint32_t kGcdCategory = 0x85;
    constexpr std::uint32_t kGcdMs = 1500;
    if (info.gcdCategory != kGcdCategory || info.gcd != kGcdMs || info.dmgClass == 2 || info.dmgClass == 3 ||
        (info.attributes[0] & kAttr0AbilityOrRanged) != 0) {
        return base;
    }
    float speed = 1.0f;
    if (const auto* pet = session.objects().find(session.spells().petGuid())) {
        if (const float field = pet->f32(net::uf::UNIT_MOD_CAST_SPEED); field > 0.0f) {
            speed = field;
        }
    }
    const auto scaled = static_cast<std::int64_t>(std::nearbyint(static_cast<float>(base) * speed - 0.5f));
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(scaled, 1000, kGcdMs));
}

std::tuple<std::uint32_t, std::uint32_t, bool> SpellBar::petCooldown(const client::Session& session,
                                                                     std::uint32_t spellId, std::uint32_t now) const {
    LongestCooldown longest{.now = now};
    bool enabled = true;
    const auto* info = m_book.find(spellId);
    const UnitState me = modifierCaster(session);
    if (const auto* c = session.spells().petCooldownOf(spellId)) {
        std::uint32_t duration = c->duration;
        if (duration == 0 && info != nullptr) {
            duration = std::max(recovery(*info, me), categoryRecovery(*info, me));
        }
        longest.consider(c->start, duration);
    }
    if (info != nullptr && info->category != 0) {
        considerPetCategory(longest, session, m_book, *info, spellId, me);
    }
    if (!session.spells().petStartedCooldowns().empty()) {
        considerPetStarted(longest, enabled, session, m_book, info, spellId);
    }
    if (info != nullptr && info->gcd != 0) {
        if (const auto it = m_petGcd.find(info->gcdCategory); it != m_petGcd.end()) {
            longest.consider(it->second.start, it->second.duration);
        }
    }
    return {longest.left, longest.whole, enabled};
}

std::tuple<std::uint32_t, std::uint32_t, bool> SpellBar::petCooldownWindow(const client::Session& session,
                                                                           std::uint32_t spellId) const {
    const std::uint32_t now = session.now();
    const auto [left, whole, enabled] = petCooldown(session, spellId, now);
    if (left == 0) {
        return {0, 0, true};
    }
    return {now - (whole - left), whole, enabled};
}

const ui::SpellBook& SpellBar::spellBook(const client::Session& session) const {
    const auto& known = session.spells().known();
    if (!m_spellBookBuilt || known != m_spellBookKnown) {
        const auto* me = session.objects().find(session.playerGuid());
        const auto race = me != nullptr ? me->byte(net::uf::UNIT_FIELD_BYTES_0, 0) : std::uint8_t{0};
        const auto cls = me != nullptr ? me->byte(net::uf::UNIT_FIELD_BYTES_0, 1) : std::uint8_t{0};
        m_spellBook = m_book.book(known, race, cls);
        m_spellBookKnown = known;
        m_spellBookBuilt = me != nullptr; // built again once the player's race and class are known
    }
    return m_spellBook;
}

// orig: 0x00808200's cases. 0x1D..0x1F name the item kind: ItemSubClassMask.dbc's row for exactly that class and
// mask, else the first ItemSubClass.dbc row of the class whose subclass bit is in the mask (0x007FEA30; its
// DisplayName). 0x64/0x83 name the item from the item cache; while it is not cached the client asks for it and says
// the message when the answer comes (0x007FEA80), we say the reagent's generic text. 0x82 names the TotemCategory.
std::string SpellBar::itemRefusal(const ItemRefusal& r, client::Session& session) const {
    namespace cr = net::cast_result;
    const auto withName = [&](std::string_view name) {
        return Spellbook::withArgument(m_book.castError(r.result), name);
    };
    if (r.result == cr::Reagents || r.result == cr::Totems) {
        if (const auto* item = session.itemStats(r.arg1)) {
            return withName(item->name);
        }
        return r.result == cr::Reagents ? m_book.text("ERR_SPELL_FAILED_REAGENTS_GENERIC") : withName({});
    }
    if (r.result == cr::TotemCategory) {
        return withName(m_book.toolCategoryName(r.arg1));
    }
    if (r.result != cr::EquippedItemClass && r.result != cr::EquippedItemClassMainHand &&
        r.result != cr::EquippedItemClassOffHand) {
        return withName({});
    }
    using M = db::schema::ItemSubClassMask;
    using C = db::schema::ItemSubClass;
    if (m_subClassMasks != nullptr) {
        for (const auto row : *m_subClassMasks) {
            if (row.getUInt32(M::kClass) == r.arg1 && row.getUInt32(M::kMask) == r.arg2) {
                return withName(row.getLocString(M::kName));
            }
        }
    }
    if (m_subClasses != nullptr) {
        for (const auto row : *m_subClasses) {
            const auto bit = row.getUInt32(C::kSubClassId);
            if (row.getUInt32(C::kClassId) == r.arg1 && bit < 32 && (r.arg2 & (1u << bit)) != 0) {
                return withName(row.getLocString(C::kDisplayName));
            }
        }
    }
    return withName({});
}

std::string SpellBar::refusal(std::uint8_t result, const SpellInfo& spell) const {
    namespace cr = net::cast_result;
    if (result == cr::NoPower) {
        return m_book.text(noPowerError(spell.powerType));
    }
    // orig: 0x00807F10 (the game error a refusal shows): what is not ready, by the spell's Category (4 and 9 a
    // potion, 10 and 11 food), else an item or, for NOT_READY, an ability (Attributes 0x10) or a spell.
    if (result == cr::NotReady || result == cr::ItemNotReady) {
        switch (spell.category) {
        case 4:
        case 9: return m_book.text("ERR_POTION_COOLDOWN");
        case 10:
        case 11: return m_book.text("ERR_FOOD_COOLDOWN");
        default: break;
        }
        if (result == cr::ItemNotReady) {
            return m_book.text("ERR_ITEM_COOLDOWN");
        }
        return m_book.text((spell.attributes[0] & kAttr0Ability) != 0 ? "ERR_ABILITY_COOLDOWN" : "ERR_SPELL_COOLDOWN");
    }
    return m_book.castError(result);
}

UnitState SpellBar::self(const client::Session& session, const world::PlayerController* player) {
    const auto* o = session.objects().find(session.playerGuid());
    UnitState u = (o != nullptr) ? unitState(*o) : UnitState{};
    u.dead = session.dead();
    if (player != nullptr) {
        const auto& p = player->position();
        u.position = {p.x, p.y, p.z};
        const auto& m = player->moveState();
        u.moving = m.forward || m.backward || m.strafeLeft || m.strafeRight || m.airborne || m.rising || m.sinking;
        // 0x00716FA0: forward, strafing or falling, faster than twice the walk speed (walking and swimming are not).
        u.runningLeeway = (m.forward || m.strafeLeft || m.strafeRight || m.airborne) && !m.walking && !m.swimming;
    }
    // Ours alone: the class's spell family (ChrClasses.SpellClassSet), the talents' spell modifiers, and our
    // form's SpellShapeshiftForm flags.
    const UnitState mods = modifierCaster(session);
    u.family = mods.family;
    u.modifiers = mods.modifiers;
    u.rangedWeaponDelay = mods.rangedWeaponDelay;
    u.rangedWeaponRange = mods.rangedWeaponRange;
    u.mainHandDelay = mods.mainHandDelay;
    u.runes = &session.spells().runes();
    if (const auto row = u.form != 0 && (m_forms != nullptr) ? m_forms->find(u.form) : std::nullopt) {
        u.formFlags = row->getUInt32(db::schema::SpellShapeshiftForm::kFlags);
    }
    m_selfAuras.clear();
    if (const auto* auras = session.spells().aurasOf(session.playerGuid())) {
        for (const auto& [slot, a] : *auras) {
            m_selfAuras.push_back(a.slot.spellId);
        }
    }
    u.auras = m_selfAuras;
    return u;
}

std::optional<PlaceState> SpellBar::placeState(const client::Session& session, const world::PlayerController* player,
                                               const std::optional<glm::vec3>& place) {
    const auto* info = m_targeting ? m_book.find(*m_targeting) : nullptr;
    if (info == nullptr || !info->wantsLocation()) {
        return std::nullopt;
    }
    return app::placeState(*info, self(session, player), place);
}

std::optional<PlaceCircle> SpellBar::placeCircle(const client::Session& session, const world::PlayerController* player,
                                                 PlaceState state) {
    const auto* info = m_targeting ? m_book.find(*m_targeting) : nullptr;
    if (info == nullptr || !info->wantsLocation()) {
        return std::nullopt;
    }
    return app::placeCircle(*info, self(session, player), state);
}

UnitState SpellBar::modifierCaster(const client::Session& session) const {
    UnitState u;
    const auto* o = session.objects().find(session.playerGuid());
    if (const auto row = o != nullptr && m_classes != nullptr ? m_classes->find(o->byte(net::uf::UNIT_FIELD_BYTES_0, 1))
                                                              : std::nullopt) {
        u.family = row->getUInt32(db::schema::ChrClasses::kSpellClassSet);
    }
    u.modifiers = &session.spells().modifiers();
    u.rangedAttackTime = o != nullptr ? o->u32(net::uf::UNIT_FIELD_RANGEDATTACKTIME) : 0;
    // The worn weapons' delays and RangedModRange, as far as the item cache has them (a cast asks for what is worn:
    // carriedItems).
    const auto worn = [&](std::size_t slot) -> const net::ItemStats* {
        const auto guid = o != nullptr ? inventorySlotGuid(*o, slot) : 0;
        const auto* item = guid != 0 ? session.objects().find(guid) : nullptr;
        return item != nullptr ? session.cachedItemStats(item->u32(net::uf::OBJECT_FIELD_ENTRY)) : nullptr;
    };
    if (const auto* ranged = worn(kRangedSlot)) {
        u.rangedWeaponDelay = ranged->delay;
        u.rangedWeaponRange = ranged->rangedModRange;
    }
    if (const auto* mainHand = worn(kMainHandSlot)) {
        u.mainHandDelay = mainHand->delay;
    }
    return u;
}

std::optional<CastTarget> SpellBar::castTarget(const client::Session& session, const Target& target) {
    const auto* o = target.guid != 0 ? session.objects().find(target.guid) : nullptr;
    if (o == nullptr) {
        return std::nullopt;
    }
    CastTarget t;
    t.unit = unitState(*o);
    const auto at = o->estimate(session.now());
    t.unit.position = {at.position.x, at.position.y, at.position.z};
    t.unit.moving = at.moving;
    t.unit.runningLeeway = at.moving && !at.walking && !at.backward;
    t.canAttack = target.hostile;
    t.friendly = target.friendly;
    m_targetAuras.clear();
    if (const auto* auras = session.spells().aurasOf(target.guid)) {
        for (const auto& [slot, a] : *auras) {
            m_targetAuras.push_back(a.slot.spellId);
        }
    }
    t.unit.auras = m_targetAuras;
    return t;
}

// orig: 0x00802F80 for the player. Nothing while charmed; a summon whose creature is the crit dismisses it
// (CMSG_DISMISS_CRITTER). A spell with an aura effect (0x007FDF20 -> Spell_IsAuraEffectWithoutEffect27 @ 0x0076BE10: 6,
// 35, 65, 119, 128, 129, 143) then cancels one of the player's auras with CMSG_CANCEL_AURA (0x136, u32 spell). While
// mounted the client picks another MOUNTED aura with the same creature when there is one. For a form on the forms bar,
// tainted Lua code is refused (the Script_taintCurrent branch); the local form reset 0x00721CF0 is not modelled - the
// server's aura update clears the form. The vehicle and far-sight branches are not modelled (no companion has those
// effects).
void SpellBar::turnSpellOff(client::Session& session, std::uint32_t spellId, int slot, bool tainted) {
    (void)slot; // the client uses it only for the vehicle branch, which is not modelled
    const SpellInfo* info = m_book.find(spellId);
    const auto* me = session.objects().find(session.playerGuid());
    if (info == nullptr || me == nullptr || me->u64(net::uf::UNIT_FIELD_CHARMEDBY) != 0) {
        return;
    }
    const std::uint64_t critter = me->u64(net::uf::UNIT_FIELD_CRITTER);
    for (std::size_t e = 0; e < info->effect.size(); ++e) {
        if (info->effect[e] == kEffectSpellSummon && info->summonSlot == kSummonSlotCompanion &&
            guidEntry(critter) == static_cast<std::uint32_t>(info->miscValue[e])) {
            session.dismissCritter(critter);
        }
    }
    constexpr std::array<std::uint32_t, 7> kAuraEffects{6, 35, 65, 119, 128, 129, 143};
    if (!std::ranges::any_of(info->effect, [&](std::uint32_t e) { return std::ranges::contains(kAuraEffects, e); })) {
        return;
    }
    std::uint32_t cancel = spellId;
    if (me->u32(net::uf::UNIT_FIELD_MOUNTDISPLAYID) != 0 && std::ranges::contains(info->auraName, kAuraMounted)) {
        if (const auto* auras = session.spells().aurasOf(session.playerGuid())) {
            for (const auto& [auraSlot, aura] : *auras) {
                const SpellInfo* other = m_book.find(aura.slot.spellId);
                if (other != nullptr && std::ranges::contains(other->auraName, kAuraMounted) &&
                    other->miscValue[0] == info->miscValue[0] && other->id != spellId) {
                    cancel = other->id;
                    break;
                }
            }
        }
        if (cancel == spellId) {
            session.dismountLocally(); // orig: 0x00740450(0): the mount's model comes off at once (T-0517)
        }
    }
    const std::uint8_t form = me->byte(net::uf::UNIT_FIELD_BYTES_2, 3);
    if (form != 0 && std::ranges::contains(info->auraName, kAuraModShapeshift) && tainted &&
        std::ranges::contains(spellBook(session).forms, spellId)) {
        return;
    }
    session.cancelAura(cancel);
}

// orig: 0x0053DE60 -> 0x00726CE0: the player's positive aura-36 spell whose misc value is the current form.
void SpellBar::cancelShapeshiftForm(client::Session& session, bool tainted) {
    const auto* me = session.objects().find(session.playerGuid());
    if (me == nullptr) {
        return;
    }
    const std::uint8_t form = me->byte(net::uf::UNIT_FIELD_BYTES_2, 3);
    if (form == 0) {
        return;
    }
    const auto* auras = session.spells().aurasOf(session.playerGuid());
    if (auras == nullptr) {
        return;
    }
    for (const auto& aura : std::views::values(*auras)) {
        if ((aura.slot.flags & net::aura_flag::Positive) == 0) {
            continue;
        }
        const SpellInfo* info = m_book.find(aura.slot.spellId);
        if (info == nullptr) {
            continue;
        }
        for (std::size_t e = 0; e < info->auraName.size(); ++e) {
            if (info->auraName[e] == static_cast<std::uint32_t>(kAuraModShapeshift) &&
                std::cmp_equal(info->miscValue[e], form)) {
                turnSpellOff(session, info->id, -1, tainted); // orig: 0x00726CE0 passes -1
                break;
            }
        }
    }
}

bool SpellBar::castNamed(client::Session& session, world::PlayerController* player, std::string_view name,
                         const Target& target) {
    const auto id = spellByName(name, session.spells().known(), m_book);
    if (!id) {
        log::debug("spellbar: no known spell \"{}\"", name);
        return false;
    }
    cast(session, player, *id, target);
    return true;
}

// orig: Spell_C_CastSpell @ 0x0080CCE0, in its order: dead, a cast in progress, the cooldown, the
// range (when the target is one the spell takes), Spell_C_CheckCast's caster state, then the target.
// Each refusal is the client's own: an error line and no packet (docs/re/spell-rules.md).
void SpellBar::cast(client::Session& session, world::PlayerController* player, std::uint32_t spellId,
                    const Target& target, const std::optional<ItemCast>& item) {
    namespace cr = net::cast_result;
    const auto now = session.now();
    const auto* info = m_book.find(spellId);
    if ((info == nullptr) || info->passive) {
        return; // the client does nothing for a passive one
    }
    // orig: Spell_C_CastSpellById 0x0080DA80: casting a spell that is on turns it off instead. This is how the
    // forms bar and right-clicking a stance button leave a form; a companion's critter or mount goes through
    // the same TurnSpellOff call (0x00802F80).
    const auto* auras = session.spells().aurasOf(session.playerGuid());
    if (companionOn(*info, m_book, session) ||
        (auras != nullptr &&
         app::spellOn(*info, std::views::values(*auras) | std::views::transform(&client::Aura::slot)))) {
        turnSpellOff(session, spellId, -1, false);
        return;
    }
    // orig: Spell_C_CastSpellById 0x0080DA80: casting the auto-repeat spell we are shooting stops it instead.
    if (spellId == session.autoRepeat()) {
        session.stopAutoRepeat(true);
        return;
    }
    const auto me = self(session, player);
    if (me.dead && (info->attributes[0] & kAttr0CastableWhileDead) == 0) {
        castFailed(*info, m_book.castError(cr::CasterDead), now);
        return;
    }
    if (info->attack) {
        m_attackToggle = true;
        return;
    }
    if (refuseBusy(session, *info, item, now)) {
        return;
    }

    const auto other = castTarget(session, target);
    const CastTarget mine{.unit = me, .self = true, .canAttack = false, .friendly = true, .groupMember = true};
    const CastTarget* to = castTargetFor(*info, other, mine);
    if (refuseRange(*info, me, to, now)) {
        return;
    }
    // The client's power check, then its effects: a spell that teaches one we know says so and casts nothing.
    if (hasPower(*info, me) && refuseKnown(session, *info, item, now)) {
        return;
    }
    if (const auto r = checkCast(*info, me)) {
        castFailed(*info, refusal(*r, *info), now);
        return;
    }
    if (refuseItems(session, *info, me, item, now)) {
        return;
    }
    if (info->target != SpellTarget::None && (to == nullptr)) {
        // orig: 0x0080C790: a target that does not fit is BAD_TARGETS, none at all BAD_IMPLICIT_TARGETS ("No target"),
        // both through Spell_C_CancelCast (seen in the original's combat log, T-0523).
        castFailed(*info, m_book.castError(other ? cr::BadTargets : cr::BadImplicitTargets), now);
        return;
    }
    if (castOnHeldItem(session, player, *info, me, item) || waitForTarget(*info, item)) {
        return;
    }

    net::SpellTargets targets;
    if (to != nullptr) {
        targets.mask = net::target_flag::Unit;
        targets.unit = to->self ? session.playerGuid() : target.guid;
    }
    send(session, player, *info, me, targets, item);
}

// orig: 0x0080C790: a HELD_ITEM_ONLY spell cast by a player goes on the wielded weapon that takes it (heldItemTarget).
// True when that settled the cast: sent, or END_BOUND_TRADEABLE asks first.
bool SpellBar::castOnHeldItem(client::Session& session, world::PlayerController* player, const SpellInfo& info,
                              const UnitState& me, const std::optional<ItemCast>& item) {
    if (!info.wantsItem() || (info.attributes[0] & kAttr0HeldItemOnly) == 0) {
        return false;
    }
    const auto held = heldItemTarget(session, info, m_heldConfirmed);
    if (held && *held == 0) {
        return false; // no weapon: the cast waits for a click
    }
    if (held) {
        net::SpellTargets targets;
        targets.mask = net::target_flag::Item;
        targets.item = *held;
        log::debug("spellbar: {} on the wielded item {:#x}", info.name, *held);
        send(session, player, info, me, targets, item);
    }
    return true;
}

// An item spell waits for an item (targetItem): no unit settles its pending mask (0x0080BC80 takes item bits only from
// an item); a HELD_ITEM_ONLY one only when no weapon is wielded (heldItemTarget). A ground spell waits for a place
// (castAt); the cursor shows it (the HUD).
bool SpellBar::waitForTarget(const SpellInfo& info, const std::optional<ItemCast>& item) {
    if (info.wantsItem()) {
        log::debug("spellbar: {} waits for an item", info.name);
    } else if (info.wantsLocation()) {
        log::debug("spellbar: {} waits for a place", info.name);
    } else {
        return false;
    }
    m_targeting = info.id;
    m_targetingItem = item;
    return true;
}

// A cast in progress (SPELL_IN_PROGRESS), then the cooldown (orig: Spell_C_CheckCast @ 0x00739650: NOT_READY, or
// through an item ITEM_NOT_READY, its cooldown 0x008090C0). True: refused.
bool SpellBar::refuseBusy(client::Session& session, const SpellInfo& info, const std::optional<ItemCast>& item,
                          std::uint32_t now) {
    namespace cr = net::cast_result;
    if (session.spells().castOf(session.playerGuid()) != nullptr) {
        castFailed(info, m_book.castError(cr::SpellInProgress), now);
        refusedAutoRepeat(session, info.id, cr::SpellInProgress);
        return true;
    }
    if (cooldown(session, info.id, now, item ? item->entry : 0).first > 0) {
        const std::uint8_t result = item ? cr::ItemNotReady : cr::NotReady;
        castFailed(info, refusal(result, info), now);
        refusedAutoRepeat(session, info.id, result);
        return true;
    }
    return false;
}

bool SpellBar::refuseRange(const SpellInfo& info, const UnitState& me, const CastTarget* to, std::uint32_t now) {
    if (to == nullptr || to->self) {
        return false;
    }
    if (const auto r = checkRange(info, me, *to)) {
        castFailed(info, refusal(*r, info), now);
        return true;
    }
    return false;
}

bool SpellBar::refuseKnown(const client::Session& session, const SpellInfo& info, const std::optional<ItemCast>& item,
                           std::uint32_t now) {
    const auto* self = session.objects().find(session.playerGuid());
    const auto race = self != nullptr ? self->byte(net::uf::UNIT_FIELD_BYTES_0, 0) : std::uint8_t{0};
    const auto cls = self != nullptr ? self->byte(net::uf::UNIT_FIELD_BYTES_0, 1) : std::uint8_t{0};
    const auto known = alreadyKnown(
        info, [&](std::uint32_t id) { return session.spells().knows(id); },
        [&](std::uint32_t id) { return m_book.nextRank(id, race, cls); }, item ? item->learns : 0);
    if (!known) {
        return false;
    }
    const auto* taught = m_book.find(*known);
    const std::string_view name = taught != nullptr ? std::string_view{taught->name} : std::string_view{};
    error(Spellbook::withArgument(m_book.text("ERR_SPELL_ALREADY_KNOWN_S"), name), now);
    return true;
}

bool SpellBar::refuseItems(client::Session& session, const SpellInfo& info, const UnitState& me,
                           const std::optional<ItemCast>& item, std::uint32_t now) {
    const auto stats = [&](std::uint32_t entry) { return session.itemStats(entry); };
    const auto tool = [&](std::uint32_t id) { return m_book.toolCategory(id); };
    constexpr std::uint32_t kItemFlagNoReagentCost = 0x10000000;
    auto items = carriedItems(session.objects(), session.playerGuid(), m_items, stats, tool);
    items.reagentsFree = item && (item->flags & kItemFlagNoReagentCost) != 0;
    if (const auto r = checkItems(info, me, items)) {
        error(itemRefusal(*r, session), now);
        return true;
    }
    return false;
}

// orig: 0x006FCD60's source: the model's $AIM event (the client asks the model's flag 0x8000 first, which we have not
// identified: any $AIM counts), else 0x0071A720 - $CSL, $CSR, $CST, else the unit's position (a passenger's seat,
// 0x007446C0, is not done) - then 0x00720BF0: the visual's missile attachment with its cast offset (y negated), or with
// no attachment but an offset, attachment 38 with it or the unit's position plus the offset turned by the facing.
glm::vec3 SpellBar::missileSource(std::uint32_t unit, const SpellInfo& info, const glm::vec3& position,
                                  float facing) const {
    using Kind = world::UnitPoint::Kind;
    const auto point = [&](Kind kind, std::uint32_t id,
                           glm::vec3 offset = glm::vec3(0.0f)) -> std::optional<glm::vec3> {
        if (m_world == nullptr || unit == 0) {
            return std::nullopt;
        }
        const auto at = m_world->unitPoint(unit, {.kind = kind, .id = id, .offset = offset});
        return at ? std::optional(glm::vec3(*at)) : std::nullopt;
    };
    if (const auto aim = point(Kind::Event, kEventAim)) {
        return *aim;
    }
    glm::vec3 source = position;
    for (const auto id : kCastEvents) {
        if (const auto at = point(Kind::Event, id)) {
            source = *at;
            break;
        }
    }
    const glm::vec3 offset(info.missileCastOffset[0], -info.missileCastOffset[1], info.missileCastOffset[2]);
    if (info.missileAttachment != -1) {
        if (const auto id = missileAttachmentId(info.missileAttachment)) {
            if (const auto at = point(Kind::Attachment, *id, offset)) {
                return *at;
            }
        }
        return source;
    }
    if (offset == glm::vec3(0.0f)) {
        return source;
    }
    constexpr std::uint32_t kOffsetAttachment = 0x26; // 0x00ADAA50
    if (const auto at = point(Kind::Attachment, kOffsetAttachment, offset)) {
        return *at;
    }
    const float c = std::cos(facing);
    const float s = std::sin(facing);
    return position + glm::vec3(c * offset.x - s * offset.y, s * offset.x + c * offset.y, offset.z);
}

// orig: Spell_C_SendCastSpell 0x0080AC90 refuses the trajectory when the active mover is not the caster ("Missile
// trajectory does not have active mover caster", cancelled); then the aim 0x00809F80 refuses 0x69 while the caster's
// trajectory window is open and solves it (0x006FCD60). Not done in the aim: its first pass for an instant spell whose
// visual has a missile and a precast kit with an animation, which plays that kit and sends the cast once it ends
// (DAT_00D3F4E8); we send at once.
std::optional<Trajectory> SpellBar::trajectory(const client::Session& session, const world::PlayerController* player,
                                               const SpellInfo& info, std::uint64_t caster) {
    if (player == nullptr || session.activeMover() != caster) {
        log::warn("spellbar: missile trajectory does not have active mover caster ({})", info.name);
        return std::nullopt;
    }
    // orig: Spell_C_AimTrajectory 0x00809F80 asks FUN_006FBEB0 0x006FBEB0 first: while the caster's trajectory
    // window is open (a trajectory cast sent, its SPELL_START arrived, its cast not ended) a second one is refused
    // 0x69 through Spell_C_CancelCast. docs/re/spell-rules.md "The 0x69 window".
    if (const auto* window = session.spells().trajectoryWindowOf(caster); window != nullptr && window->open()) {
        castFailed(info, m_book.castError(net::cast_result::SpellInProgress), session.now());
        return std::nullopt;
    }
    // The controller stands where the mover is (our player, or the vehicle we drive: followActiveMover).
    const auto& p = player->position();
    const glm::vec3 position(p);
    const float facing = player->orientation();
    const std::uint32_t unit = m_world != nullptr ? m_world->trackedUnit() : 0;
    TrajectoryCaster aim;
    aim.facing = facing;
    aim.source = missileSource(unit, info, position, facing);
    const auto centre = m_world != nullptr && unit != 0 ? m_world->unitCollisionCentre(unit) : std::nullopt;
    aim.base = centre ? glm::vec3(*centre) : position;
    // The $AIM turn (0x006FCD60): the client asks only when the mover is neither swimming nor flying and its loaded
    // model carries the vehicle's local frame (flag 0x8000, set with it by CM2Model_SetLocalTransform 0x0082DD80).
    // Our renderer builds that frame from the facing and the movement's up vector for a loaded model with $AIM; only
    // its rotation is used by the solve (T-0564). No turn on a swimming/flying mover, or without such a model.
    if ((session.moverFlags() & (net::movement_flag::Swimming | net::movement_flag::Flying)) == 0 && unit != 0 &&
        m_world != nullptr) {
        // The up is the movement's (CMovement_SetGroundUpFromCollision 0x0075EE60): the clipped average of the
        // collision polygons in the box of the mover's collision size around its feet; (0, 0, 1) where none survive,
        // and here also where the unit's size or the ground under it is not known.
        glm::vec3 up(0.0f, 0.0f, 1.0f);
        if (const auto extents = m_world->unitCollisionExtents(unit)) {
            up = m_world->groundUpNormal(p, extents->first, extents->second).value_or(up);
        }
        aim.aimTransform = m_world->unitAimMatrix(unit, facing, up);
        aim.aimOrientation = aim.aimTransform.has_value();
        // The client takes the source from the model's $AIM event through this same frame (0x008317E0), not
        // from the yaw-only unitPoint the fallback above uses.
        if (aim.aimOrientation) {
            if (const auto at = m_world->unitAimEventPoint(unit, facing, up)) {
                aim.source = *at;
            }
        }
    }
    // The vehicle kit's Vehicle.dbc row (+0xF5C -> +0xC): its aim angle and power. The angle the vehicle UI turns
    // (+0x7AC, VehicleAimIncrement) and the power (0x00C24958, VehicleAimSetNormPower) are not kept yet (T-0460): both
    // stay where the client starts them, 0 (the original in Antipersonnel Cannon 27894: VehicleAimGetAngle() 0,
    // VehicleAimGetNormPower() 0), the angle then held to the row's limits.
    if (const auto row = m_vehicles != nullptr ? m_vehicles->find(session.vehicleIdOf(caster)) : std::nullopt) {
        constexpr std::size_t kPitchMin = 16;
        constexpr std::size_t kPitchMax = 20;
        aim.vehicleFlags = row->getUInt32(db::schema::Vehicle::kFlags);
        aim.vehiclePitchMin = row->getFloat(kPitchMin);
        aim.vehiclePitchMax = row->getFloat(kPitchMax);
        aim.aimAngle = 0.0f;
        aim.aimPower = 0.0f;
    }
    const auto hit = [&](const glm::vec3& a, const glm::vec3& b) -> std::optional<float> {
        const float length = glm::length(b - a);
        if (m_world == nullptr || length <= 0.0f) {
            return std::nullopt;
        }
        const auto at = m_world->rayHit(glm::dvec3(a), (b - a) / length, length);
        return at ? std::optional(static_cast<float>(glm::length(*at - glm::dvec3(a))) / length) : std::nullopt;
    };
    std::uniform_real_distribution<float> uniform(0.0f, 1.0f);
    const auto random = [&] { return uniform(m_random); };
    return info.missile ? std::optional(solveTrajectory(*info.missile, aim, hit, random)) : std::nullopt;
}

// orig: 0x005D4210's spell case (kinds 1, 8..0x11): with the spell's AttributesEx4 0x20, or the pet being our possessed
// far sight (CGPlayer_C_GetPossessedFarSight: the vehicle we drive, our active mover), Spell_C_CastSpell with the pet
// as the caster, which sends CMSG_PET_CAST_SPELL. Not done before it: an autocast spell that is on turns off
// (Spell_C_IsSpellOn), the refusal when every pet has the spell's forbidden flags (AttributesEx5 bits against the pets'
// +0xD4 flags), and Spell_C_CastSpell's own checks for that caster (cooldown, power, range), which the server makes; a
// ground spell of the pet waits for no place here (logged).
bool SpellBar::castPetSpell(client::Session& session, const world::PlayerController* player, std::size_t slot,
                            const Target& target) {
    const auto& pet = session.pet();
    if (!pet || slot >= pet->actions.size() || !net::isPetSpellAction(pet->actions.at(slot))) {
        return false;
    }
    const auto* info = m_book.find(net::petActionId(pet->actions.at(slot)));
    const bool driven = pet->pet != 0 && pet->pet == session.activeMover() && pet->pet != session.playerGuid();
    if (info == nullptr || (!driven && (info->attributes[4] & kAttr4PetCastByClient) == 0)) {
        return false;
    }
    if (info->wantsLocation()) {
        log::info("spellbar: {} of {:#x} wants a place, which a pet's cast does not take yet", info->name, pet->pet);
        return true;
    }
    net::SpellTargets targets;
    if (info->target != SpellTarget::None && target.guid != 0) {
        targets.mask = net::target_flag::Unit;
        targets.unit = target.guid;
    }
    std::optional<client::Session::CastTrajectory> traj;
    if (info->missile && info->missile->trajectory()) {
        const auto solved = trajectory(session, player, *info, pet->pet);
        if (!solved) {
            return true;
        }
        targets.mask |= net::target_flag::SourceLocation | net::target_flag::DestLocation;
        targets.source = {.x = solved->source.x, .y = solved->source.y, .z = solved->source.z};
        targets.dest = {.x = solved->dest.x, .y = solved->dest.y, .z = solved->dest.z};
        traj = client::Session::CastTrajectory{.pitch = solved->pitch, .speed = solved->speed};
        log::debug("spellbar: {} of {:#x} flies {:.2f} s to ({:.1f}, {:.1f}, {:.1f})", info->name, pet->pet,
                   solved->time, solved->dest.x, solved->dest.y, solved->dest.z);
    }
    session.castSpell(info->id, targets, traj, pet->pet);
    return true;
}

void SpellBar::send(client::Session& session, const world::PlayerController* player, const SpellInfo& info,
                    const UnitState& me, const net::SpellTargets& targets, const std::optional<ItemCast>& item) {
    // Spell_C_SendCastSpell 0x0080AC90: a SpellMissile row of flag 1 sends the trajectory form, solved now; the
    // targets get its source and destination (Targets 0x60, 0x00809F80).
    std::optional<client::Session::CastTrajectory> traj;
    net::SpellTargets sent = targets;
    if (info.missile && info.missile->trajectory()) {
        const auto solved = trajectory(session, player, info, session.playerGuid());
        if (!solved) {
            return;
        }
        sent.mask |= net::target_flag::SourceLocation | net::target_flag::DestLocation;
        sent.source = {.x = solved->source.x, .y = solved->source.y, .z = solved->source.z};
        sent.dest = {.x = solved->dest.x, .y = solved->dest.y, .z = solved->dest.z};
        traj = client::Session::CastTrajectory{.pitch = solved->pitch, .speed = solved->speed};
        log::debug("spellbar: {} flies {:.2f} s from ({:.1f}, {:.1f}, {:.1f}) to ({:.1f}, {:.1f}, {:.1f})", info.name,
                   solved->time, solved->source.x, solved->source.y, solved->source.z, solved->dest.x, solved->dest.y,
                   solved->dest.z);
    }
    // autoStand: casting from a seat stands us up first (checkCast let it through for that), as the
    // client's cast path does (0x00731260: RequestStandState(0) when the stand state is not 0).
    if (me.standState != 0 && (info.attributes[0] & kAttr0CastableWhileSitting) == 0) {
        session.requestStandState(0);
    }
    if (item) {
        session.useItem(info.id, item->place, sent);
    } else {
        session.castSpell(info.id, sent, traj);
    }
    // The global cooldown starts with the request, before the server has said anything; a refusal
    // takes it back (update()).
    const auto now = session.now();
    if (info.gcd != 0) {
        m_gcd[info.gcdCategory] = {.start = now, .duration = globalCooldown(info, me)};
    }
    m_lastCast = info.id;
    m_lastCastAt = now;
    // orig: the end of Spell_C_CastSpell 0x0080CCE0: an auto-repeat spell (AttributesEx2 0x20) of ours starts shooting
    // (0x00800A00); any other cast stops a wand's Shoot (the auto-repeat spell needs a weapon, class 2, of subclass
    // bit 19).
    constexpr std::int32_t kWeapon = 2;
    constexpr std::uint32_t kWandMask = 0x80000;
    if ((info.attributes[2] & kAttr2AutoRepeat) != 0) {
        session.startAutoRepeat(info.id);
    } else if (const SpellInfo* shooting = session.autoRepeat() != 0 ? m_book.find(session.autoRepeat()) : nullptr;
               shooting != nullptr && shooting->equippedItemClass == kWeapon &&
               (shooting->equippedItemSubClassMask & kWandMask) != 0) {
        session.stopAutoRepeat(true);
    }
}

// orig: the auto-repeat part of Spell_C_CancelCast 0x00808200, for a refusal of ours or the server's: a NOT_READY or
// SPELL_IN_PROGRESS while shooting a spell with AttributesEx3 0x400000 cancels that spell's cast (CMSG_CANCEL_CAST) and
// stops it; the auto-repeat spell itself refused stops it, unless DONT_REPORT. The client also lets some results
// through while it waits to switch to ranged combat (0x00D397CC), which we don't keep.
void SpellBar::refusedAutoRepeat(client::Session& session, std::uint32_t spellId, std::uint8_t result) {
    namespace cr = net::cast_result;
    constexpr std::uint8_t kDontReport = 0x1B;
    const std::uint32_t shooting = session.autoRepeat();
    if (shooting == 0) {
        return;
    }
    const SpellInfo* info = m_book.find(shooting);
    if ((result == cr::NotReady || result == cr::SpellInProgress) && info != nullptr &&
        (info->attributes[3] & kAttr3CancelOnNotReady) != 0) {
        session.cancelCast(shooting);
        session.stopAutoRepeat(true);
        return;
    }
    if (spellId == shooting && result != kDontReport) {
        session.stopAutoRepeat(true);
    }
}

// orig: Spell_C_TargetLocation @ 0x0080C340 (placeTargets).
void SpellBar::castAt(client::Session& session, world::PlayerController* player, const glm::dvec3& place) {
    // orig: 0x00527360 hands a world point only to a spell that wants one (0x007FD750: mask & 0x60).
    if (const auto* waiting = m_targeting ? m_book.find(*m_targeting) : nullptr;
        waiting != nullptr && !waiting->wantsLocation()) {
        return;
    }
    const auto spellId = std::exchange(m_targeting, std::nullopt);
    const auto item = std::exchange(m_targetingItem, std::nullopt);
    const auto* info = spellId.has_value() ? m_book.find(*spellId) : nullptr;
    if (info == nullptr) {
        return;
    }
    log::debug("spellbar: {} at ({:.1f}, {:.1f}, {:.1f})", info->name, place.x, place.y, place.z);
    send(session, player, *info, self(session, player), placeTargets(*info, place), item);
}

// orig: Item_Use @ 0x00708C20 (docs/re/ui.md "Using items"). In the client's order: a bag or an item the cache lacks
// does nothing; a quest starter offers its quest; an item the player may not use is refused (`refusal`); a lootable
// one is opened; a readable one (page text or ITEM_FIELD_FLAGS 0x200) asks for its text (ITEM_TEXT_BEGIN), and a
// bind-on-use one not yet bound waits for USE_BIND_CONFIRM; one with a use spell casts it - where it is worn when
// Item.dbc gives it an inventory type, else ERR_MUST_EQUIP_ITEM. Not done, each logged and nothing sent: an empty
// wrapper (ItemStats flags 0x200) and a charter (0x2000). Not checked: the arena's item rules, lost control
// (ERR_CLIENT_LOCKED_OUT), a use-spell enchantment and its skill, durability and disarm for a worn item, no charges
// left, leaving a shapeshift form.
void SpellBar::useItemAt(client::Session& session, world::PlayerController* player, const net::ItemPlace& place,
                         std::string_view refusal, const Target& target, bool confirmed) {
    namespace uf = net::uf;
    constexpr std::uint32_t kTypeContainer = 0x4; // OBJECT_FIELD_TYPE
    constexpr std::uint32_t kBindOnUse = 3;       // ItemStats::bonding, not a flag
    constexpr std::uint8_t kLastEquipSlot = 0x16;
    const auto now = session.now();
    const auto* item = session.objects().find(place.guid);
    if (item == nullptr || (item->u32(uf::OBJECT_FIELD_TYPE) & kTypeContainer) != 0) {
        return;
    }
    const std::uint32_t entry = item->u32(uf::OBJECT_FIELD_ENTRY);
    const auto* stats = session.cachedItemStats(entry);
    if (stats == nullptr) {
        return;
    }
    const std::uint32_t itemFlags = item->u32(uf::ITEM_FIELD_FLAGS);
    if ((stats->flags & net::item_flag::Wrapper) != 0) {
        log::info("spellbar: {} is a wrapper, which is not used yet", stats->name);
        return;
    }
    if (stats->startQuest != 0) {
        session.questGiverQueryQuest(place.guid, stats->startQuest);
        return;
    }
    if (!refusal.empty()) {
        error(m_book.text(refusal), now);
        return;
    }
    if (stats->pageText != 0 || (itemFlags & net::item_flag::Readable) != 0) {
        // orig: Item_Use 0x00708C20 calls FUN_0058A1A0 with the item's guid; it fires ITEM_TEXT_BEGIN (0x114)
        // and sends CMSG_ITEM_TEXT_QUERY (0xAD) unless the item is being translated (T-0368).
        session.queryItemText(place.guid);
        return;
    }
    if ((stats->flags & net::item_flag::Lootable) != 0) {
        // orig: 0x006DCD70 (the loot frame closes first and the item is locked: the server's answer opens ours).
        session.openItem(place.bag, place.slot);
        return;
    }
    if ((stats->flags & net::item_flag::Charter) != 0) {
        log::info("spellbar: {} is a charter, which is not shown yet", stats->name);
        return;
    }
    const auto spellId = useSpell(*stats, item, m_enchantments);
    if (spellId == 0) {
        return;
    }
    const auto dbc = m_items != nullptr ? m_items->find(entry) : std::nullopt;
    const bool wearable = dbc && dbc->getUInt32(db::schema::Item::kInventoryType) != 0;
    if (wearable && (place.bag != 0xFF || place.slot > kLastEquipSlot)) {
        error(m_book.text("ERR_MUST_EQUIP_ITEM"), now);
        return;
    }
    if (stats->bonding == kBindOnUse && (itemFlags & net::item_flag::Soulbound) == 0 && !confirmed) {
        // orig: 0x00708C20 keeps the item and the target at 0x00CA1138/0x00CA1128, fires USE_BIND_CONFIRM
        // (0x111), and ConfirmBindOnUse (0x007093F0) calls it again with confirmed = 1 (T-0368).
        m_pendingBind = PendingBind{.place = place, .refusal = std::string(refusal), .target = target};
        m_uiEvents.emplace_back("USE_BIND_CONFIRM");
        log::debug("spellbar: {} binds when used, waiting for confirmation", stats->name);
        return;
    }
    m_pendingBind.reset();
    cast(session, player, spellId, target,
         ItemCast{.place = place, .flags = stats->flags, .learns = learnedSpell(*stats), .entry = entry});
}

// orig: 0x0080C790 for a player's spell with Attributes 0x200 (rogue poisons, shaman weapon imbues): each effect of
// ENCHANT_ITEM_TEMPORARY (54) looks at the main hand (slot 15) and the off hand (16), drops a hand whose weapon the
// spell's EquippedItemClass and subclass mask leave out (when the mask is set), and takes, of what is left: the only
// one; the main hand when it has no temporary enchantment, else the off hand when that has none; with both enchanted,
// the one with this effect's enchantment (EffectMiscValue), or of two such the one with less time left (the main hand
// on a tie); none when neither has it. With no effect choosing, the main hand's item whatever it is (0 for none: the
// cast waits for a click). A soulbound weapon another player may still be given asks END_BOUND_TRADEABLE
// "spellenchant" first, unless that prompt said yes (`confirmed`).
std::optional<std::uint64_t> SpellBar::heldItemTarget(const client::Session& session, const SpellInfo& info,
                                                      bool confirmed) {
    const auto* me = session.objects().find(session.playerGuid());
    if (me == nullptr) {
        return 0;
    }
    const auto hand = [&](std::size_t slot) -> const object::Object* {
        const auto* item = session.objects().find(inventorySlotGuid(*me, slot));
        if (item == nullptr || info.equippedItemSubClassMask == 0) {
            return item;
        }
        const auto dbc = m_items != nullptr ? m_items->find(item->u32(net::uf::OBJECT_FIELD_ENTRY)) : std::nullopt;
        const std::uint32_t cls = dbc ? dbc->getUInt32(db::schema::Item::kClass) : 0;
        const std::uint32_t sub = dbc ? dbc->getUInt32(db::schema::Item::kSubclass) : 0;
        const bool fits = std::cmp_equal(info.equippedItemClass, cls) && sub < 32 &&
                          (info.equippedItemSubClassMask & (1u << sub)) != 0;
        return fits ? item : nullptr;
    };
    const object::Object* chosen = nullptr;
    for (std::size_t e = 0; e < info.effect.size() && chosen == nullptr; ++e) {
        if (info.effect.at(e) == kEffectEnchantItemTemporary) {
            chosen =
                chooseHand(hand(kMainHandSlot), hand(kOffHandSlot), static_cast<std::uint32_t>(info.miscValue.at(e)));
        }
    }
    if (chosen == nullptr) {
        return inventorySlotGuid(*me, kMainHandSlot);
    }
    if (soulbound(session, *chosen) && !boundForGood(session, *chosen) && !confirmed) {
        m_enchantSpell = info.id;
        prompt("END_BOUND_TRADEABLE", {"spellenchant"}, chosen->guid());
        return std::nullopt;
    }
    return chosen->guid();
}

// orig: Item_IsSoulbound 0x00708520, the same full check the UI's soulbound() uses (object::isSoulbound).
bool SpellBar::soulbound(const client::Session& session, const object::Object& item) const {
    const auto* stats = session.cachedItemStats(item.u32(net::uf::OBJECT_FIELD_ENTRY));
    return object::isSoulbound(item, stats, [this](std::uint32_t id) -> std::uint32_t {
        const auto row = id != 0 && m_enchantments != nullptr ? m_enchantments->find(id) : std::nullopt;
        return row ? row->getUInt32(db::schema::SpellItemEnchantment::kFlags) : 0;
    });
}

// orig: 0x00708B40: soulbound, and not a bound item still tradeable (ITEM_FIELD_FLAGS 0x100) of ours within two hours
// of played time since it was made (ITEM_FIELD_CREATE_PLAYED_TIME + 7200 > our played time, 0x006CF440).
bool SpellBar::boundForGood(const client::Session& session, const object::Object& item) const {
    constexpr std::int64_t kTradeWindow = 7200;
    if (!soulbound(session, item)) {
        return false;
    }
    if ((item.u32(net::uf::ITEM_FIELD_FLAGS) & net::item_flag::BoundTradeable) == 0 ||
        item.u64(net::uf::ITEM_FIELD_OWNER) != session.playerGuid()) {
        return true;
    }
    const std::int64_t made = item.u32(net::uf::ITEM_FIELD_CREATE_PLAYED_TIME);
    return made - static_cast<std::int64_t>(session.playedSeconds()) + kTradeWindow < 1;
}

void SpellBar::prompt(std::string event, std::vector<std::string> args, std::uint64_t item) {
    m_enchantItem = item;
    m_itemPrompt = ItemPrompt{.event = std::move(event), .args = std::move(args)};
}

void SpellBar::confirmBindOnUse(client::Session& session, world::PlayerController* player) {
    const auto pending = std::exchange(m_pendingBind, std::nullopt);
    if (pending) {
        useItemAt(session, player, pending->place, pending->refusal, pending->target, true);
    }
}

bool SpellBar::targetingItem() const {
    const auto* info = m_targeting ? m_book.find(*m_targeting) : nullptr;
    return info != nullptr && info->wantsItem();
}

// orig: Spell_C_TargetItem 0x005210D0 (docs/re/spell-rules.md "Item targets"): an item that is not there, or a spell
// that no longer waits for one, does nothing; each effect checks the item (refuseEnchantTarget, refuseMillTarget);
// then Spell_C_ApplyPendingTarget (0x0080BC80) puts the item in the targets (flag 0x10) and sends the cast.
// ReplaceEnchant's click skips the checks.
void SpellBar::targetItem(client::Session& session, world::PlayerController* player, std::uint64_t guid,
                          ItemClick how) {
    const auto* item = session.objects().find(guid);
    const auto* info = m_targeting.has_value() ? m_book.find(*m_targeting) : nullptr;
    if (info != nullptr && !info->wantsItem()) {
        info = nullptr; // the waiting spell takes no item (0x005210D0 is reached only through SpellCanTargetItem)
    }
    // orig: ObjectManager_FindByGuid(guid, 2): an item or a container.
    if (item == nullptr || (item->type() != net::ObjectTypeId::Item && item->type() != net::ObjectTypeId::Container) ||
        info == nullptr) {
        return;
    }
    if (how != ItemClick::Replace) {
        for (std::size_t i = 0; i < info->effect.size(); ++i) {
            if (refuseEnchantTarget(session, *info, i, *item, how) || refuseMillTarget(session, *info, i, *item)) {
                return;
            }
        }
    }
    m_targeting.reset();
    const auto through = std::exchange(m_targetingItem, std::nullopt);
    net::SpellTargets targets;
    targets.mask = net::target_flag::Item;
    targets.item = guid;
    log::debug("spellbar: {} on item {:#x}", info->name, guid);
    send(session, player, *info, self(session, player), targets, through);
}

// 0x005210D0's checks for the effects ENCHANT_ITEM (53), ENCHANT_ITEM_TEMPORARY (54) and ENCHANT_HELD_ITEM (156), in
// its order:
// - a charter (ItemStats flag 0x2000) does nothing;
// - an item whose Item.dbc class, subclass or inventory type the spell's EquippedItem fields leave out cancels the cast
//   with BAD_TARGETS (0xC), unless it is the trade goods (class 7) of the effect's EffectMiscValueB subclass that
//   ItemSubClass.dbc has (a vellum, through 0x00681090(7, ..));
// - an enchantment of flag 0x1 on a wearable item not soulbound asks BIND_ENCHANT (0x189);
// - a soulbound item another player may still be given (0x00708B40 false) asks END_BOUND_TRADEABLE "itemenchant"
//   (0x28D), except a temporary enchantment without flag 0x1;
// - an enchantment that gives a use spell (type 7 with a spell) on an item with its own use spell and none from an
//   enchantment cancels with ON_USE_ENCHANT (0xAA);
// - an item with an enchantment in the slot the effect fills (permanent for 53, temporary else) asks REPLACE_ENCHANT
//   with both names.
// A prompt keeps the cast waiting; its yes clicks again with ItemClick::Confirmed, which passes the first two prompts.
// Not done: END_REFUND (0x28C) for an item within its refund time (the item's +0x3D4, which no packet we handle
// fills).
bool SpellBar::refuseEnchantTarget(client::Session& session, const SpellInfo& info, std::size_t index,
                                   const object::Object& item, ItemClick how) {
    constexpr std::uint32_t kEnchantItem = 53;
    constexpr std::uint32_t kEnchantHeld = 156;
    const auto effect = info.effect.at(index);
    if (effect != kEnchantItem && effect != kEffectEnchantItemTemporary && effect != kEnchantHeld) {
        return false;
    }
    const std::uint32_t entry = item.u32(net::uf::OBJECT_FIELD_ENTRY);
    const auto* stats = session.cachedItemStats(entry);
    if (stats != nullptr && (stats->flags & net::item_flag::Charter) != 0) {
        return true;
    }
    if (wrongEnchantTarget(info, index, entry)) {
        castFailed(info, m_book.castError(net::cast_result::BadTargets), session.now());
        stopTargeting();
        return true;
    }
    const auto mine = enchantmentRow(static_cast<std::uint32_t>(info.miscValue.at(index)));
    if (how != ItemClick::Confirmed && askBeforeEnchant(session, effect, mine, item)) {
        return true;
    }
    if (mine && stats != nullptr && addsSecondUseSpell(*mine, *stats, item)) {
        castFailed(info, m_book.castError(net::cast_result::OnUseEnchant), session.now());
        stopTargeting();
        return true;
    }
    const auto field =
        effect == kEnchantItem ? net::uf::ITEM_FIELD_ENCHANTMENT_1_1 : net::uf::ITEM_FIELD_ENCHANTMENT_2_1;
    const auto name = [](const db::RecordView& r) {
        return std::string(r.getLocString(db::schema::SpellItemEnchantment::kName));
    };
    if (const auto current = enchantmentRow(item.u32(field)); current && mine) {
        prompt("REPLACE_ENCHANT", {name(*current), name(*mine)}, item.guid());
        return true;
    }
    return false;
}

std::optional<db::RecordView> SpellBar::enchantmentRow(std::uint32_t id) const {
    return id != 0 && m_enchantments != nullptr ? m_enchantments->find(id) : std::nullopt;
}

// 0x005210D0's class, subclass and inventory type checks of effect `index` against Item.dbc's row of `entry`, with the
// trade-goods exception of EffectMiscValueB (a vellum, 0x00681090(7, ..) finds its ItemSubClass row).
bool SpellBar::wrongEnchantTarget(const SpellInfo& info, std::size_t index, std::uint32_t entry) const {
    constexpr std::uint32_t kTradeGoods = 7;
    const auto row = m_items != nullptr ? m_items->find(entry) : std::nullopt;
    const std::uint32_t cls = row ? row->getUInt32(db::schema::Item::kClass) : 0;
    const std::uint32_t sub = row ? row->getUInt32(db::schema::Item::kSubclass) : 0;
    const std::uint32_t inventoryType = row ? row->getUInt32(db::schema::Item::kInventoryType) : 0;
    const auto bit = [](std::uint32_t n) { return n < 32 ? 1u << n : 0u; };
    const bool wrongClass = info.equippedItemSubClassMask != 0 && (std::cmp_not_equal(info.equippedItemClass, cls) ||
                                                                   (info.equippedItemSubClassMask & bit(sub)) == 0);
    const bool wrongSlot =
        info.equippedItemInventoryTypeMask != 0 && (info.equippedItemInventoryTypeMask & bit(inventoryType)) == 0;
    if (!wrongClass && !wrongSlot) {
        return false;
    }
    const auto vellum = static_cast<std::uint32_t>(info.miscValueB.at(index));
    if (vellum == 0 || cls != kTradeGoods || sub != vellum || m_subClasses == nullptr) {
        return true;
    }
    bool vellumRow = false; // the vellum takes it
    for (const auto r : *m_subClasses) {
        vellumRow = vellumRow || (r.getUInt32(db::schema::ItemSubClass::kClassId) == kTradeGoods &&
                                  r.getUInt32(db::schema::ItemSubClass::kSubClassId) == vellum);
    }
    return !vellumRow;
}

// 0x005210D0's prompts before an enchantment `mine` of `effect` goes on `item`: BIND_ENCHANT for one of flag 0x1 on a
// wearable item not soulbound; END_BOUND_TRADEABLE "itemenchant" for a soulbound item another player may still be
// given, except a temporary enchantment without flag 0x1. True: a prompt asks.
bool SpellBar::askBeforeEnchant(const client::Session& session, std::uint32_t effect,
                                const std::optional<db::RecordView>& mine, const object::Object& item) {
    const bool binds =
        mine && (mine->getUInt32(db::schema::SpellItemEnchantment::kFlags) & net::item_flag::EnchantBinds) != 0;
    const auto row = m_items != nullptr ? m_items->find(item.u32(net::uf::OBJECT_FIELD_ENTRY)) : std::nullopt;
    const bool wearable = row && row->getUInt32(db::schema::Item::kInventoryType) != 0;
    if (binds && wearable && !soulbound(session, item)) {
        prompt("BIND_ENCHANT", {}, item.guid());
        return true;
    }
    if (soulbound(session, item) && !boundForGood(session, item) && (effect != kEffectEnchantItemTemporary || binds)) {
        prompt("END_BOUND_TRADEABLE", {"itemenchant"}, item.guid());
        return true;
    }
    return false;
}

// 0x005210D0's 0xAA check: an enchantment giving a use spell (type 7 with a spell) on an item that has its own use
// spell and none from an enchantment (0x00707DB0).
bool SpellBar::addsSecondUseSpell(const db::RecordView& mine, const net::ItemStats& stats,
                                  const object::Object& item) const {
    constexpr std::uint32_t kEnchantUseSpell = 7;
    if (stats.spells[0].id == 0 || useSpell(stats, &item, m_enchantments) != stats.spells[0].id) {
        return false;
    }
    for (std::uint32_t e = 0; e < 3; ++e) {
        if (mine.getUInt32(db::schema::SpellItemEnchantment::kEffect0 + (e * 4)) == kEnchantUseSpell &&
            mine.getUInt32(db::schema::SpellItemEnchantment::kEffectArg0 + (e * 4)) != 0) {
            return true;
        }
    }
    return false;
}

// 0x005210D0's checks for PROSPECTING (127) and MILLING (158): the item's ItemStats flags need 0x40000 (else
// CANT_BE_PROSPECTED, 0x11) or 0x20000000 (CANT_BE_MILLED, 0x10); its RequiredSkill at RequiredSkillRank (MIN_SKILL,
// 0x96: "Requires <skill> (<rank>)"); and a stack of at least the effect's value (NEED_MORE_ITEMS, 0x37: "Requires
// <count> <item>"). Each cancels the cast.
bool SpellBar::refuseMillTarget(client::Session& session, const SpellInfo& info, std::size_t index,
                                const object::Object& item) {
    constexpr std::uint32_t kProspecting = 127;
    constexpr std::uint32_t kMilling = 158;
    namespace cr = net::cast_result;
    const auto effect = info.effect.at(index);
    if (effect != kProspecting && effect != kMilling) {
        return false;
    }
    const auto now = session.now();
    const auto* stats = session.cachedItemStats(item.u32(net::uf::OBJECT_FIELD_ENTRY));
    const std::uint32_t flags = stats != nullptr ? stats->flags : 0;
    const auto cancel = [&](std::string text) {
        castFailed(info, std::move(text), now);
        stopTargeting();
        return true;
    };
    if (effect == kProspecting && (flags & net::item_flag::Prospectable) == 0) {
        return cancel(m_book.castError(cr::CantBeProspected));
    }
    if (effect == kMilling && (flags & net::item_flag::Millable) == 0) {
        return cancel(m_book.castError(cr::CantBeMilled));
    }
    if (stats != nullptr) {
        const auto* me = session.objects().find(session.playerGuid());
        const auto slot = me != nullptr ? object::skillSlot(*me, stats->requiredSkill) : std::nullopt;
        if (!slot || std::cmp_less(object::skillValue(*me, *slot), stats->requiredSkillRank)) {
            const auto line = m_skillLines != nullptr ? m_skillLines->find(stats->requiredSkill) : std::nullopt;
            const std::string skill =
                line ? std::string(line->getLocString(db::schema::SkillLine::kDisplayName)) : std::string("UNKNOWN");
            return cancel(
                withArguments(m_book.castError(cr::MinSkill), {skill, std::to_string(stats->requiredSkillRank)}));
        }
    }
    const int needed = effectValue(info, index, 0);
    if (std::cmp_less(item.u32(net::uf::ITEM_FIELD_STACK_COUNT), needed)) {
        const std::string name = stats != nullptr ? stats->name : std::string();
        return cancel(withArguments(m_book.castError(cr::NeedMoreItems), {std::to_string(needed), name}));
    }
    return false;
}

void SpellBar::useItem(client::Session& session, world::PlayerController* player, std::uint32_t entry,
                       const Target& target) {
    const auto* stats = session.itemStats(entry);
    if (stats == nullptr) {
        log::debug("spellbar: item {} is not in the item cache yet", entry);
        return;
    }
    // An item one wears is used where it is worn (a trinket); one in the bags would be put on (0x006DFEE0,
    // CMSG_AUTOEQUIP_ITEM: not done).
    const bool wearable = stats->inventoryType != 0;
    const auto place = findItem(session.objects(), session.playerGuid(), entry, wearable);
    if (!place) {
        return; // none carried: the client does nothing
    }
    if (wearable && place->bag != 0xFF) {
        log::debug("spellbar: {} would be equipped, which the bar does not do yet", stats->name);
        return;
    }
    const auto* object = session.objects().find(place->guid);
    const auto spellId = useSpell(*stats, object, m_enchantments);
    if (spellId == 0) {
        // Opening a container (ITEM_FLAG_HAS_LOOT, CMSG_OPEN_ITEM), a charter, a wrapper: not done.
        log::debug("spellbar: {} has no spell to use (flags {:#x})", stats->name, stats->flags);
        return;
    }
    cast(session, player, spellId, target,
         ItemCast{.place = *place, .flags = stats->flags, .learns = learnedSpell(*stats), .entry = entry});
}

void SpellBar::update(client::Session& session, world::PlayerController* player, const Target& target) {
    const auto now = session.now();
    m_now = now;
    if (const auto* me = session.objects().find(session.playerGuid())) {
        // orig: PetInfo_UpdateActionBar 0x005D4AD0 sets bit 0 of DAT_00C1E5A0 (the vehicle bar) while we sit on a
        // vehicle; ActionBar_UpdateBonusBarOffset 0x005A83C0 then makes every bit make the offset 5. The client
        // also asks for a seat indicator (VehicleUIIndSeat.dbc), which openwow does not load yet.
        const auto bonus =
            session.vehicleSeat() ? kPossessBar : bonusBarOffset(me->byte(net::uf::UNIT_FIELD_BYTES_2, 3), m_forms);
        if (bonus != m_bonusOffset) {
            log::debug("spellbar: bonus bar {} -> {}", m_bonusOffset, bonus);
        }
        m_bonusOffset = bonus;
    }
    if (m_pressedSpell) {
        log::debug("spellbar: casting spell {} from the book", *m_pressedSpell);
        cast(session, player, *m_pressedSpell, target);
        m_pressedSpell.reset();
    }
    if (const auto slot = std::exchange(m_petPressed, std::nullopt)) {
        // orig: PetInfo_SendPetAction @ 0x005D4210 calls FUN_00805D70 @ 0x00805D70 for every spell action before
        // either branch sends its packet: the pet's GCD starts with the press, not with the server's GO.
        if (const auto& pet = session.pet();
            pet && *slot < pet->actions.size() && net::isPetSpellAction(pet->actions[*slot])) {
            const auto spellId = net::petActionId(pet->actions[*slot]);
            if (const auto* info = m_book.find(spellId); info != nullptr && info->gcd != 0) {
                m_petGcd[info->gcdCategory] = {
                    .start = now,
                    .duration = petGlobalCooldown(session, *info, modifierCaster(session)),
                };
            }
        }
        // orig: CastPetAction -> 0x005D4210: the action goes to our target (an attack needs one; the server
        // refuses what it does not like with SMSG_PET_ACTION_FEEDBACK, which is not handled yet).
        if (!castPetSpell(session, player, *slot, target)) {
            session.petAction(*slot, target.guid);
        }
    }
    if (const auto item = std::exchange(m_pressedItem, std::nullopt)) {
        useItemAt(session, player, item->place, item->refusal, target);
    }
    if (const auto click = std::exchange(m_pressedItemTarget, std::nullopt)) {
        targetItem(session, player, click->guid, click->how);
    }
    if (std::exchange(m_spellEnchantPressed, false) && m_enchantSpell != 0) {
        // orig: EndBoundTradeable("spellenchant") -> Spell_C_CastSpellAsPlayer(spell, item, 1): 0x0080C790 skips
        // its prompt.
        m_heldConfirmed = true;
        cast(session, player, std::exchange(m_enchantSpell, 0), target);
        m_heldConfirmed = false;
    }
    runPressed(session, player, target);
    ownSpellEvents(session);
    std::erase_if(m_errors, [&](const Error& e) { return now - e.at >= kErrorMs; });
    updateSlots(session, player, target);
}

void SpellBar::runPressed(client::Session& session, world::PlayerController* player, const Target& target) {
    if (!m_pressed) {
        return;
    }
    if (m_faceTarget) {
        // Turn this frame, cast the next (pressSlot()).
        m_faceTarget = false;
        const auto* o =
            target.guid != 0 && target.guid != session.playerGuid() ? session.objects().find(target.guid) : nullptr;
        if ((player != nullptr) && (o != nullptr)) {
            const auto& me = player->position();
            const auto at = o->estimate(m_now).position;
            player->faceToward(static_cast<float>(std::atan2(at.y - me.y, at.x - me.x)));
        }
        return;
    }
    const auto slot = session.spells().actionBar()[*m_pressed];
    if (slot != 0 && net::actionType(slot) == net::action_type::Spell) {
        cast(session, player, net::actionId(slot), target);
    } else if (net::isMacroAction(slot)) {
        m_macroPressed = net::macroId(slot); // orig: UseAction -> 0x00566DC0 (RunMacro by id)
    } else if (net::actionType(slot) == net::action_type::Item) {
        useItem(session, player, net::actionId(slot), target);
    } else if (slot != 0) {
        log::debug("spellbar: slot {} holds a {:#x} action, which the bar does not use yet", *m_pressed + 1,
                   net::actionType(slot));
    }
    m_pressed.reset();
}

// The pet's cast bar is not ours; only its cooldown goes on the pet's list (0x0080FC4C).
void SpellBar::petEvent(client::Session& session, const client::SpellEvent& e, const SpellInfo* info) {
    if (e.kind == client::SpellEvent::Kind::Go && info != nullptr) {
        startPetCooldown(session, *info, e);
    }
}

// orig: Spell_C_CancelCast 0x00808200 shows the refusal (GameError_Show) and posts SPELL_CAST_FAILED with the same text
// (0x00751AD0; an empty text takes 0x00513DF0's).
void SpellBar::castFailed(const SpellInfo& info, std::string text, std::uint32_t now) {
    m_castFailures.push_back(CastFailure{.spellId = info.id, .text = text});
    error(std::move(text), now);
}

void SpellBar::failedEvent(client::Session& session, const client::SpellEvent& e, const SpellInfo* info) {
    if (e.spellId == m_lastCast && info != nullptr && e.at - m_lastCastAt < kRefusalWindowMs) {
        m_gcd.erase(info->gcdCategory);
    }
    if (e.result == net::cast_result::NotReady) {
        clearWaitingCooldown(session, e, info);
    }
    if (info != nullptr) {
        castFailed(*info, refusal(e.result, *info), e.at);
    } else {
        error(m_book.castError(e.result), e.at);
    }
    refusedAutoRepeat(session, e.spellId, e.result); // orig: 0x00809AF0 -> Spell_C_CancelCast
    m_ending = Ending{.spellId = e.spellId, .at = e.at, .success = false, .text = m_book.text("FAILED")};
}

void SpellBar::interruptedEvent(client::Session& session, const client::SpellEvent& e) {
    // orig: Spell_C_HandleSpellFailure 0x00809C70: our cast stopped for want of ammunition (NEED_AMMO,
    // NEED_AMMO_POUCH, NEED_EXOTIC_AMMO) stops the shooting.
    if (e.caster == session.playerGuid() && e.result >= 0x34 && e.result <= 0x36) {
        session.stopAutoRepeat(true);
    }
    m_ending = Ending{.spellId = e.spellId, .at = e.at, .success = false, .text = m_book.text("INTERRUPTED")};
}

void SpellBar::ownSpellEvents(client::Session& session) {
    for (const auto& e : session.spellEvents()) {
        const auto* info = m_book.find(e.spellId);
        if (e.pet) {
            petEvent(session, e, info);
            continue;
        }
        if (!e.ours) {
            continue;
        }
        switch (e.kind) {
        case client::SpellEvent::Kind::Start:
            log::debug("spellbar: casting {} ({} ms)", (info != nullptr) ? info->name : "?", e.castTime);
            m_ending.reset();
            break;
        case client::SpellEvent::Kind::Go:
            m_ending = Ending{.spellId = e.spellId, .at = e.at, .success = true, .text = {}};
            if (info != nullptr) {
                startCooldown(session, *info, e);
            }
            break;
        case client::SpellEvent::Kind::Failed: failedEvent(session, e, info); break;
        case client::SpellEvent::Kind::Interrupted: interruptedEvent(session, e); break;
        // The interim HUD's bar shows no channels; FrameXML's CastingBarFrame does, from the UI's events.
        case client::SpellEvent::Kind::ChannelStart:
        case client::SpellEvent::Kind::ChannelUpdate:
        case client::SpellEvent::Kind::ChannelStop:
        case client::SpellEvent::Kind::Delayed: break;
        }
    }
}

// IsUsableAction and IsActionInRange for each slot, as ActionButton.lua asks them.
void SpellBar::updateSlots(const client::Session& session, const world::PlayerController* player,
                           const Target& target) {
    const auto me = self(session, player);
    const auto other = castTarget(session, target);
    const auto& bar = session.spells().actionBar();
    for (std::size_t i = 0; i < bar.size(); ++i) {
        auto& state = m_slotState[i];
        state = {};
        const auto slot = bar[i];
        const auto* info =
            slot != 0 && net::actionType(slot) == net::action_type::Spell ? m_book.find(net::actionId(slot)) : nullptr;
        if (slot != 0 && net::actionType(slot) == net::action_type::Item) {
            state.itemCount = carriedCount(session.objects(), session.playerGuid(), net::actionId(slot));
            continue;
        }
        if ((info == nullptr) || info->passive) {
            continue;
        }
        state.unusable = checkUsable(*info, me, other ? &*other : nullptr);
        // orig: Script_IsSpellInRange @ 0x00541C60: nothing without a target the spell takes.
        if (other && info->target != SpellTarget::None && targetFits(*info, *other)) {
            state.inRange = !checkRange(*info, me, *other).has_value();
        }
    }
    updateForms(session, me);
}

std::optional<bool> SpellBar::inRange(const client::Session& session, std::uint32_t spellId, const Target& target) {
    const SpellInfo* info = m_book.find(spellId);
    if (info == nullptr || info->passive) {
        return std::nullopt;
    }
    const auto me = self(session, nullptr);
    const auto other = castTarget(session, target);
    if (!other || info->target == SpellTarget::None || !targetFits(*info, *other)) {
        return std::nullopt;
    }
    return !checkRange(*info, me, *other).has_value();
}

std::uint32_t SpellBar::rangedAutoAttack(const client::Session& session) const {
    std::uint32_t found = 0;
    for (const std::uint32_t id : session.spells().known()) {
        if (const SpellInfo* info = m_book.find(id);
            info != nullptr && (info->attributes[4] & kAttr4RangedAutoAttack) != 0) {
            found = id;
        }
    }
    return found;
}

std::optional<RangeLimits> SpellBar::rangeTo(const client::Session& session, std::uint32_t spellId,
                                             const Target& target) {
    const SpellInfo* info = m_book.find(spellId);
    const auto other = info != nullptr ? castTarget(session, target) : std::nullopt;
    if (!other) {
        return std::nullopt;
    }
    return spellRange(*info, self(session, nullptr), *other);
}

// The forms bar's flags (orig: 0x0053CF10 and 0x0053D1B0, run on the events that change them: Spell_C_CanCast with
// no target and Spell_C_HasPower for each form) and whether each is on (0x00802CB0 over the player's auras).
void SpellBar::updateForms(const client::Session& session, const UnitState& me) {
    const auto& forms = spellBook(session).forms;
    m_formState.resize(forms.size());
    const auto* auras = session.spells().aurasOf(session.playerGuid());
    for (std::size_t i = 0; i < forms.size(); ++i) {
        auto& state = m_formState[i];
        state = {};
        const SpellInfo* info = m_book.find(forms[i]);
        if (info == nullptr) {
            continue;
        }
        const auto refusal = checkUsable(*info, me, nullptr);
        state.usable = !refusal || *refusal == net::cast_result::NoPower;
        state.noPower = !hasPower(*info, me);
        state.shapeshift = std::ranges::contains(info->auraName, kAuraModShapeshift);
        if (auras != nullptr) {
            state.active = spellOn(*info, std::views::values(*auras) | std::views::transform(&client::Aura::slot));
        }
    }
}

const std::string& SpellBar::itemIcon(std::uint32_t entry) const {
    const auto it = m_itemIcons.find(entry);
    if (it != m_itemIcons.end()) {
        return it->second;
    }
    std::string path;
    const auto item = m_items != nullptr ? m_items->find(entry) : std::nullopt;
    const auto display = item && m_itemDisplays != nullptr
                             ? m_itemDisplays->find(item->getUInt32(db::schema::Item::kDisplayInfoId))
                             : std::nullopt;
    if (display) {
        const auto name = display->getString(db::schema::ItemDisplayInfo::kInventoryIcon0);
        if (!name.empty()) {
            path = std::string("Interface\\Icons\\").append(name);
        }
    }
    return m_itemIcons.emplace(entry, std::move(path)).first->second;
}

const std::string& SpellBar::label(const ui::Font& font, const SpellInfo& info) const {
    auto it = m_labels.find(info.id);
    if (it == m_labels.end()) {
        it = m_labels.emplace(info.id, slotLabel(font, info.name, kSlotSize - 4, 0.62f)).first;
    }
    return it->second;
}

void SpellBar::drawAuras(ui::Draw2d& draw, const ui::Font& font, IconCache& icons,
                         const std::flat_map<std::uint8_t, client::Aura>& auras, float x, float y, bool alignRight,
                         std::size_t perRow) const {
    perRow = std::max<std::size_t>(perRow, 1);
    const float textH = font.lineHeight() * kAuraTextScale;
    SecondsBuffer buf;
    std::size_t n = 0;
    for (const auto& [slot, a] : auras) {
        if (n == kMaxAuras) {
            break;
        }
        const auto col = static_cast<float>(n % perRow);
        const auto rowIndex = n / perRow; // whole rows
        const auto row = static_cast<float>(rowIndex);
        ++n;
        const float ax = alignRight ? x - (col + 1) * kAuraSize - col * kAuraGap : x + col * (kAuraSize + kAuraGap);
        const ui::Rect r{.x = ax, .y = y + row * (kAuraSize + textH + kAuraGap), .w = kAuraSize, .h = kAuraSize};
        const auto* info = m_book.find(a.slot.spellId);
        if (const auto icon = (info != nullptr) ? icons.get(info->icon) : 0) {
            draw.image(r, icon);
        } else {
            draw.rect(r, kSlot);
            draw.centred(font, r, "?", kText, kAuraTextScale);
        }
        // The client marks a debuff with a coloured border (DebuffTypeColor); ours is the harmful colour.
        if ((a.slot.flags & net::aura_flag::Negative) != 0) {
            draw.border(r, 1.0f, kHarmful);
        }
        if (a.slot.stack > 1) {
            const std::string_view text = core::formatTo(buf, "{}", a.slot.stack);
            shadowed(draw, font, r.x + r.w - font.width(text, kAuraTextScale) - 1.0f, r.y + r.h - textH, text, kText,
                     kAuraTextScale);
        }
        if (a.timed()) {
            draw.centred(font, {.x = r.x, .y = r.y + r.h, .w = r.w, .h = textH}, seconds(a.left(m_now), buf), kText,
                         kAuraTextScale);
        }
    }
}

void SpellBar::drawItemSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                            std::uint32_t slot, const SlotState& state, const ui::Rect& r) const {
    // ActionButton: the item's icon, greyed while none is carried, and the count for a stack or a
    // consumable (ActionButton_UpdateCount: IsConsumableAction or IsStackableAction).
    const auto count = state.itemCount.value_or(0);
    if (const auto icon = icons.get(itemIcon(net::actionId(slot)))) {
        const ui::Rect inside{.x = r.x + 1, .y = r.y + 1, .w = r.w - 2, .h = r.h - 2};
        draw.image(inside, icon, count > 0 ? kUsable : kUnusable);
    }
    const auto* stats = session.cachedItemStats(net::actionId(slot));
    constexpr std::uint32_t kConsumable = 0;
    if (stats != nullptr && (stats->stackable > 1 || stats->itemClass == kConsumable)) {
        SecondsBuffer buf;
        const auto text = core::formatTo(buf, "{}", count);
        shadowed(draw, font, r.x + r.w - 4.0f - font.width(text, 0.6f), r.y + r.h - font.lineHeight() * 0.6f - 1, text,
                 kText, 0.6f);
    }
}

void SpellBar::drawSpellSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                             const SpellInfo& info, const SlotState& state, const ui::Rect& r) const {
    const vec4 tint = slotTint(state.unusable);
    if (const auto icon = icons.get(info.icon)) {
        draw.image({.x = r.x + 1, .y = r.y + 1, .w = r.w - 2, .h = r.h - 2}, icon, tint); // inside the border
    } else {
        draw.centred(font, {.x = r.x, .y = r.y + 8, .w = r.w, .h = r.h - 8}, label(font, info), kText, 0.62f);
    }
    const auto [remaining, whole] = cooldown(session, info.id, m_now);
    if (remaining > 0 && whole > 0) {
        // The sweep, as a shade that drains downwards.
        const float f = static_cast<float>(remaining) / static_cast<float>(whole);
        draw.rect({.x = r.x, .y = r.y + r.h * (1.0f - f), .w = r.w, .h = r.h * f}, kCooldownShade);
        SecondsBuffer buf;
        if (remaining >= 2000) {
            draw.centred(font, r, seconds(remaining, buf), kText, 0.8f);
        }
    }
}

void SpellBar::drawSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                        std::size_t i, const ui::Rect& r) const {
    static constexpr std::array<std::string_view, kSlots> kKeys{
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=",
    };
    const auto slot = session.spells().actionBar()[slotOf(i)];
    const SpellInfo* info =
        slot != 0 && net::actionType(slot) == net::action_type::Spell ? m_book.find(net::actionId(slot)) : nullptr;
    // A macro: its icon (an Interface\\Icons name) and its name under it, as ActionButton shows one.
    const client::Macro* macro = net::isMacroAction(slot) ? session.macro(net::macroId(slot)) : nullptr;
    const auto& state = m_slotState[slotOf(i)];
    const bool item = slot != 0 && net::actionType(slot) == net::action_type::Item;
    draw.rect(r, info != nullptr || macro != nullptr || item ? kSlot : kSlotEmpty);
    draw.border(r, 1.0f, kBorder);
    if (item) {
        drawItemSlot(draw, font, icons, session, slot, state, r);
    }
    if (macro != nullptr) {
        if (const auto icon = icons.get(std::string("Interface\\Icons\\") + macro->icon)) {
            draw.image({.x = r.x + 1, .y = r.y + 1, .w = r.w - 2, .h = r.h - 2}, icon);
        }
        shadowed(draw, font, r.x + 2, r.y + r.h - font.lineHeight() * 0.6f - 1, macro->name, kText, 0.55f);
    }
    if (info != nullptr) {
        drawSpellSlot(draw, font, icons, session, *info, state, r);
    }
    shadowed(draw, font, r.x + 3, r.y + 1, kKeys[i], state.inRange == false ? kOutOfRange : kKeyText, 0.6f);
}

// Our cast bar, above the action bar (CastingBarFrame).
void SpellBar::drawCastBar(ui::Draw2d& draw, const ui::Font& font, const client::Session& session, float width,
                           float y0) const {
    const auto now = m_now;
    const ui::Rect cast{.x = (width - kCastW) * 0.5f, .y = y0 - 70.0f, .w = kCastW, .h = kCastH};
    if (const auto* c = session.spells().castOf(session.playerGuid())) {
        const auto* info = m_book.find(c->spellId);
        draw.rect(cast, kBarBack);
        draw.rect({.x = cast.x, .y = cast.y, .w = cast.w * c->progress(now), .h = cast.h}, kCasting);
        draw.border(cast, 1.0f, kBorder);
        draw.centred(font, cast, nameOf(info), kText, 0.8f);
        return;
    }
    if (!m_ending || now - m_ending->at >= kEndingMs) {
        return;
    }
    const float alpha = 1.0f - static_cast<float>(now - m_ending->at) / kEndingMs;
    const auto* info = m_book.find(m_ending->spellId);
    // Only a spell with a cast time had a bar to finish; a refused one shows its red bar anyway.
    if (!m_ending->success || ((info != nullptr) && info->castTime > 0)) {
        const vec4 fill = m_ending->success ? kCastDone : kCastFailed;
        draw.rect(cast, {kBarBack.r, kBarBack.g, kBarBack.b, kBarBack.a * alpha});
        draw.rect(cast, {fill.r, fill.g, fill.b, alpha});
        draw.centred(font, cast, m_ending->success ? nameOf(info) : std::string_view(m_ending->text),
                     {kText.r, kText.g, kText.b, alpha}, 0.8f);
    }
}

// The error line, top centre (UIErrorsFrame).
void SpellBar::drawErrors(ui::Draw2d& draw, const ui::Font& font, float width) const {
    float y = 90.0f;
    for (const auto& e : m_errors) {
        const auto age = m_now - e.at;
        const float alpha =
            age < kErrorMs / 2 ? 1.0f : 1.0f - ((static_cast<float>(age) - (kErrorMs / 2.0f)) / (kErrorMs / 2.0f));
        shadowed(draw, font, (width - font.width(e.text)) * 0.5f, y, e.text,
                 {kError.r, kError.g, kError.b, std::clamp(alpha, 0.0f, 1.0f)});
        y += font.lineHeight() + 2.0f;
    }
}

void SpellBar::draw(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                    float width, float height, float left) const {
    // The bar: bottom centre, clear of the chat box.
    const float barW = kSlots * kSlotSize + (kSlots - 1) * kSlotGap;
    const float x0 = std::max((width - barW) * 0.5f, left);
    const float y0 = height - kMargin - kSlotSize;
    // The pet's bar just above ours, its left edge with ours (PetActionBarFrame sits over the main bar).
    if (session.pet()) {
        drawPetBar(draw, font, icons, session, x0, y0 - kPetSlotSize - 6.0f);
    }
    // The page number right of the bar, as ActionBarFrame shows it between its page arrows.
    static constexpr std::array<std::string_view, kActionBarPages> kPages{"1", "2", "3", "4", "5", "6"};
    shadowed(draw, font, x0 + barW + 8.0f, y0 + kSlotSize * 0.3f, kPages[static_cast<std::size_t>(m_page - 1)], kText);
    for (std::size_t i = 0; i < kSlots; ++i) {
        const ui::Rect r{
            .x = x0 + (static_cast<float>(i) * (kSlotSize + kSlotGap)),
            .y = y0,
            .w = kSlotSize,
            .h = kSlotSize,
        };
        drawSlot(draw, font, icons, session, i, r);
    }
    drawCastBar(draw, font, session, width, y0);
    drawErrors(draw, font, width);

    // Our own auras, top right (BuffFrame).
    if (const auto* auras = session.spells().aurasOf(session.playerGuid())) {
        drawAuras(draw, font, icons, *auras, width - kMargin, kMargin, true, kOwnAurasPerRow);
    }
}

void SpellBar::drawTarget(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                          std::uint64_t target, float x, float y, float w) const {
    const auto now = m_now;
    if (const auto* c = session.spells().castOf(target)) {
        const ui::Rect bar{.x = x, .y = y, .w = w, .h = 12.0f};
        const auto* info = m_book.find(c->spellId);
        draw.rect(bar, kBarBack);
        draw.rect({.x = bar.x, .y = bar.y, .w = bar.w * c->progress(now), .h = bar.h}, kCasting);
        draw.centred(font, bar, nameOf(info), kText, 0.65f);
        y += 16.0f;
    }
    if (const auto* auras = session.spells().aurasOf(target)) {
        drawAuras(draw, font, icons, *auras, x + 4, y, false,
                  static_cast<std::size_t>((w - 4 + kAuraGap) / (kAuraSize + kAuraGap)));
    }
}

void SpellBar::drawPetSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                           const net::PetSpells& pet, std::size_t slot, float x, float y, std::string_view key) const {
    const ui::Rect r{
        .x = x + (static_cast<float>(slot) * (kPetSlotSize + kSlotGap)),
        .y = y,
        .w = kPetSlotSize,
        .h = kPetSlotSize,
    };
    const auto action = pet.actions[slot];
    const auto id = net::petActionId(action);
    const auto kind = net::petActionKind(action);
    std::string_view iconPath;
    bool active = false; // the mode or stay/follow the pet is in: outlined, as the client checks it
    if (net::isPetSpellAction(action)) {
        if (const auto* info = m_book.find(id)) {
            iconPath = info->icon;
        }
    } else if (kind == net::pet_action::Command && id < kPetCommandIcons.size()) {
        iconPath = kPetCommandIcons[id];
        active = id < net::pet_action::kCommandAttack && id == pet.commandState();
    } else if (kind == net::pet_action::Reaction && id < kPetModeIcons.size()) {
        iconPath = kPetModeIcons[id];
        active = id == pet.reactState();
    }
    draw.rect(r, action != 0 ? kSlot : kSlotEmpty);
    if (const auto icon = iconPath.empty() ? 0 : icons.get(iconPath)) {
        draw.image({.x = r.x + 1, .y = r.y + 1, .w = r.w - 2, .h = r.h - 2}, icon);
    }
    if (net::isPetSpellAction(action)) {
        // PetActionButton_OnUpdate shades the icon from the pet's cooldown list (the same sweep as our bar).
        const auto [remaining, whole, enabled] = petCooldown(session, id, m_now);
        (void)enabled;
        if (remaining > 0 && whole > 0) {
            const float f = static_cast<float>(remaining) / static_cast<float>(whole);
            draw.rect({.x = r.x, .y = r.y + r.h * (1.0f - f), .w = r.w, .h = r.h * f}, kCooldownShade);
            SecondsBuffer buf;
            if (remaining >= 2000) {
                draw.centred(font, r, seconds(remaining, buf), kText, 0.8f);
            }
        }
    }
    draw.border(r, active ? 2.0f : 1.0f, active ? palette::kGold : kBorder);
    shadowed(draw, font, r.x + 2, r.y + 1, key, kKeyText, 0.5f);
}

void SpellBar::drawPetBar(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                          float x, float y) const {
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) draw() calls drawPetBar only when session.pet() is set.
    const auto& pet = *session.pet();
    static constexpr std::array<std::string_view, net::kPetActionSlots> kKeys{
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0",
    };
    for (std::size_t i = 0; i < net::kPetActionSlots; ++i) {
        drawPetSlot(draw, font, icons, session, pet, i, x, y, kKeys[i]);
    }
}

} // namespace ow::app
