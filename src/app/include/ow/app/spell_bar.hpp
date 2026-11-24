#pragma once

// The interim HUD's spells (T-0126): the number keys cast what is on the first action bar
// (ACTIONBUTTON1..12: 1..9, 0, -, =), with the client's own refusals said in its own words, and
// what that looks like - the bar with its cooldowns, our cast bar, the target's cast bar, the auras
// on the target and on us, and the red error line at the top (UIErrorsFrame).
//
// Like hud.hpp it stands in for FrameXML (ActionBarFrame, CastingBarFrame, TargetFrame's auras,
// BuffFrame; T-0113/T-0114) and goes when that comes. Slots and auras show the spell's icon
// (SpellIcon.dbc, through IconCache); a spell without one is labelled with its name instead.

#include "ow/app/action_bar.hpp"
#include "ow/app/spell_rules.hpp"
#include "ow/app/spellbook.hpp"
#include "ow/client/spells.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/vec4.hpp>

namespace ow::client {
class Session;
}
namespace ow::db {
class Database;
}
namespace ow::ui {
class Draw2d;
class Font;
struct Rect;
} // namespace ow::ui
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class PlayerController;
class World;
} // namespace ow::world

namespace ow::app {

class IconCache;

// How an item reaches Spell_C_TargetItem (orig: 0x005210D0): a click; again after BIND_ENCHANT, END_REFUND or
// END_BOUND_TRADEABLE said yes (its third argument, 1: those prompts are passed); or ReplaceEnchant's, which goes
// straight to Spell_C_ApplyPendingTarget (0x005167A0) without any check.
enum class ItemClick : std::uint8_t { Click, Confirmed, Replace };

class SpellBar {
public:
    // The keys of the first bar, in slot order.
    static constexpr std::size_t kSlots = net::kSlotsPerBar;

    SpellBar(const db::Database& db, const vfs::FileSystem& fs);

    // A key press (SDL keycode); true when it was one of the bar's keys: 1..9, 0, -, = press a button,
    // with Shift held 1..6 pick the page (ACTIONPAGE1..6) and Up/Down step it (PREVIOUS/NEXTACTIONPAGE),
    // with Ctrl held 1..0 press the pet bar (BONUSACTIONBUTTON1..10 -> PetActionButtonDown); as
    // WTF\DefaultBindings.wtf binds them.
    bool key(std::uint32_t keycode, bool shift = false, bool ctrl = false);
    // Shift+mouse wheel: -1 the previous page (wheel up), +1 the next one.
    void stepPage(int direction) { m_page = direction < 0 ? previousActionPage(m_page) : nextActionPage(m_page); }
    // The action slot (0..143) button `button` (0..11) shows now: the page, or the form's bonus bar on page 1.
    std::size_t slotOf(std::size_t button) const { return actionSlot(m_page, m_bonusOffset, button); }
    // Presses slot `slot` from the code (--cast-every), turning to face the target first - the
    // client does not, but an unattended run has nobody to turn the character. The cast goes a
    // frame later, after the turn's MSG_MOVE_SET_FACING (the server refuses a cast it sees us
    // facing away for).
    void pressSlot(std::size_t slot) {
        m_pressed = slotOf(slot);
        m_faceTarget = true;
    }
    // UseAction(slot) from FrameXML: action slot `slot` (0..143) is used at the next update(), as a key would.
    void pressAction(std::size_t slot) {
        m_pressed = slot;
        m_faceTarget = false;
    }
    // The page (1..6; ChangeActionBarPage) and our form's bonus bar offset (GetBonusBarOffset), as of the last update.
    [[nodiscard]] int page() const { return m_page; }
    void setPage(int page) { m_page = page >= 1 && page <= kActionBarPages ? page : m_page; }
    [[nodiscard]] int bonusOffset() const { return m_bonusOffset; }
    // UseContainerItem / UseInventoryItem from FrameXML: the item at `place` (its guid filled in) is used at the next
    // update() (useItemAt). `refusal` is the game error 0x006DC3F0 gives for an item the player may not use (its
    // GlobalStrings name; empty when they may).
    void pressItem(const net::ItemPlace& place, std::string_view refusal) {
        m_pressedItem = PressedItem{.place = place, .refusal = std::string(refusal)};
    }
    // ConfirmBindOnUse (T-0368): an item that binds on use waits here after firing USE_BIND_CONFIRM, with the
    // target the click named. The original keeps the guid and the target at 0x00CA1138/0x00CA1128 and reuses
    // them in Item_Use with confirmed = 1 (0x007093F0). A cancellation drops the pending use.
    void confirmBindOnUse(client::Session& session, world::PlayerController* player);
    void cancelBindOnUse() { m_pendingBind.reset(); }
    [[nodiscard]] bool bindOnUsePending() const { return m_pendingBind.has_value(); }
    // No-argument UI events raised from the item code (USE_BIND_CONFIRM, 0x111), drained by GameUi.
    [[nodiscard]] std::vector<std::string> takeUiEvents() { return std::exchange(m_uiEvents, {}); }

    // A spell that is not on the bar, as a click on it in the spellbook casts it (--cast-spell-after).
    void pressSpell(std::uint32_t spellId) { m_pressedSpell = spellId; }
    // Turns a spell's aura off (orig: 0x00802F80): a companion's critter is dismissed; the player's aura is
    // cancelled with CMSG_CANCEL_AURA. `slot` is -1 when no aura slot was named; `tainted` is the Lua taint state.
    void turnSpellOff(client::Session& session, std::uint32_t spellId, int slot, bool tainted);
    // The active shapeshift-form aura (orig: 0x0053DE60 -> 0x00726CE0).
    void cancelShapeshiftForm(client::Session& session, bool tainted);
    // A pet bar slot (0..9) from the code (--pet-action-after); Ctrl+1..0 by hand.
    void pressPetSlot(std::size_t slot) { m_petPressed = slot; }
    // A macro slot pressed since the last call (its id; the HUD runs it, as its lines may target first).
    std::optional<std::uint32_t> takeMacro() { return std::exchange(m_macroPressed, std::nullopt); }
    // Escape: stops our cast in progress (the client's SpellStopCasting comes before clearing the
    // target). True when there was one to stop.
    static bool cancel(client::Session& session);

    // The targeting cursor (orig: 0x0080C790 holds the cast at 0x00D3F4E4, Spell_C_TargetLocation
    // @ 0x0080C340 completes it): a ground spell that passed its checks waits for a place, an item spell
    // (SpellInfo::wantsItem) for an item.
    [[nodiscard]] bool targeting() const { return m_targeting.has_value(); }
    // SpellCanTargetItem (orig: 0x007FD620 && 0x007FD760): the waiting spell takes an item.
    [[nodiscard]] bool targetingItem() const;
    // A click on the item `item` while targetingItem() (orig: Spell_C_TargetItem 0x005210D0 from UseContainerItem,
    // PickupInventoryItem and SpellTargetItem; ItemClick says which way): handled at the next update().
    void pressItemTarget(std::uint64_t item, ItemClick how) {
        m_pressedItemTarget = PressedItemTarget{.guid = item, .how = how};
    }
    // EndBoundTradeable("spellenchant"): the weapon spell that asked is cast again on its item (orig: 0x005233D0 ->
    // Spell_C_CastSpellAsPlayer(0x00BD08E0, item 0x00BD08D8, confirmed)); handled at the next update().
    void pressSpellEnchant() { m_spellEnchantPressed = true; }
    // The item the last prompt asked about (orig: 0x00BD08D8), 0 when none.
    [[nodiscard]] std::uint64_t enchantItem() const { return m_enchantItem; }
    // A prompt since the last call (orig: events 0x18A REPLACE_ENCHANT with the item's enchantment and the new one,
    // 0x189 BIND_ENCHANT, 0x28D END_BOUND_TRADEABLE with "itemenchant" or "spellenchant").
    struct ItemPrompt {
        std::string event;
        std::vector<std::string> args;
    };
    std::optional<ItemPrompt> takeItemPrompt() { return std::exchange(m_itemPrompt, std::nullopt); }
    // Our casts refused since the last call, for SPELL_CAST_FAILED (orig: Spell_C_CancelCast -> 0x00751AD0).
    struct CastFailure {
        std::uint32_t spellId = 0;
        std::string text;
    };
    std::vector<CastFailure> takeCastFailures() { return std::exchange(m_castFailures, {}); }
    // How the waiting ground spell grades `place` (the world point under the mouse), for the cursor; nullopt when
    // no spell waits.
    std::optional<PlaceState> placeState(const client::Session& session, const world::PlayerController* player,
                                         const std::optional<glm::vec3>& place);
    // The circle under the targeting cursor for `state` (placeCircle), nullopt when not targeting.
    std::optional<PlaceCircle> placeCircle(const client::Session& session, const world::PlayerController* player,
                                           PlaceState state);
    // A click on the world at `place`: casts the waiting spell there. The client sends it without a
    // range check of its own; the server answers "out of range".
    void castAt(client::Session& session, world::PlayerController* player, const glm::dvec3& place);
    // SpellStopTargeting (Escape, the right button): drops the waiting spell. True when there was one.
    bool stopTargeting() {
        m_targetingItem.reset();
        return std::exchange(m_targeting, std::nullopt).has_value();
    }

    // How the HUD sees its target, for the spell's target rules.
    struct Target {
        std::uint64_t guid = 0;
        bool hostile = false, friendly = false;
    };
    // "/cast Name" or "/cast Name(Rank N)" from a macro: the known spell by that name, cast as its slot would be.
    // False when we know no such spell (the client's CastSpellByName does nothing then).
    bool castNamed(client::Session& session, world::PlayerController* player, std::string_view name,
                   const Target& target);
    // Casts `spellId` at `target` now, as a slot's press would (the client's own refusals first). For the casts the
    // client makes itself: the skinning spell of a right-click (orig: 0x0080DA40 -> Spell_C_CastSpell).
    void castOn(client::Session& session, world::PlayerController* player, std::uint32_t spellId,
                const Target& target) {
        cast(session, player, spellId, target);
    }
    // Once per frame: casts what was pressed (the client's own refusals first, spell_rules.hpp),
    // starts the global cooldown, turns the session's spell events into the cast bar's states and
    // the error line, and works out which slots are usable and in range.
    void update(client::Session& session, world::PlayerController* player, const Target& target);
    // The world a missile trajectory is solved in (its surfaces, our mover's model: World::setTrackedUnit); set by the
    // HUD for its update, null outside it (the trajectory then starts at our feet and meets nothing).
    void setWorld(const world::World* world) { m_world = world; }

    // The bar, our cast bar and the error line (screen coordinates; `left` keeps clear of the chat
    // box), then the target's cast bar and auras under its frame at (x, y), and ours top right.
    void draw(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session, float width,
              float height, float left) const;
    void drawTarget(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                    std::uint64_t target, float x, float y, float w) const;

    const Spellbook& book() const { return m_book; }
    // A game error's line (the client's GameError_Show): shown with the cast failures. Also for the HUD's own.
    // With a sink (FrameXML's UIErrorsFrame) it goes there instead: every error the bar and the HUD show is of the
    // error table's kind 2, UI_ERROR_MESSAGE (0x00AC8AF0, checked for each key used).
    void error(std::string text, std::uint32_t now);
    // A cast refused (the client's Spell_C_CancelCast): the error, and a SPELL_CAST_FAILED for takeCastFailures.
    void castFailed(const SpellInfo& info, std::string text, std::uint32_t now);
    void setErrorSink(std::function<void(std::string)> sink) { m_errorSink = std::move(sink); }
    // The spellbook as FrameXML pages it (Spellbook::book), rebuilt when the known spells change.
    const ui::SpellBook& spellBook(const client::Session& session) const;
    // What the action functions read of a slot (0..143), as of the last update(): IsUsableAction's two answers
    // (orig: the caches 0x00C1DED8 and 0x00C1DC98, refreshed by 0x005A9F50), IsActionInRange's, the item count.
    struct SlotState {
        std::optional<std::uint8_t> unusable;   // the refusal; NO_POWER: the blue "not enough mana"
        std::optional<bool> inRange;            // nothing when the spell has no target to be in range of
        std::optional<std::uint32_t> itemCount; // an item slot: how many are carried
    };
    [[nodiscard]] const SlotState& slotState(std::size_t slot) const { return m_slotState.at(slot); }
    // Whether `spellId` reaches `target` (orig: Spell_C_CheckTargetAndRange 0x00809610 for IsActionInRange with a
    // unit, 0x005A94C0): nothing for a spell we don't know, a passive one, or a target it does not take.
    std::optional<bool> inRange(const client::Session& session, std::uint32_t spellId, const Target& target);
    void refusedAutoRepeat(client::Session& session, std::uint32_t spellId, std::uint8_t result);
    // The ranged auto attack (orig: 0x00BE5D84, set by SpellBook_AddSpell 0x00542030 for a known spell with
    // AttributesEx4 0x1000000: Auto Shot, Shoot; the last such one learned), 0 for none.
    [[nodiscard]] std::uint32_t rangedAutoAttack(const client::Session& session) const;
    // `spellId`'s range to `target` (orig: Spell_C_GetRangeForId 0x00802C30); nothing for an unknown spell or target.
    std::optional<RangeLimits> rangeTo(const client::Session& session, std::uint32_t spellId, const Target& target);
    // The state of spellBook().forms[index] as of the last update(); nothing past the end.
    [[nodiscard]] ui::ShapeshiftFormState formState(std::size_t index) const {
        return index < m_formState.size() ? m_formState[index] : ui::ShapeshiftFormState{};
    }
    // A spell's cooldown as GetSpellCooldown answers it: when it started (the client clock) and how long it is, the
    // longest of its own, its category's and the global one; {0, 0} for none.
    // `item`: the entry of the item it is used through (an item's cooldown is its own), or 0.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
    cooldownWindow(const client::Session& session, std::uint32_t spellId, std::uint32_t item = 0) const;
    // A pet action's cooldown on the client's list 1 as GetPetActionCooldown answers it: start, duration and
    // whether it is ready to be cast (false while it waits on its event). {0, 0, true} for none.
    [[nodiscard]] std::tuple<std::uint32_t, std::uint32_t, bool> petCooldownWindow(const client::Session& session,
                                                                                   std::uint32_t spellId) const;
    // An attack spell's key was pressed since the last call: the HUD starts or stops the swing.
    bool takeAttackToggle() { return std::exchange(m_attackToggle, false); }

    // We as the rules see us, without the controller (no position or movement): the tooltips' costs and times.
    UnitState caster(const client::Session& session) { return self(session, nullptr); }

private:
    // The pet's bar above ours, when we have a pet: spells by icon, commands and modes by their icons, the
    // pet's current mode and stay/follow outlined (PetActionBarFrame). Part of draw().
    void drawPetBar(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session, float x,
                    float y) const;
    void drawPetSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                     const net::PetSpells& pet, std::size_t slot, float x, float y, std::string_view key) const;
    // draw()'s parts: one action slot (its item or spell contents), our cast bar, the error lines.
    void drawSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                  std::size_t i, const ui::Rect& r) const;
    void drawItemSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                      std::uint32_t slot, const SlotState& state, const ui::Rect& r) const;
    void drawSpellSlot(ui::Draw2d& draw, const ui::Font& font, IconCache& icons, const client::Session& session,
                       const SpellInfo& info, const SlotState& state, const ui::Rect& r) const;
    void drawCastBar(ui::Draw2d& draw, const ui::Font& font, const client::Session& session, float width,
                     float y0) const;
    void drawErrors(ui::Draw2d& draw, const ui::Font& font, float width) const;
    // Asks the server to cast `spellId` at what the spell wants, or says why not.
    // A cast through an item: where it is, its flags (ITEM_FLAG_NO_REAGENT_COST) and what it teaches (a tome).
    struct ItemCast {
        net::ItemPlace place;
        std::uint32_t flags = 0, learns = 0;
        std::uint32_t entry = 0;
    };
    void cast(client::Session& session, world::PlayerController* player, std::uint32_t spellId, const Target& target,
              const std::optional<ItemCast>& item = std::nullopt);
    // An item slot pressed (orig: UseAction's item branch 0x005ABBC0 -> CGItem_C use 0x00708C20): the first carried
    // one, its on-use spell, the usual checks, CMSG_USE_ITEM.
    void useItem(client::Session& session, world::PlayerController* player, std::uint32_t entry, const Target& target);
    // An item used where it lies (orig: Item_Use 0x00708C20, from UseContainerItem and UseInventoryItem).
    void useItemAt(client::Session& session, world::PlayerController* player, const net::ItemPlace& place,
                   std::string_view refusal, const Target& target, bool confirmed = false);
    // cast()'s end for a spell that waits for an item or a place (m_targeting); true when it waits.
    bool waitForTarget(const SpellInfo& info, const std::optional<ItemCast>& item);
    // A HELD_ITEM_ONLY spell's weapon (orig: 0x0080C790): the wielded weapon it goes on, 0 for none (the cast waits for
    // a click); nullopt when END_BOUND_TRADEABLE asks first.
    std::optional<std::uint64_t> heldItemTarget(const client::Session& session, const SpellInfo& info, bool confirmed);
    bool castOnHeldItem(client::Session& session, world::PlayerController* player, const SpellInfo& info,
                        const UnitState& me, const std::optional<ItemCast>& item);
    // pressItemTarget()'s click (orig: 0x005210D0): the item checks, then the cast sent with the item as its target.
    void targetItem(client::Session& session, world::PlayerController* player, std::uint64_t guid, ItemClick how);
    // 0x005210D0's checks for an enchanting effect `index` on `item`; true: the click is refused or waits.
    bool refuseEnchantTarget(client::Session& session, const SpellInfo& info, std::size_t index,
                             const object::Object& item, ItemClick how);
    [[nodiscard]] std::optional<db::RecordView> enchantmentRow(std::uint32_t id) const;
    [[nodiscard]] bool wrongEnchantTarget(const SpellInfo& info, std::size_t index, std::uint32_t entry) const;
    bool askBeforeEnchant(const client::Session& session, std::uint32_t effect,
                          const std::optional<db::RecordView>& mine, const object::Object& item);
    [[nodiscard]] bool addsSecondUseSpell(const db::RecordView& mine, const net::ItemStats& stats,
                                          const object::Object& item) const;
    // ... for a prospecting (127) or milling (158) effect `index`.
    bool refuseMillTarget(client::Session& session, const SpellInfo& info, std::size_t index,
                          const object::Object& item);
    // Item_IsSoulbound (orig: 0x00708520) and 0x00708B40 (bound and past the two hours another player may get it in).
    [[nodiscard]] bool soulbound(const client::Session& session, const object::Object& item) const;
    [[nodiscard]] bool boundForGood(const client::Session& session, const object::Object& item) const;
    void prompt(std::string event, std::vector<std::string> args, std::uint64_t item);
    // update()'s parts: the slot pressed this frame (turn to the target first when asked), our own spell events.
    void runPressed(client::Session& session, world::PlayerController* player, const Target& target);
    void ownSpellEvents(client::Session& session);
    void petEvent(client::Session& session, const client::SpellEvent& e, const SpellInfo* info);
    void failedEvent(client::Session& session, const client::SpellEvent& e, const SpellInfo* info);
    void interruptedEvent(client::Session& session, const client::SpellEvent& e);
    // cast()'s checks that report their own error: a spell that teaches one we know (ERR_SPELL_ALREADY_KNOWN_S), and
    // the reagents, tools and totems it needs. True: refused.
    bool refuseBusy(client::Session& session, const SpellInfo& info, const std::optional<ItemCast>& item,
                    std::uint32_t now);
    bool refuseRange(const SpellInfo& info, const UnitState& me, const CastTarget* to, std::uint32_t now);
    bool refuseKnown(const client::Session& session, const SpellInfo& info, const std::optional<ItemCast>& item,
                     std::uint32_t now);
    bool refuseItems(client::Session& session, const SpellInfo& info, const UnitState& me,
                     const std::optional<ItemCast>& item, std::uint32_t now);
    // The request itself, once every check passed: stand up, send, start the global cooldown.
    void send(client::Session& session, const world::PlayerController* player, const SpellInfo& info,
              const UnitState& me, const net::SpellTargets& targets, const std::optional<ItemCast>& item);
    // A missile trajectory for `info` cast by our mover (missile_trajectory.hpp), or nullopt when the client would
    // cancel the cast: the active mover is not the caster.
    std::optional<Trajectory> trajectory(const client::Session& session, const world::PlayerController* player,
                                         const SpellInfo& info, std::uint64_t caster);
    // A pet bar press the client casts itself, with the pet as the caster (CMSG_PET_CAST_SPELL), instead of sending
    // CMSG_PET_ACTION: a spell of the unit we drive, or one with AttributesEx4 0x20. False when the press is not one.
    bool castPetSpell(client::Session& session, const world::PlayerController* player, std::size_t slot,
                      const Target& target);
    // Where a missile leaves the unit drawn as `unit` (orig: 0x006FCD60's $AIM, else 0x0071A720 then 0x00720BF0).
    glm::vec3 missileSource(std::uint32_t unit, const SpellInfo& info, const glm::vec3& position, float facing) const;
    // The client's message for a refusal of `spell`.
    std::string refusal(std::uint8_t result, const SpellInfo& spell) const;
    // The message for an item refusal, with what it names (the client's formatter 0x00808200).
    std::string itemRefusal(const ItemRefusal& refusal, client::Session& session) const;
    // We and the target as the rules see us; the aura lists live in m_selfAuras/m_targetAuras.
    UnitState self(const client::Session& session, const world::PlayerController* player);
    // What the spell modifiers read of us: the class's spell family and the modifier tables.
    UnitState modifierCaster(const client::Session& session) const;
    std::optional<CastTarget> castTarget(const client::Session& session, const Target& target);
    void updateSlots(const client::Session& session, const world::PlayerController* player, const Target& target);
    void updateForms(const client::Session& session, const UnitState& me);
    // ms of cooldown left on `spellId` used through `item` (an entry, or 0) - its own, its category's, the global
    // one - and the whole of it. One waiting for its SMSG_COOLDOWN_EVENT is {1, 1}, as the client reports it.
    std::pair<std::uint32_t, std::uint32_t> cooldown(const client::Session& session, std::uint32_t spellId,
                                                     std::uint32_t now, std::uint32_t item = 0) const;
    // The same walk on the pet's list, including the haste-scaled global cooldown of 0x00805D70.
    std::tuple<std::uint32_t, std::uint32_t, bool> petCooldown(const client::Session& session, std::uint32_t spellId,
                                                               std::uint32_t now) const;
    static std::uint32_t petGlobalCooldown(const client::Session& session, const SpellInfo& info, const UnitState& me);
    // Our cast went off: the cooldowns the client starts itself (client::StartedCooldown).
    void startCooldown(client::Session& session, const SpellInfo& info, const client::SpellEvent& go);
    // A cast by our minion went off: the same entry on the pet's list (0x0080FC4C -> 0x00805B10 with flag 1).
    void startPetCooldown(client::Session& session, const SpellInfo& info, const client::SpellEvent& go);
    // What fits in a slot for this spell, cached: the name never changes, and the font is the HUD's one.
    const std::string& label(const ui::Font& font, const SpellInfo& info) const;
    // A unit's auras as rows of icons from (x, y) down, `perRow` to a row, left-aligned or (alignRight)
    // ending at x, each with its stack count and the time it has left.
    void drawAuras(ui::Draw2d& draw, const ui::Font& font, IconCache& icons,
                   const std::flat_map<std::uint8_t, client::Aura>& auras, float x, float y, bool alignRight,
                   std::size_t perRow) const;

    Spellbook m_book;
    std::optional<std::size_t> m_pressed;
    std::optional<std::size_t> m_petPressed;     // a pet bar slot (0..9) pressed since the last update()
    std::optional<std::uint32_t> m_pressedSpell; // pressSpell()
    struct PressedItem {
        net::ItemPlace place;
        std::string refusal;
    };
    std::optional<PressedItem> m_pressedItem; // pressItem()
    struct PendingBind {
        net::ItemPlace place;
        std::string refusal;
        Target target;
    };
    std::optional<PendingBind> m_pendingBind; // USE_BIND_CONFIRM's item (T-0368)
    std::vector<std::string> m_uiEvents;      // events for GameUi to fire
    struct PressedItemTarget {
        std::uint64_t guid = 0;
        ItemClick how = ItemClick::Click;
    };
    std::optional<PressedItemTarget> m_pressedItemTarget; // pressItemTarget()
    std::uint64_t m_enchantItem = 0;                      // enchantItem()
    std::optional<ItemPrompt> m_itemPrompt;               // takeItemPrompt()
    std::vector<CastFailure> m_castFailures;              // takeCastFailures()
    std::optional<std::uint32_t> m_macroPressed;          // a macro slot's macro id, for takeMacro()
    std::optional<std::uint32_t> m_targeting;             // a ground spell waiting for castAt()
    std::optional<ItemCast> m_targetingItem;              // ... and the item it is cast through, if any
    // The page (1..6) and our form's bonus bar (GetBonusBarOffset), from the last update().
    const db::DbcStore<db::schema::SpellShapeshiftForm>* m_forms = nullptr;
    // For the item checks and their messages (checkItems, itemRefusal), and an item's on-use enchantment.
    const db::DbcStore<db::schema::Item>* m_items = nullptr;
    const db::DbcStore<db::schema::SpellItemEnchantment>* m_enchantments = nullptr;
    const db::DbcStore<db::schema::SkillLine>* m_skillLines = nullptr; // MIN_SKILL's skill name
    const db::DbcStore<db::schema::ItemSubClass>* m_subClasses = nullptr;
    const db::DbcStore<db::schema::ItemSubClassMask>* m_subClassMasks = nullptr;
    const db::DbcStore<db::schema::ChrClasses>* m_classes = nullptr;
    const db::DbcStore<db::schema::Vehicle>* m_vehicles = nullptr;             // a trajectory's aim (Vehicle.dbc flags)
    const db::DbcStore<db::schema::ItemDisplayInfo>* m_itemDisplays = nullptr; // an item slot's icon
    // An item slot's icon path by item entry (Item.dbc's display -> ItemDisplayInfo's InventoryIcon), cached.
    const std::string& itemIcon(std::uint32_t entry) const;
    mutable std::unordered_map<std::uint32_t, std::string> m_itemIcons;
    int m_page = 1, m_bonusOffset = 0;
    // ActionButton_UpdateUsable and the range dot: per action slot, from the last update().
    std::array<SlotState, net::kActionButtons> m_slotState{};
    std::vector<ui::ShapeshiftFormState> m_formState; // per spellBook().forms entry
    // spellBook()'s cache and the known spells it was built from.
    mutable ui::SpellBook m_spellBook;
    mutable std::vector<std::uint32_t> m_spellBookKnown;
    mutable bool m_spellBookBuilt = false;
    std::vector<std::uint32_t> m_selfAuras, m_targetAuras;
    bool m_faceTarget = false;
    const world::World* m_world = nullptr;             // setWorld
    std::minstd_rand m_random{std::random_device{}()}; // the trajectory's spread (the client's CRandom)
    bool m_attackToggle = false;
    bool m_spellEnchantPressed = false; // pressSpellEnchant()
    bool m_heldConfirmed = false;       // cast()'s weapon spell after "spellenchant"

    // The global cooldowns we started, by start recovery category (133 for nearly everything).
    struct Running {
        std::uint32_t start = 0, duration = 0;
    };
    std::unordered_map<std::uint32_t, Running> m_gcd, m_petGcd;
    std::uint32_t m_lastCast = 0, m_lastCastAt = 0; // to take a refused cast's GCD back

    // How our last cast ended, for the cast bar's last moment (CastingBarFrame's flash and fade).
    struct Ending {
        std::uint32_t spellId = 0, at = 0;
        bool success = false;
        std::string text; // the failure's words
    };
    std::optional<Ending> m_ending;
    // The red line at the top: the newest last, each fading after a while.
    struct Error {
        std::string text;
        std::uint32_t at = 0;
    };
    std::vector<Error> m_errors;
    std::function<void(std::string)> m_errorSink;
    std::uint32_t m_now = 0;          // the clock of the last update(), for draw()
    std::uint32_t m_enchantSpell = 0; // "spellenchant"'s spell (orig: 0x00BD08E0)
    // draw()'s reusable storage, so a frame allocates nothing once the labels are known.
    mutable std::unordered_map<std::uint32_t, std::string> m_labels;
};

} // namespace ow::app
