#pragma once

// The interim in-world HUD (T-0122, T-0123): what we target, what we are fighting and how it is
// doing. Click a unit (or Tab through the enemies in reach) to target it; the server is told
// (CMSG_SET_SELECTION). Hold the right mouse button on a hostile unit to attack it (CMSG_ATTACKSWING
// while held, CMSG_ATTACKSTOP on release). Drawn over the world with the front end's 2D layer: our
// own frame and the target's (name, level, health, power), a ring at the target's feet, names over
// the units the client names by default, and the damage text over whoever was hit.
//
// It is a stand-in for the client's own FrameXML (PlayerFrame, TargetFrame,
// CombatText, nameplates; T-0113/T-0114) and is meant to be deleted with it - keep it small. The
// targeting rules themselves (ow/app/targeting.hpp) are the client's and stay.

#include "ow/app/click_to_move.hpp"
#include "ow/app/hud_text.hpp"
#include "ow/app/spell_bar.hpp"
#include "ow/app/targeting.hpp"
#include "ow/core/cvar.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/net/chat.hpp"        // net::ChatType
#include "ow/net/death.hpp"       // net::ResurrectRequest
#include "ow/net/login_state.hpp" // net::ForcedReaction
#include "ow/ui/draw2d.hpp"
#include "ow/ui/game_world.hpp" // ui::FollowEvent
#include "ow/ui/text_field.hpp"
#include "ow/ui/unit_names.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/spell_shadow.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming) SDL's public event types.
union SDL_Event;
struct SDL_KeyboardEvent;
struct SDL_MouseButtonEvent;
// NOLINTEND(readability-identifier-naming)

struct SDL_Cursor;

namespace ow::client {
class Session;
}
namespace ow::core {
class CVar;
}
namespace ow::db {
class Database;
}
namespace ow::object {
class Object;
}
namespace ow::vfs {
class FileSystem;
}
namespace ow::world {
class PlayerController;
struct PlayerInput;
class World;
} // namespace ow::world

namespace ow::app {

class Scene; // scene.hpp

class ObjectPresenter;

// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding) one per session; members grouped by what they do
class Hud {
public:
    // Frees an SDL cursor (the targeting cursors).
    struct CursorDeleter {
        void operator()(SDL_Cursor* cursor) const;
    };

    static std::expected<std::unique_ptr<Hud>, std::string> create(const gx::Device& device, vk::Format colorFormat,
                                                                   const vfs::FileSystem& fs, const db::Database& db);
    ~Hud();
    Hud(const Hud&) = delete;
    Hud& operator=(const Hud&) = delete;
    Hud(Hud&&) = delete;
    Hud& operator=(Hud&&) = delete;

    // One SDL event while in the world: clicks and Tab target, the right button attacks, Escape
    // clears the target. False when the event is not the HUD's (Escape with nothing targeted: the
    // app's own meaning).
    bool handle(const SDL_Event& event);
    // Drawn (--interim-hud) or not: under FrameXML (game_ui.hpp, T-0326) the HUD still targets, attacks and
    // takes the action keys, but draws nothing and leaves chat to the frames (no interim chat box).
    void setDrawn(bool drawn) { m_drawn = drawn; }
    // The autoLootDefault CVar a loot right-click reads (the UI's registry; null: off). Must outlive the HUD's use.
    void setAutoLootDefault(const core::CVar* cvar) { m_autoLootDefault = cvar; }
    // The autoInteract CVar ("click-to-move"): with it on, a right-click on a corpse or an NPC out of reach walks
    // there first (null: off, the client's default).
    void setAutoInteract(const core::CVar* cvar) { m_autoInteract = cvar; }
    void setStopAutoAttackOnTargetChange(const core::CVar* cvar) { m_stopOnTargetChange = cvar; }
    void setAutoRangedCombat(const core::CVar* cvar) { m_autoRangedCombat = cvar; }
    // The names over units as the client writes them (T-0373), drawn while the HUD itself is not: FrameXML's
    // world, its CVars (UnitName*) and its GlobalStrings.
    void setUnitNames(const ui::GameWorld* world, const core::CVarRegistry& cvars, ui::UnitNameStrings strings);
    // The autoStand CVar: a sitting player who loots stands up; with it off the loot is refused
    // (ERR_LOOT_NOTSTANDING). Null (no FrameXML) is the default, on.
    void setAutoStand(const core::CVar* cvar) { m_autoStand = cvar; }
    // Once per frame before the player moves: click-to-move's step (it turns the player and holds `input`'s
    // forward key), and the interaction it walked to once we stand there. Our own movement keys, a turn with the
    // mouse, a knockback or a teleport end the walk. docs/re/click-to-move.md.
    void clickToMove(client::Session& session, world::PlayerController& player, world::PlayerInput& input);
    [[nodiscard]] bool clickToMoving() const { return m_clickToMove.active(); }
    // FollowUnit("unit") (orig: Script_FollowUnit 0x005224C0): `found` is the unit the text named, as a token
    // or by name (ui::resolveUnit, ui::unitByName; 0 or empty for none). Errors at once; the follow
    // (click-to-move action 3) starts at the next clickToMove.
    void follow(client::Session& session, std::string_view text, std::optional<std::uint64_t> found);
    // AUTOFOLLOW_BEGIN and AUTOFOLLOW_END since the last call, in order.
    [[nodiscard]] std::vector<ui::FollowEvent> takeFollowEvents() { return std::exchange(m_followEvents, {}); }
    // Presses Tab once from the code (--tab-after, for unattended captures).
    void pressTab() { m_tabPressed = true; }
    // Starts attacking `guid` from the code, and keeps attacking it (--attack-after, for
    // unattended captures: kill a creature without a mouse).
    void pressAttack(std::uint64_t guid) {
        m_attackPressed = guid;
        m_rightDown = true;
    }
    // Starts attacking the nearest attackable unit from the code.
    void pressAttackNearest() { m_attackNearest = true; }
    // --loot-after: a right-click on the nearest corpse we may loot (rightClickLoot), as a player would.
    void pressLootNearest() { m_lootNearest = true; }
    // --interact-after: a right-click on the nearest unit named `name` (talking to an NPC), as a player would.
    void pressInteract(std::string name) { m_interactName = std::move(name); }
    // T-0374 test-only: right-click the object with this guid, as a picked game object would be.
    void pressInteractGuid(std::uint64_t guid) { m_interactGuid = guid; }
    void pressReleaseSpirit() { m_releaseSpirit = true; }
    // Shift+mouse wheel: the action bar's previous (-1, wheel up) or next (+1) page.
    void stepActionPage(int direction) { m_spellBar->stepPage(direction); }
    // The X key: sit down when standing, stand up otherwise (--sit-after, unattended).
    void pressSitStand() { m_sitStandPressed = true; }
    // A spell from the spellbook (--cast-spell-after) and a pet bar slot (--pet-action-after), from the code.
    void castSpell(std::uint32_t spellId) { m_spellBar->pressSpell(spellId); }
    // CastSpellByName and the spellbook's click: cast now, as the client's Spell_C_CastSpell does inside the Lua call,
    // so the same call's UseContainerItem already finds the spell waiting for an item. Without a scene (setScene) it
    // waits for the next update().
    void castSpellNow(client::Session& session, std::uint32_t spellId);
    // The scene whose player casts from the UI (non-owning; it outlives the HUD's frames).
    void setScene(Scene* scene) { m_scene = scene; }
    // The WMOAreaTable key of the interior group the scene's player stands in; nullopt outdoors or without a scene.
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> zoneKey() const;
    // A left click at fractions (0..1) of the last frame's extent, as a mouse click would be.
    void clickAt(float x, float y) { m_click = std::pair{x * m_width, y * m_height}; }
    // The mouse moved to fractions of the window, as a motion event would (--hover-after).
    void hoverAt(float x, float y) {
        m_mouseX = x * m_width;
        m_mouseY = y * m_height;
        m_mouseMoved = true;
    }
    // A whole right click (press and release, no drag) at fractions of the window (--right-click-after): a unit
    // there takes it, else the ground (a place to walk to with autoInteract on).
    void rightClickAt(float x, float y) { m_rightClick = m_rightRelease = std::pair{x * m_width, y * m_height}; }
    void pressPetSlot(std::size_t slot) { m_spellBar->pressPetSlot(slot); }
    // Presses action slot `slot` (0: the "1" key) from the code (--cast-every). With nothing
    // targeted it targets the nearest attackable unit first, as --attack-after does.
    void pressSlot(std::size_t slot) {
        m_spellBar->pressSlot(slot);
        m_targetNearest = true;
    }

    // Chat, for the app and for an automated run: opens the box, sends what is in it, or says the
    // text straight away. `script` is the text of a command line (already prefixed).
    void openChat();
    bool chatOpen() const { return m_chatOpen; }
    void sendChat(client::Session& session); // Enter: the line goes to the server
    void cancelChat() {
        m_chatOpen = false;
        m_chatInput.clear();
    }
    static void say(client::Session& session, const std::string& text); // straight out, no box

    // Once per frame after the world moved: applies the frame's clicks and Tab presses, starts and
    // stops the attack, drops a target that is gone, and finds the unit under the mouse.
    void update(client::Session& session, world::PlayerController* player, const world::World& world,
                const ObjectPresenter& presenter, const world::Camera& camera);
    // After update: the circle a ground spell's targeting cursor shows on the world (World::setGroundCircle).
    [[nodiscard]] const std::optional<world::GroundCircle>& groundCircle() const { return m_groundCircle; }
    // The overlay, after the world was drawn into `frame`.
    void draw(const gx::FrameContext& frame, client::Session& session, const world::World& world,
              const ObjectPresenter& presenter, const world::Camera& camera);

    // The action keys, casts and spellbook (FrameXML's action and spell functions go through it; game_ui.hpp).
    [[nodiscard]] SpellBar& spellBar() { return *m_spellBar; }
    [[nodiscard]] const SpellBar& spellBar() const { return *m_spellBar; }
    // The spell bar's view of a unit (hostile, friendly), as update() builds the target's; IsActionInRange's unit.
    [[nodiscard]] SpellBar::Target spellTargetFor(const client::Session& session, std::uint64_t guid) const;
    [[nodiscard]] std::uint64_t target() const { return m_target; }
    // GameUI_TabTarget (0x00524FC0): `mode` is GameUI_TabFilter's (1 hostile, 0 any, 3 friendly, ...);
    // the Tab key asks for 1, the TargetNearest* Lua globals for 0..6.
    void tab(client::Session& session, bool reverse, int mode = 1);
    // TargetLastTarget/TargetLastEnemy/TargetLastFriend (0x00525D70 / 0x00525DF0 / 0x00525E50), called by
    // HudWorld's matching Lua globals through the same previous-target slots as GameUI_SetTarget.
    void targetLastTarget(client::Session& session);
    void targetLastEnemy(client::Session& session);
    void targetLastFriend(client::Session& session);
    // FrameXML's ClearTarget (Escape's TOGGLEGAMEMENU), or GameUI_ClearTarget(guid) when `guid` is set:
    // the latter clears only when that unit is the target (0x005241B0); true when there was one.
    // GameUI_SetTarget (orig: 0x00524BF0): TargetUnit, a swing's target, a click.
    void setTarget(client::Session& session, std::uint64_t guid);
    bool clearTarget(client::Session& session, std::uint64_t guid = 0) {
        if (guid != 0 && m_target != guid) {
            return false;
        }
        const bool had = m_target != 0;
        setTarget(session, 0);
        return had;
    }
    // Where we were at the last update (the controller's position, else our object's); none before that.
    [[nodiscard]] const std::optional<net::Vec3>& selfPosition() const { return m_selfPosition; }
    [[nodiscard]] std::uint64_t attackTarget() const { return m_attacking; }
    [[nodiscard]] std::uint64_t mouseOver() const { return m_mouseOver; }
    // True when we may swing at `o`: the client's CanAttack (0x00729740) from our side, plus Tab's
    // living-unit filter. The full two-unit rule is app::canAttack.
    bool canAttack(const object::Object& o, const client::Session& session) const;
    // GameUI_TabFilter (0x00518E40) for the TargetNearest* modes, from the active player's side.
    bool tabFilter(const object::Object& o, const client::Session& session, int mode) const;
    // How we react to `o` (kReaction*): the viewer's side, as the client colours and filters.
    int reactionOf(const object::Object& o, const client::Session& session) const;
    // A view into the session's name cache (stable while the session lives): drawn every frame, never copied.
    static std::string_view nameOf(const object::Object& o, client::Session& session);
    // How `unit` reacts to `other` (kReaction*; orig CGUnit_C::UnitReaction 0x007251C0): itself friendly, the
    // player through reactionOf (forced reactions first), anyone else by the faction-template test alone.
    // A game object reacts as its creator, else by GAMEOBJECT_FACTION (0x0070EDD0).
    int reaction(const object::Object& unit, const object::Object& other, const client::Session& session) const;
    // Takes the session's forced reactions (SMSG_SET_FORCED_REACTIONS) when they changed: every frame, and before
    // the session's own reaction lookups (the quest givers', which run as the packet is handled).
    void syncForcedReactions(const client::Session& session);
    [[nodiscard]] const Factions& factions() const { return m_factions; }

private:
    // handle()'s parts: a mouse button pressed and released, a key pressed (the chat line's own while it is open).
    bool mouseDown(const SDL_MouseButtonEvent& button);
    bool mouseUp(const SDL_MouseButtonEvent& button);
    bool keyDown(const SDL_KeyboardEvent& key);
    void chatKey(const SDL_KeyboardEvent& key);
    // Death, ghost, the resurrect answers and the sit/stand key, from update().
    void updateLife(client::Session& session);
    void updateTargeting(client::Session& session, world::PlayerController* player, const world::World& world,
                         const world::Camera& camera);
    // After updateSelection: the spell bar's update and the ground-targeting cursor, which needs the pick's m_lastPick.
    void updateTargetingCursor(client::Session& session, world::PlayerController* player, const world::World& world,
                               const world::Camera& camera);
    void updateSelection(client::Session& session, world::PlayerController* player, const world::World& world,
                         const ObjectPresenter& presenter, const world::Camera& camera);
    void updateCombat(client::Session& session, world::PlayerController* player, const world::World& world,
                      const ObjectPresenter& presenter, const world::Camera& camera);
    void updateSpellBar(client::Session& session, world::PlayerController* player);
    void showTargetingCursor(std::optional<PlaceState> state);
    // A macro slot was pressed: its lines in order, as the client's chat box runs them (T-0195, macro.hpp).
    void runMacro(client::Session& session, world::PlayerController* player, std::uint32_t id);
    static std::uint64_t unitNamed(client::Session& session, std::string_view name);
    // The spell bar's view of our target (hostile, friendly), as update() builds it.
    SpellBar::Target spellTargetOf(const client::Session& session) const { return spellTargetFor(session, m_target); }
    // The auto-ranged-combat switch (orig: 0x006D71E0, CGPlayer_C_StartAttack 0x006E4950's part, the tick 0x006E2BE0,
    // CGPlayer_C_OnCancelCombat 0x006E1660's part, 0x006CF2A0; docs/re/action-bar.md "Auto-repeat").
    [[nodiscard]] std::uint32_t rangedAttackSpell(const client::Session& session) const;
    void armAutoCombat(client::Session& session, const object::Object& target);
    void tickAutoCombat(client::Session& session, world::PlayerController* player);
    void cancelAutoCombat(client::Session& session);
    void disarmAutoCombat(client::Session& session);

    explicit Hud(const gx::Device& device);

    // The unit or game object whose model box the ray through pixel (x, y) enters first; 0 for none.
    // orig: the client's world pick takes any object with a model, and a game object's +0xB0 is its use handler.
    std::uint64_t objectAt(float x, float y, const client::Session& session, const world::World& world,
                           const ObjectPresenter& presenter, const world::Camera& camera) const;
    // Starts attacking (or stops): turns the character to face the target, as the client does
    // before it asks the server for a swing.
    // `face`: turn to it at once (the interim attack); the client's right-click turns at its rate (rightClickAttack).
    void attack(client::Session& session, world::PlayerController* player, const object::Object& target,
                bool face = true);
    // A right-click on a unit we can attack with autoInteract on (orig: CGUnit_C_OnRightClick 0x00731260 ->
    // 0x006E4950(guid, 0, silent) and 0x0072EE20): within the melee range the swing goes out and we turn to the
    // unit (click-to-move action 2); beyond it no swing, and we walk to where it stands (action 10, or 11 for the
    // ranged auto attack) and start the fight on arrival.
    void rightClickAttack(client::Session& session, world::PlayerController* player, const world::World& world,
                          const object::Object& target);
    // A right-click on a game object (orig: CGGameObject_C_Use 0x0070F680): its type handler's reach test either
    // sends CMSG_GAMEOBJ_USE and 0x481, or says ERR_USE_TOO_FAR and walks there with action 7.
    void rightClickGameObject(client::Session& session, world::PlayerController* player, const object::Object& target);
    // CGGameObject_C_Use's check and send, also run when action 7 arrives. False when the object is gone.
    bool useGameObject(client::Session& session, world::PlayerController* player, const object::Object& target);
    // A right-click on the ground with autoInteract on (orig: GameUI_OnWorldClick 0x00527360 -> 0x0072B6D0): walk
    // there (click-to-move action 4).
    void walkToPlace(client::Session& session, const world::PlayerController* player, const glm::vec3& place);
    // The right click released over the world this frame, when no unit took it: a place to walk to (walkToPlace).
    void rightClickGround(client::Session& session, const world::PlayerController* player, const world::World& world,
                          const ObjectPresenter& presenter, const world::Camera& camera);
    // Whether the client's attack start (0x006E4950) refuses the swing from `from`: mounted and out of `reach`
    // (the melee range, or the ranged auto attack's).
    [[nodiscard]] static bool startAttackRefused(const object::Object& self, const object::Object& target,
                                                 const glm::vec3& from, std::uint32_t now, float reach);
    void stopAttack(client::Session& session);
    // Asks for the swing again while the server refuses it (we are still walking into reach).
    void retryAttack(client::Session& session, world::PlayerController* player);
    // A right-click on a corpse we may loot or skin, or an NPC we may talk to (client::unitInteraction says Loot,
    // Skin, Gossip, ...): CMSG_LOOT within loot range, with the auto-loot flag; the skinning spell (rightClickSkin);
    // the NPC is targeted and asked (CMSG_GOSSIP_HELLO / CMSG_QUESTGIVER_HELLO) within its reach + 4 yards. False
    // when the click is none of these (the attack/target path then takes it).
    bool rightClickInteract(client::Session& session, world::PlayerController* player, const object::Object& target);
    // Starts click-to-move to `target` (orig: 0x0072B4A0): the target must suit the action (an NPC is a unit, a
    // loot is dead, a game object is one) and we must be alive; beyond 80 yards it says ERR_AUTOFOLLOW_TOO_FAR.
    // `arrivalOverride` is action 7's previous reach (0x00CA11E8), which the client reads before writing the new
    // one. False when no walk began.
    bool walkTo(client::Session& session, const world::PlayerController* player, const object::Object& target,
                ClickToMoveAction action, std::optional<float> arrivalOverride = std::nullopt);
    // What click-to-move walked to, now that we stand there (orig: 0x0071B1E0): the loot or the NPC's hello,
    // without another range check.
    void arrived(client::Session& session, world::PlayerController* player, const ClickToMove::Arrival& arrival);
    // The follow FollowUnit asked for (orig: 0x0072B4A0 case 3 with 0x00729BD0): a friendly player of our faction
    // group who is not charmed; we alive, not stunned, not channelling. Each refusal is a game error.
    void startFollow(client::Session& session, const world::PlayerController& player, std::uint64_t guid);
    // Queues AUTOFOLLOW_END when click-to-move's follow ended since the last call (orig: 0x007272C0).
    void noteFollowEnd();
    void clickToMoveStep(client::Session& session, world::PlayerController& player, world::PlayerInput& input);
    void finishClickToMoveArrival(client::Session& session, world::PlayerController& player, bool moving);
    [[nodiscard]] std::optional<glm::vec3> clickToMoveTargetPosition(client::Session& session) const;
    // The skinning branch of a right-click (orig: 0x00731260): the spell for the creature's kind, the skill it
    // needs ("Requires Skinning 100"), then skinUnit. Nothing without a spell, and nothing for a player's corpse.
    void rightClickSkin(client::Session& session, world::PlayerController* player, const object::Object& self,
                        const object::Object& target);
    // orig: CGPlayer_C_SkinUnit 0x006D6F40 - casts `spell` on `target` within the spell's range, or without
    // `rangeCheck`; else walks there (click-to-move action 9). `setAutoLoot` (the click, not the arrival) takes this
    // click's auto-loot flag for the loot the cast opens.
    void skinUnit(client::Session& session, world::PlayerController* player, const object::Object& self,
                  const object::Object& target, std::uint32_t spell, bool rangeCheck, bool setAutoLoot);
    // The skinning spell we know for `target` (spell_rules.hpp skinSpell by the creature cache's type flags); 0 for
    // none. orig: 0x0053BCE0, a creature's half.
    [[nodiscard]] std::uint32_t skinSpellFor(client::Session& session, const object::Object& target) const;
    // orig: GameUI_AutoLootThisClick 0x00513700 - autoLootDefault, flipped while the AUTOLOOTTOGGLE modifier (shift
    // by default) is held.
    [[nodiscard]] bool autoLootThisClick() const;
    void gameError(client::Session& session, std::string_view key);
    [[nodiscard]] bool autoInteract(const client::Session& session) const;
    // A right-click (or the attack key) on `press`: loot a corpse or talk to an NPC, else attack, else target it.
    void rightClick(client::Session& session, world::PlayerController* player, const world::World& world,
                    std::uint64_t press);
    // Each update: our position for the NPC reach check (selfPosition), and the --interact-after / --loot-after
    // right-clicks when due.
    void updateInteractions(client::Session& session, world::PlayerController* player, const world::World& world);
    // pressLootNearest's right-click: the nearest unit whose right-click is a loot.
    void lootNearest(client::Session& session, world::PlayerController* player);
    // pressInteract's right-click: the nearest unit with that name (a GM teleport first when it is out of reach).
    void interactNamed(client::Session& session, world::PlayerController* player, const world::World& world);
    // Gives up on the current target: the server will not let us hit it.
    void refuseTarget(client::Session& session);
    // The damage text over `guid` (ours when 0) and over us, from the session's swings.
    void collectCombatText(client::Session& session);
    // The attackable unit nearest to us (for --attack-after); null when there is none in reach.
    const object::Object* nearestAttackable(const client::Session& session) const;

    // Our own life: "You are dead", the release prompt and a healer's offer.
    void drawLifeState(const client::Session& session);
    // The breath/fatigue/feign-death bars at the top (MirrorTimer1..3).
    void drawMirrorTimers(const client::Session& session);
    // The chat box: the last lines and the edit line.
    void drawChat(client::Session& session);

    void drawUnitFrame(float x, float y, const object::Object& o, client::Session& session, bool isTarget);
    void drawUnitNames(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                       const world::Camera& camera);
    void drawNames(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                   const world::Camera& camera);
    void drawSelectionRing(const object::Object& target, const client::Session& session, const world::World& world,
                           const ObjectPresenter& presenter, const world::Camera& camera);
    void drawCombatText(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                        const world::Camera& camera);
    void shadowed(const ui::Font& font, float x, float y, std::string_view text, glm::vec4 color, float scale = 1.0f);

    const gx::Device* m_device;
    std::unique_ptr<ui::Draw2d> m_draw;
    std::unique_ptr<IconCache> m_icons;                  // spell icons, kept in m_draw: declared after it
    std::unique_ptr<SpellBar> m_spellBar;                // the action keys, cast bars, auras (T-0126)
    bool m_casting = false, m_cancelCastPressed = false; // Escape stops a cast before it clears the target
    bool m_targetNearest = false;
    bool m_lootNearest = false; // pressLootNearest
    std::optional<net::Vec3> m_selfPosition;
    std::string m_interactName;          // pressInteract; cleared once done
    std::uint64_t m_interactGuid = 0;    // pressInteractGuid (T-0374 test-only)
    std::uint32_t m_interactRetryAt = 0; // the next try (session clock): the name cache, or after the teleport
    bool m_interactTeleported = false;
    std::uint32_t m_lootRetryAt = 0; // its second try, after teleporting next to the corpse (session clock) //
                                     // pressSlot: something to cast at
    ui::Font m_body;
    Factions m_factions;
    std::vector<net::ForcedReaction> m_forcedReactions; // what m_factions was last given
    TabTargeting m_tab;

    std::uint64_t m_target = 0, m_mouseOver = 0;
    // GameUI's three previous-target slots (0x00BD07B8, 0x00BD07C0, 0x00BD07C8), filled by GameUI_SetTarget.
    std::uint64_t m_lastTarget = 0, m_lastEnemy = 0, m_lastFriend = 0;
    std::uint64_t m_serverTarget = 0; // our UNIT_FIELD_TARGET as the server last sent it
    std::uint64_t m_attacking = 0;    // the unit we asked the server to hit (ours)
    std::uint32_t m_lastSwingAsk = 0; // client clock of the last CMSG_ATTACKSWING for it
    // How long we have been after this one, and how many swings actually landed on it: a target we
    // cannot reach (or that will not let us hit it) is given up on instead of chased for ever.
    // m_inReachSince is when we first got inside melee range, so the server's silence is measured
    // from there (asking again every kRetrySwingMs would otherwise push that moment away for ever).
    std::uint32_t m_attackStartedAt = 0;
    std::uint32_t m_hitsOnTarget = 0;
    std::uint32_t m_inReachSince = 0;
    float m_width = 0, m_height = 0;                  // the last frame's extent: clicks are picked against it
    bool m_drawn = true;                              // setDrawn
    const core::CVar* m_autoLootDefault = nullptr;    // setAutoLootDefault
    const core::CVar* m_autoInteract = nullptr;       // setAutoInteract
    const core::CVar* m_stopOnTargetChange = nullptr; // stopAutoAttackOnTargetChange
    const core::CVar* m_autoRangedCombat = nullptr;   // autoRangedCombat
    // The auto-ranged-combat switch (orig: player +0x1858 bits 2, 4, 8 and the idle-event tick 0x006E2BE0; T-0432).
    struct AutoCombat {
        bool armed = false;        // bit 2: the tick runs
        bool outOfMelee = false;   // bit 4: started (or switched) out of melee range
        bool leaveAtRange = false; // bit 8: disarm instead of shooting (StartAttack's third argument)
    };
    AutoCombat m_autoCombat;
    std::uint32_t m_combatCancelsSeen = 0;
    // g_clickToMoveGameObjectRange 0x00CA11E8: the game-object walk's reach, written after the walk starts and so
    // read by the next one (0x0072B730). Zero until a game object has been right-clicked.
    float m_gameObjectArrival = 0.0f;
    // setUnitNames: the client keeps one name entry per unit (PlayerName.cpp, the list 0x00AF46FC) and rebuilds its
    // text when marked dirty; openwow rebuilds a shown unit's text twice a second and when the mask changes.
    struct NameEntry {
        std::string text;
        int lines = 1;
        std::uint32_t mask = 0;
        std::uint32_t refreshAt = 0;
        bool seen = false;
    };
    const ui::GameWorld* m_nameWorld = nullptr;
    std::array<const core::CVar*, ui::unitname::kCVars.size()> m_nameCVars{};
    ui::UnitNameStrings m_nameStrings;
    std::unordered_map<std::uint64_t, NameEntry> m_names;
    ui::AttackPulse m_attackPulse;
    const core::CVar* m_autoStand = nullptr; // setAutoStand
    ClickToMove m_clickToMove;
    std::optional<ClickToMove::Arrival> m_arrived; // reached, done at the next stop that leaves us standing
    bool m_arrivedAutoLoot = false;                // the auto-loot flag of the click that started the walk
    bool m_wasMoving = false;                      // last frame's MovementFlags & 0xC010FF
    std::uint32_t m_teleportsSeen = 0;             // PlayerController::teleports() when the walk began
    std::optional<std::uint64_t> m_followAsked;    // FollowUnit's unit, started at the next clickToMove
    std::vector<ui::FollowEvent> m_followEvents;   // takeFollowEvents
    bool m_followRuns = false;                     // last frame's run while following (logged on a change)

    // A number or a word floating up from where a unit was hit.
    struct FloatingText {
        std::uint64_t guid = 0; // 0: over our own character
        std::string text;
        glm::vec4 color;
        std::uint32_t born = 0; // client clock
        float offset = 0.0f;    // pixels to start above the unit, so two numbers do not overlap
    };
    // The interim chat box: what has been said (the newest last, capped) and the line being typed.
    // Enter opens it, Enter again sends, Escape closes it (--interim-hud; else ChatFrame1, T-0329).
    static constexpr std::size_t kMaxChatLines = 40;
    void takeChat(client::Session& session);
    // The longest line the box takes, in bytes (the client's chat edit box takes 255).
    static constexpr std::size_t kMaxChatInput = 250;
    std::vector<ChatEntry> m_chat;
    ui::TextField m_chatInput{kMaxChatInput};
    bool m_chatOpen = false, m_sendChatPressed = false; // Enter while the box is open
    // Our own last lines are kept out of the object manager's way: the HUD needs the *name* of a
    // sender, which the packet does not carry for most types.
    static std::string_view nameOf(std::uint64_t guid, client::Session& session);

    std::vector<FloatingText> m_floating;
    // Units the server refused a swing against (--attack-after skips them and takes the next).
    std::set<std::uint64_t> m_refused;

    // Input collected by handle() for update(): a click is a press and release without dragging
    // (a drag turns the camera).
    float m_mouseX = -1, m_mouseY = -1;
    float m_pressX = 0, m_pressY = 0, m_dragged = 0;
    bool m_pressed = false;
    bool m_mouseMoved = false;    // since the last mouse-over pick
    std::uint32_t m_lastPick = 0; // client clock
    std::optional<std::pair<float, float>> m_click;
    std::optional<std::pair<float, float>> m_rightClick;   // a right press: start attacking
    std::optional<std::pair<float, float>> m_rightRelease; // a right click released without a drag: a place
    // The client's cursors while a ground spell waits for its place (showTargetingCursor): Interface\Cursor\Cast.blp
    // where it may go, UnableCast.blp where not; the system's crosshair if they cannot be read.
    std::unique_ptr<SDL_Cursor, CursorDeleter> m_castCursor, m_unableCastCursor, m_crosshair;
    std::optional<PlaceState> m_cursorState;           // what the cursor shows now; nullopt: the normal cursor
    std::optional<world::GroundCircle> m_groundCircle; // the circle under it (groundCircle)
    bool m_rightDown = false;
    bool m_attackChases = true; // the interim attack walks after its target; the client's right-click does not
    std::uint64_t m_attackPressed = 0;
    bool m_attackNearest = false;
    bool m_tabPressed = false, m_tabReverse = false, m_clearPressed = false;
    // Death and ghost: the keys of the buttons the client puts on the unit frame (see handle()).
    bool m_releaseSpirit = false, m_acceptResurrect = false, m_declineResurrect = false;
    bool m_sitStandPressed = false;
    bool m_releasePressed = false; // we asked the server to release our spirit
    std::optional<net::ResurrectRequest> m_resurrectRequest;
    // The three mirror timer frames: which timer each shows and its label, built when the timer
    // takes the frame (MirrorTimer_Show gives a new timer the first frame that is free).
    struct MirrorBar {
        std::optional<std::uint32_t> type;
        std::uint32_t spellId = 0;
        std::string label;
    };
    std::array<MirrorBar, net::kMirrorTimerTypes> m_mirrorBars;
    Scene* m_scene = nullptr; // setScene()
};

} // namespace ow::app
