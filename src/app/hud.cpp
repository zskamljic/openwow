#include "ow/app/hud.hpp"
#include "ow/app/scene.hpp"

#include "ow/app/icons.hpp"
#include "ow/app/macro.hpp"
#include "ow/app/online.hpp"
#include "ow/app/palette.hpp"
#include "ow/app/reaction.hpp"
#include "ow/client/interact.hpp"
#include "ow/client/session.hpp"
#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/gx/device.hpp"
#include "ow/net/unit_flags.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/object/skills.hpp"
#include "ow/object/unit.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <ranges>
#include <span>

namespace ow::app {
namespace {

namespace uf = net::uf;
using glm::vec4;
using palette::kBorder;
using palette::kGold;
using palette::kText;

constexpr vec4 kPanel{0.04f, 0.05f, 0.08f, 0.78f};
constexpr vec4 kBarBack{0.0f, 0.0f, 0.0f, 0.6f};
constexpr vec4 kHealth{0.0f, 0.8f, 0.0f, 1.0f};
constexpr vec4 kDead{0.5f, 0.5f, 0.5f, 1.0f};
// The panel behind the chat box.
constexpr vec4 kChatPanel{0.0f, 0.0f, 0.0f, 0.35f};
// Name and ring colours by reaction: hostile, unfriendly, neutral, friendly; friendly players blue.

// The power bar colours by UNIT_FIELD_BYTES_0 byte 3 (FrameXML's PowerBarColor): mana, rage, focus,
// energy, happiness, runes, runic power.
constexpr std::array kPowerColors{
    vec4{0.0f, 0.0f, 1.0f, 1.0f},  vec4{1.0f, 0.0f, 0.0f, 1.0f}, vec4{1.0f, 0.5f, 0.25f, 1.0f},
    vec4{1.0f, 1.0f, 0.0f, 1.0f},  vec4{0.0f, 1.0f, 1.0f, 1.0f}, vec4{0.5f, 0.5f, 0.5f, 1.0f},
    vec4{0.0f, 0.82f, 1.0f, 1.0f},
};
static_assert(std::size(kPowerColors) == kPowerTypes);

constexpr float kFrameW = 232, kFrameH = 64, kMargin = 16;
constexpr float kChatW = 420;      // the chat box's width; the action bar keeps clear of it
constexpr float kClickSlop = 4.0f; // pixels a press may move and still be a click, not a drag
// How far a click looks for the ground under the targeting cursor (our value: past any spell's range,
// with the camera's distance on top; the ray's box of triangles grows with it).
constexpr float kGroundClickRange = 150.0f;
constexpr std::uint32_t kPickMs = 100; // how stale the mouse-over may get while the mouse is still
constexpr int kRingSegments = 40;
// MirrorTimer.xml: 206x26 frames under the top edge from 96 px down, a 195x13 bar on half-black.
constexpr float kMirrorTop = 96, kMirrorFrameH = 26, kMirrorBarW = 195, kMirrorBarH = 13;
constexpr vec4 kMirrorBack{0.0f, 0.0f, 0.0f, 0.5f};
// How long a damage number stays up, how far it rises (pixels) and the fade at the end.
constexpr std::uint32_t kFloatMs = 1400;
constexpr float kFloatRise = 46.0f, kFadeStartMs = 700.0f;
// Numbers of several swings on one unit are stacked instead of drawn on top of each other.
constexpr float kFloatStack = 14.0f;
// How often we ask for a swing again while the server refuses it (we are walking into reach), and
// how long we keep asking while standing next to it before the server's silence counts.
constexpr std::uint32_t kRetrySwingMs = 500, kServerRefusalMs = 1500;
// UNIT_FIELD_FLAGS 0x00100000 (AzerothCore's UNIT_FLAG_TAXI_FLIGHT): click-to-move gives such a target up.
constexpr std::uint32_t kUnitFlagTaxiFlight = net::unit_flag::TaxiFlight;
constexpr std::uint32_t kUnitFlagStunned = net::unit_flag::Stunned;
// Close enough to ask for a swing (the server's own melee reach is about 5 yards), and close enough
// that the range cannot be the reason it will not fight (its reach grows with the target's size).
constexpr double kAskSwingRange = 6.0, kInReachForRefusal = 5.0;
// How long we keep after one target before deciding we cannot get at it (or that it will not let us).
constexpr std::uint32_t kReachTimeoutMs = 15000;

// How often a shown unit's name text is built again (the client rebuilds it when marked dirty).
constexpr std::uint32_t kNameRefreshMs = 500;

// The client's CGUnit_C_GetNamePosition 0x0071FEF0 for the units openwow can draw. A mount's M2 attachment 0x1D
// is read once per display (openwow draws no mount model); `drawn` is the M2 unit's attachment 0x12 this frame.
// orig: 0x0071FEF0 asks the unit's own model (+0xB4: the rider on a mount) for its name attachment, posed this frame
// (the renderer's unit name point: 0x1D on a rider, else 0x12); without a drawn model, 1.25 times the height
// estimate over the unit.
glm::dvec3 namePointFor(const object::Object& o, std::uint32_t now, const ui::GameWorld* nameWorld,
                        std::optional<glm::dvec3> drawn, bool self) {
    const auto pose = o.estimate(now);
    ui::UnitNamePointInput input{
        .position = glm::dvec3(pose.position.x, pose.position.y, pose.position.z),
        .modelHeight = nameWorld != nullptr ? ui::unitModelHeight(*nameWorld, o) : 0.0,
        .drawn = drawn,
    };
    if (self && !input.drawn && input.modelHeight == 0.0) {
        // No client data: keep the old estimate over our own head.
        input.modelHeight = 2.2 / 1.25;
    }
    return ui::unitNamePoint(input);
}
// UNIT_FIELD_FLAGS 0x2000000: not selectable at all (clicks pass through it).
constexpr std::uint32_t kNotSelectable = net::unit_flag::NotSelectable;

using object::isDead;
using object::isUnit;

// One of the client's cursors from its BLP (0x006163B0 reads Interface\\Cursor\\<name>.blp into a 32x32 image), with
// its hotspot at the top left, where the cursors point. Null when the file cannot be read.
std::unique_ptr<SDL_Cursor, Hud::CursorDeleter> loadCursor(const vfs::FileSystem& fs, std::string_view path) {
    const auto data = fs.read(path);
    auto blp = data ? formats::BlpFile::parse(*data) : std::unexpected(formats::BlpError{});
    auto image = blp ? formats::decodeImage(*blp) : std::unexpected(blp.error());
    if (!image || image->empty()) {
        log::warn("hud: cannot read the cursor {}", path);
        return nullptr;
    }
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
        SDL_CreateSurfaceFrom(static_cast<int>(image->width), static_cast<int>(image->height), SDL_PIXELFORMAT_RGBA32,
                              image->pixels.data(), static_cast<int>(image->width * 4)),
        &SDL_DestroySurface);
    if (!surface) {
        return nullptr;
    }
    return std::unique_ptr<SDL_Cursor, Hud::CursorDeleter>(SDL_CreateColorCursor(surface.get(), 0, 0));
}
} // namespace

Hud::Hud(const gx::Device& device) : m_device(&device) {}

Hud::~Hud() {
    if (m_draw) {
        m_draw->release(*m_device); // frames in flight may still read the 2D layer
    }
}

std::expected<std::unique_ptr<Hud>, std::string> Hud::create(const gx::Device& device, vk::Format colorFormat,
                                                             const vfs::FileSystem& fs, const db::Database& db) {
    std::unique_ptr<Hud> hud(new Hud(device));
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) {
        return std::unexpected(draw.error());
    }
    hud->m_draw = std::move(*draw);
    // The client's font: the HUD only runs online, which needs the client data mounted.
    const auto ttf = fs.read("Fonts\\FRIZQT__.TTF");
    if (!ttf || ttf->empty()) {
        return std::unexpected("hud: no font: cannot read Fonts\\FRIZQT__.TTF");
    }
    auto body = hud->m_draw->addFont(std::as_bytes(std::span(*ttf)), 15.0f);
    if (!body) {
        return std::unexpected(body.error());
    }
    hud->m_body = *body;
    gx::Uploader uploader(device);
    if (auto built = hud->m_draw->build(uploader); !built) {
        return std::unexpected(built.error());
    }
    hud->m_factions = Factions::load(db);
    hud->m_icons = std::make_unique<IconCache>(device, fs, *hud->m_draw);
    hud->m_spellBar = std::make_unique<SpellBar>(db, fs);
    hud->m_castCursor = loadCursor(fs, "Interface\\Cursor\\Cast.blp");
    hud->m_unableCastCursor = loadCursor(fs, "Interface\\Cursor\\UnableCast.blp");
    return hud;
}

// --- input -------------------------------------------------------------------------------------

bool Hud::mouseDown(const SDL_MouseButtonEvent& button) {
    if (button.button != SDL_BUTTON_LEFT && button.button != SDL_BUTTON_RIGHT) {
        return true;
    }
    m_pressed = true;
    m_pressX = button.x;
    m_pressY = button.y;
    m_dragged = 0;
    // The right button attacks: pressed on a hostile it starts, released it stops - the
    // vanilla "hold the button to attack" (Script_StartAttack / Script_StopAttack).
    if (button.button == SDL_BUTTON_RIGHT) {
        m_rightDown = true;
        m_rightClick = std::pair{button.x, button.y};
    }
    return true;
}

bool Hud::mouseUp(const SDL_MouseButtonEvent& button) {
    m_mouseMoved = true; // the mouse-over was off while the button was held
    if (button.button == SDL_BUTTON_RIGHT) {
        m_rightDown = false;
        // The world takes a right click on release, not after a drag (the camera's): a place to walk to.
        if (m_pressed && m_dragged <= kClickSlop) {
            m_rightRelease = std::pair{m_pressX, m_pressY};
        }
    }
    if (m_pressed && m_dragged <= kClickSlop && button.button == SDL_BUTTON_LEFT) {
        m_click = std::pair{m_pressX, m_pressY};
    }
    m_pressed = false;
    return true;
}

// While the chat line is open the keys are the line's, not the character's: that includes the
// movement keys, which main.cpp keeps out of the player by asking chatOpen().
void Hud::chatKey(const SDL_KeyboardEvent& key) {
    if (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER) {
        m_sendChatPressed = true;
    } else if (key.key == SDLK_BACKSPACE) {
        m_chatInput.backspace();
    } else if (key.key == SDLK_ESCAPE) {
        cancelChat();
    }
}

bool Hud::keyDown(const SDL_KeyboardEvent& key) {
    if (m_chatOpen) {
        chatKey(key);
        return true; // no Tab, no target, no attack while typing
    }
    if (m_drawn && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)) {
        openChat();
        return true;
    }
    switch (key.key) {
    case SDLK_TAB:
        m_tabPressed = true;
        m_tabReverse = (key.mod & SDL_KMOD_SHIFT) != 0;
        return true;
    // Death and ghost: our own stand-ins for the client's buttons. The client puts "Release
    // Spirit" on the unit frame and a spirit healer's "Accept"/"Decline" in a popup; there is no
    // frame yet (T-0114), so R releases, Y accepts and N declines - each only when it applies.
    case SDLK_R: m_releaseSpirit = true; return true;
    // X sits down and stands up again (the client's SITORSTAND binding); swimming, it is a crouch key
    // and sinks us instead (input.cpp), and the session refuses to sit while we swim.
    case SDLK_X: m_sitStandPressed = true; return true;
    case SDLK_Y: m_acceptResurrect = true; return true;
    case SDLK_N: m_declineResurrect = true; return true;
    default: break;
    }
    // 1..9, 0, -, =: the bar's buttons; with Shift, 1..6 and Up/Down: its pages.
    if (m_spellBar->key(key.key, (key.mod & SDL_KMOD_SHIFT) != 0, (key.mod & SDL_KMOD_CTRL) != 0)) {
        return true;
    }
    if (key.key == SDLK_ESCAPE && m_casting) { // the client's Escape stops a cast first...
        m_cancelCastPressed = true;
        return true;
    }
    if (key.key == SDLK_ESCAPE && m_target != 0) { // ... then clears the target
        m_clearPressed = true;
        return true;
    }
    return key.key != SDLK_ESCAPE;
}

bool Hud::handle(const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        m_mouseX = e.motion.x;
        m_mouseY = e.motion.y;
        m_mouseMoved = true;
        if (m_pressed) {
            m_dragged += std::abs(e.motion.xrel) + std::abs(e.motion.yrel);
        }
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: return mouseDown(e.button);
    case SDL_EVENT_MOUSE_BUTTON_UP: return mouseUp(e.button);
    case SDL_EVENT_TEXT_INPUT: {
        // Text goes to the chat box, which opens by itself - as in the client, where typing opens the
        // chat frame if it is closed. SDL gives a zero-terminated string.
        const std::string_view typed{e.text.text};
        if (typed.empty() || !m_drawn) {
            return true;
        }
        if (!m_chatOpen) {
            openChat();
        }
        m_chatInput.insert(typed);
        return true;
    }
    case SDL_EVENT_KEY_DOWN: return keyDown(e.key);
    default: return true;
    }
}

// The name to show for a sender: the packet carries one only for the types that have no name of
// their own, so the rest come from the name cache (which asks the server once per guid).
std::string_view Hud::nameOf(std::uint64_t guid, client::Session& session) {
    if (guid == session.playerGuid()) {
        return session.character().name;
    }
    if (const auto* n = session.playerName(guid)) {
        return n->name;
    }
    return {};
}

void Hud::openChat() {
    m_chatOpen = true;
    m_chatInput.clear();
}

// What a line means is net::parseChatCommand's business (it is the client's own command table that
// this stands in for, until the real chat frame arrives with T-0114); here we only turn the answer
// into the packet it asks for.
void Hud::say(client::Session& session, const std::string& text) {
    const auto command = net::parseChatCommand(text);
    if (!command) {
        return; // empty, or a "/w" without a name or a message: the client refuses those
    }
    switch (command->kind) {
    case net::ChatCommand::Kind::Say: session.say(command->text); break;
    case net::ChatCommand::Kind::Yell: session.say(command->text, net::ChatType::Yell); break;
    case net::ChatCommand::Kind::Whisper: session.whisper(command->target, command->text); break;
    case net::ChatCommand::Kind::Channel: {
        // "/1" is the first channel we joined, which only the server's join notice can tell us.
        const auto joined = session.joinedChannels();
        const auto index = static_cast<std::size_t>(command->channelIndex);
        if (index >= joined.size()) {
            log::debug("hud: we are not in channel {}", index + 1);
            return;
        }
        session.channel(joined[index], command->text);
        break;
    }
    case net::ChatCommand::Kind::Join: session.joinChannel(command->target); break;
    case net::ChatCommand::Kind::Leave: session.leaveChannel(command->target); break;
    }
}

void Hud::sendChat(client::Session& session) {
    const std::string line = m_chatInput.text();
    m_chatInput.clear();
    m_chatOpen = false;
    say(session, line);
}

void Hud::setTarget(client::Session& session, std::uint64_t guid) {
    if (guid == m_target) {
        return;
    }
    // GameUI_SetTarget (0x00524BF0): the outgoing target becomes the last one; a hostile incoming target
    // also becomes the last enemy, a friendly one the last friend (0x00BD07B8/C0/C8).
    m_lastTarget = m_target;
    if (const auto* o = guid != 0 ? session.objects().find(guid) : nullptr) {
        const auto* self = session.objects().find(session.playerGuid());
        if (self != nullptr && o->guid() != self->guid() && app::canAttack(m_factions, *self, *o, session)) {
            m_lastEnemy = guid;
        } else if (self != nullptr && (m_nameWorld != nullptr ? ui::canAssist(*m_nameWorld, *self, *o)
                                                              : reactionOf(*o, session) >= kReactionFriendly)) {
            m_lastFriend = guid;
        }
    }
    m_target = guid;
    session.setSelection(guid);
    log::debug("hud: target {:#x}", guid);
    // orig: GameUI_SetTarget 0x00524BF0 and the target clearers (ClearTarget 0x00526010, a click on nothing
    // 0x00527360, ...): no target stops the shooting; another one does with stopAutoAttackOnTargetChange.
    if (guid == 0 || (m_stopOnTargetChange != nullptr && m_stopOnTargetChange->getBool())) {
        session.stopAutoRepeat(true);
    }
    if (guid == 0) {
        stopAttack(session); // orig: GameUI_ClearTarget 0x005241B0 -> CGPlayer_C_OnCancelCombat
    }
}

std::uint64_t Hud::objectAt(float x, float y, const client::Session& session, const world::World& world,
                            const ObjectPresenter& presenter, const world::Camera& camera) const {
    if (m_width <= 0 || m_height <= 0 || x < 0 || y < 0) {
        return 0;
    }
    const Ray ray = screenRay(camera, x, y, m_width, m_height);
    std::uint64_t best = 0;
    double bestDistance = camera.farPlane;
    session.objects().forEach([&](const object::Object& o) {
        const bool unitObject = isUnit(o);
        const bool gameObject = o.type() == net::ObjectTypeId::GameObject;
        if ((!unitObject && !gameObject) || o.guid() == session.playerGuid() ||
            (unitObject && (o.u32(uf::UNIT_FIELD_FLAGS) & kNotSelectable) != 0)) {
            return;
        }
        const auto unit = presenter.unitOf(o.guid());
        const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
        if (!bounds) {
            return;
        }
        if (const auto d = rayBoxDistance(ray, *bounds); d && *d < bestDistance) {
            bestDistance = *d;
            best = o.guid();
        }
    });
    return best;
}

// The HUD's shortcut for "we may attack this": the client's CanAttack from the player's side (orig:
// 0x00729740, now shared with every unit via canAttack(factions, unit, target, session)). The dead
// check stays here: Tab's filter, not CanAttack, drops dead units (docs/re/targeting.md).
bool Hud::canAttack(const object::Object& o, const client::Session& session) const {
    const auto* self = session.objects().find(session.playerGuid());
    if ((self == nullptr) || o.guid() == self->guid() || !isUnit(o) || isDead(o)) {
        return false;
    }
    return app::canAttack(m_factions, *self, o, session);
}

// The attackable unit nearest to us, for --attack-after. The client's own pick would also need the
// unit under the mouse; nearest-to-us is enough to make an unattended run fight something.
const object::Object* Hud::nearestAttackable(const client::Session& session) const {
    // How far --attack-after looks for something to fight. It is generous on purpose: the point is
    // an unattended run, so it takes the nearest hostile it knows about and walks to it (melee reach
    // is about 5 yards, see PlayerController::setCombatTarget). Candidates the server has already
    // refused are skipped: our faction reaction is not the server's (T-0122), so a rabbit or a
    // turkey can look hostile here and be refused there, exactly as it would be in the client.
    constexpr double kReach = 700.0;
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr) {
        log::debug("hud: --attack-after, but we are not in the object manager yet");
        return nullptr;
    }
    const auto here = self->estimate(session.now()).position;
    const object::Object* best = nullptr;
    double bestSq = kReach * kReach;
    int units = 0;
    int refused = 0;
    session.objects().forEach([&](const object::Object& o) {
        if (!isUnit(o) || o.guid() == self->guid()) {
            return;
        }
        ++units;
        if (m_refused.contains(o.guid())) {
            ++refused;
            return;
        }
        if (!canAttack(o, session)) {
            return;
        }
        const auto p = o.estimate(session.now()).position;
        const double dx = p.x - here.x;
        const double dy = p.y - here.y;
        const double dz = p.z - here.z;
        if (const double sq = dx * dx + dy * dy + dz * dz; sq < bestSq) {
            bestSq = sq;
            best = &o;
        }
    });
    if (best != nullptr) {
        const auto at = best->estimate(session.now()).position;
        log::debug("hud: --attack-after: {} units in reach, {} refused by the server, nearest {:.1f} y: {:#x} at "
                   "({:.1f}, {:.1f}, {:.1f})",
                   units, refused, std::sqrt(bestSq), best->guid(), at.x, at.y, at.z);
    } else {
        log::debug("hud: --attack-after: {} units in reach, {} refused by the server, none attackable", units, refused);
    }
    return best;
}

// GameUI_TabFilter (0x00518E40) for the modes the TargetNearest* globals pass. The candidate's type is
// OBJECT_FIELD_TYPE's player bit (0x10), not UNIT_FIELD_FLAGS' PlayerControlled bit; party/raid use the
// session's group list (0x0052C680, 0x00512A00).
bool Hud::tabFilter(const object::Object& o, const client::Session& session, int mode) const {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr || !isUnit(o) || o.guid() == self->guid()) {
        return false;
    }
    switch (mode) {
    case 1: // hostile and alive; 2 adds the player bit
    case 2: {
        if (mode == 2 && !object::isPlayer(o)) {
            return false;
        }
        constexpr std::uint32_t kDeadDynamicFlag = 0x20;
        constexpr std::uint8_t kDeadStandState = 7;
        return canAttack(o, session) && (o.u32(uf::UNIT_DYNAMIC_FLAGS) & kDeadDynamicFlag) == 0 &&
               o.byte(uf::UNIT_FIELD_BYTES_1, 0) != kDeadStandState;
    }
    case 3: // friendly and living; 4 adds the player bit
    case 4: {
        if (mode == 4 && !object::isPlayer(o)) {
            return false;
        }
        if (static_cast<std::int32_t>(o.u32(uf::UNIT_FIELD_HEALTH)) < 1) {
            return false;
        }
        return m_nameWorld != nullptr ? ui::canAssist(*m_nameWorld, *self, o)
                                      : reactionOf(o, session) >= kReactionFriendly;
    }
    case 5: // party
    case 6: // group (no separate raid table yet: SMSG_GROUP_LIST's slots are both)
        return session.isGroupMember(o);
    default: // mode 0: any unit
        return true;
    }
}

void Hud::tab(client::Session& session, bool reverse, int mode) {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr) {
        return;
    }
    const auto selfTemplate = self->u32(uf::UNIT_FIELD_FACTIONTEMPLATE);
    const auto here = self->estimate(session.now());
    const glm::vec3 from(here.position.x, here.position.y, here.position.z);
    const auto collect = [&] {
        std::vector<TabCandidate> out;
        session.objects().forEach([&](const object::Object& o) {
            if (!tabFilter(o, session, mode)) {
                return;
            }
            const auto p = o.estimate(session.now()).position;
            if (auto c = tabCandidate(o.guid(), from, here.orientation, glm::vec3(p.x, p.y, p.z))) {
                out.push_back(*c);
            }
        });
        return out;
    };
    const auto valid = [&](std::uint64_t guid) {
        const auto* o = session.objects().find(guid);
        return o != nullptr && tabFilter(*o, session, mode);
    };
    if (const auto next = m_tab.next(reverse, session.now(), m_target, collect, valid, mode)) {
        if (const auto* o = session.objects().find(*next)) {
            log::debug("hud: tab -> {:#x} (mode {} template {} vs our {}, reaction {})", *next, mode,
                       o->u32(uf::UNIT_FIELD_FACTIONTEMPLATE), selfTemplate,
                       m_factions.reactionFromPlayer(selfTemplate, o->u32(uf::UNIT_FIELD_FACTIONTEMPLATE), session));
        }
        setTarget(session, *next);
    }
}

void Hud::targetLastTarget(client::Session& session) {
    // Script_TargetLastTarget (0x00525D70): the previous target comes back, or a lone target is cleared.
    if (m_lastTarget != 0) {
        setTarget(session, m_lastTarget);
    } else if (m_target != 0) {
        setTarget(session, 0);
    }
}

// The client's last-enemy/friend slots only retarget a unit it still knows (0x00525DF0, 0x00525E50).
void Hud::targetLastEnemy(client::Session& session) {
    if (m_lastEnemy != 0 && (session.objects().find(m_lastEnemy) != nullptr || session.isGroupMember(m_lastEnemy))) {
        setTarget(session, m_lastEnemy);
    }
}

void Hud::targetLastFriend(client::Session& session) {
    if (m_lastFriend != 0 && (session.objects().find(m_lastFriend) != nullptr || session.isGroupMember(m_lastFriend))) {
        setTarget(session, m_lastFriend);
    }
}

// Starting an attack: target it, turn to face it (the client sends MSG_MOVE_SET_FACING before the
// swing, which our mover does on the next frame) and ask the server for a swing. While we are out
// of reach the server refuses it, and we ask again as we walk closer - the client's auto-attack
// behaves the same way.
void Hud::attack(client::Session& session, world::PlayerController* player, const object::Object& target, bool face) {
    setTarget(session, target.guid());
    // orig: CGPlayer_C_StartAttack 0x006E4950 sends no swing while autoRangedCombat has a ranged auto attack to use:
    // the auto-ranged-combat tick swings in melee range and shoots beyond it (tickAutoCombat).
    const bool ranged = rangedAttackSpell(session) != 0;
    if (player != nullptr && face) {
        const auto& self = player->position();
        const auto at = target.estimate(session.now()).position;
        // World orientation: 0 = north (+x), growing towards +y (west) - the same angle the
        // movement packets carry, so atan2(y, x) is the facing.
        player->faceToward(static_cast<float>(std::atan2(at.y - self.y, at.x - self.x)));
        if (!ranged) {
            player->setCombatTarget(glm::dvec3(at.x, at.y, at.z));
        }
    }
    m_attacking = target.guid();
    m_attackChases = face && !ranged;
    m_lastSwingAsk = 0;
    m_attackStartedAt = session.now();
    m_hitsOnTarget = 0;
    m_inReachSince = 0;
    if (!ranged) {
        session.attack(target.guid());
        if (player != nullptr) {
            player->setAttacking(true); // 0x006E2610's RefreshAnimation: ready in this frame (Session::attack)
        }
    }
    armAutoCombat(session, target);
    const auto at0 = target.estimate(session.now()).position;
    const double away = (player != nullptr) ? glm::distance(player->position(), glm::dvec3(at0.x, at0.y, at0.z)) : 0.0;
    log::debug("hud: attacking {:#x} (entry {}, type {}, {:.1f} yards away)", target.guid(),
               target.u32(uf::OBJECT_FIELD_ENTRY), static_cast<int>(std::to_underlying(target.type())), away);
}

void Hud::stopAttack(client::Session& session) {
    cancelAutoCombat(session);
    if (m_attacking == 0) {
        return;
    }
    m_attacking = 0;
    session.stopAttack();
    log::debug("hud: stopped attacking");
}

// orig: ClickToMove_RangedAttackSpell 0x006D71E0: the ranged auto attack while autoRangedCombat is on, else 0.
std::uint32_t Hud::rangedAttackSpell(const client::Session& session) const {
    if (m_autoRangedCombat == nullptr || !m_autoRangedCombat->getBool()) {
        return 0;
    }
    return m_spellBar->rangedAutoAttack(session);
}

// orig: CGPlayer_C_StartAttack 0x006E4950's end: at a unit we may attack, the tick 0x006E2BE0 is armed (idle event 6,
// player +0x1858 | 2) and, out of melee range, +0x1858 | 4. At one we may not, a fight in progress is called off.
void Hud::armAutoCombat(client::Session& session, const object::Object& target) {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr) {
        return;
    }
    if (!canAttack(target, session)) {
        if (session.attacking()) {
            cancelAutoCombat(session);
        }
        return;
    }
    m_autoCombat.armed = true;
    const auto there = target.estimatedPosition(session.now());
    const auto here = self->estimatedPosition(session.now());
    const glm::vec3 delta{there.x - here.x, there.y - here.y, there.z - here.z};
    const float melee = client::lootRange(*self, target); // 0x0071B820: the melee range, as 0x004F5F40
    if (glm::dot(delta, delta) >= melee * melee) {
        m_autoCombat.outOfMelee = true;
    }
}

// orig: the tick 0x006E2BE0, once a frame while armed (the idle event): in melee range swing; else, unless already
// shooting, switch to the ranged auto attack (0x007FE140, STOP the melee swing) and shoot when the target is ahead,
// we neither move nor turn (movement flags & 0x33) and it is within the spell's range.
void Hud::tickAutoCombat(client::Session& session, world::PlayerController* player) {
    const auto* self = session.objects().find(session.playerGuid());
    const auto* target = m_target != 0 ? session.objects().find(m_target) : nullptr;
    if (!m_autoCombat.armed || self == nullptr || target == nullptr) {
        return;
    }
    const std::uint32_t ranged = rangedAttackSpell(session);
    if (ranged == 0) {
        session.setAutoRangedPending(0);
        return;
    }
    if (player == nullptr) {
        return; // no mover of ours to swing or shoot from
    }
    const auto there = target->estimatedPosition(session.now());
    const glm::vec3 delta = glm::vec3(there.x, there.y, there.z) - glm::vec3(player->position());
    const float distSq = glm::dot(delta, delta);
    const float melee = client::lootRange(*self, *target);
    if (distSq < melee * melee) {
        if (!session.attacking()) {
            session.attack(target->guid());
        }
        m_autoCombat.outOfMelee = false;
        return;
    }
    if (session.autoRepeat() != 0) {
        return;
    }
    if (!canAttack(*target, session)) {
        stopAttack(session); // orig: CGPlayer_C_OnCancelCombat
        return;
    }
    if (m_autoCombat.leaveAtRange) {
        disarmAutoCombat(session);
        return;
    }
    const auto range = m_spellBar->rangeTo(session, ranged, spellTargetFor(session, target->guid()));
    const float minRange = range ? range->min : 0.0f;
    const float maxRange = range ? range->max : 0.0f;
    if (distSq <= minRange * minRange && session.attacking()) {
        return;
    }
    if (session.attacking()) {
        session.stopAttack(); // orig: 0x006D5F70
    }
    if (session.autoRangedPending() == 0) {
        session.setAutoRangedPending(ranged);
        m_autoCombat.outOfMelee = true;
    }
    constexpr std::uint32_t kMovingOrTurning = 0x33; // forward, backward, turning left or right
    const float facing = player->orientation();
    const bool ahead = (std::cos(facing) * delta.x) + (std::sin(facing) * delta.y) > 0.0f;
    const bool still = (player->movementFlags() & kMovingOrTurning) == 0;
    if (ahead && still && distSq < maxRange * maxRange) {
        m_spellBar->castOn(session, player, ranged, spellTargetFor(session, target->guid()));
    }
}

// orig: CGPlayer_C_OnCancelCombat 0x006E1660's auto-ranged part: a pending switch is dropped, and the shooting stops
// when it is the ranged auto attack; then the tick is disarmed.
void Hud::cancelAutoCombat(client::Session& session) {
    if (session.autoRangedPending() != 0) {
        session.setAutoRangedPending(0);
        if (session.autoRepeat() == rangedAttackSpell(session)) {
            session.stopAutoRepeat(true);
        }
    }
    disarmAutoCombat(session);
}

// orig: 0x006CF2A0: no pending switch, the tick off, +0x1858 bits 2, 4 and 8 cleared.
void Hud::disarmAutoCombat(client::Session& session) {
    session.setAutoRangedPending(0);
    m_autoCombat = {};
}

// Asking again while we close the distance: the server refuses a swing it considers out of reach, so
// an attack that starts far away only begins once we are close. We therefore walk towards the target
// silently and only send swings once it is within kAskSwingRange - the client checks the same thing
// locally (CGUnit_C::MeleeAttack) instead of asking and being refused. The walk itself is the player
// controller's (setCombatTarget).
void Hud::retryAttack(client::Session& session, world::PlayerController* player) {
    // The client's attack asks once and leaves the rest to the server; the walking, asking and giving up below are
    // the interim attack's.
    if (m_attacking == 0 || !m_attackChases) {
        return;
    }
    const auto* target = session.objects().find(m_attacking);
    if (target == nullptr) {
        stopAttack(session);
        if (player != nullptr) {
            player->setCombatTarget(std::nullopt);
        }
        return;
    }
    const auto now = session.now();
    const auto at = target->estimate(now).position;
    double away = 0.0;
    if (player != nullptr) {
        player->setCombatTarget(glm::dvec3(at.x, at.y, at.z));
        away = glm::distance(player->position(), glm::dvec3(at.x, at.y, at.z));
    }
    // Giving up. Two ways to be stuck: we cannot walk to it (a fence, a building, water we cannot
    // swim in) or we are next to it and the server still will not let the swings land. Either way
    // waiting longer helps nobody, so we pick the next one.
    if (now - m_attackStartedAt > kReachTimeoutMs && (m_hitsOnTarget == 0 || away > kAskSwingRange)) {
        log::debug("hud: giving up on {:#x} after {:.1f}s ({} swings landed, {:.1f} y away)", m_attacking,
                   (now - m_attackStartedAt) / 1000.0, m_hitsOnTarget, away);
        refuseTarget(session);
        return;
    }
    // Standing next to it and the server has still not started the fight after a moment: it answered
    // SMSG_ATTACKSTOP, which is what it sends for a target it will not let us hit (see AC's
    // Unit::_IsValidAttackTarget). Nothing about that target is going to change. (Measured from when
    // we *reached* it, not from the last ask - asking again every half second would keep pushing that
    // moment away for ever, which is how this got stuck in the first place.)
    if (away <= kInReachForRefusal) {
        if (m_inReachSince == 0) {
            m_inReachSince = now;
        }
        if (!session.attacking() && now - m_inReachSince >= kServerRefusalMs) {
            log::debug("hud: the server will not fight {:#x} at {:.1f} y, moving on", m_attacking, away);
            refuseTarget(session);
            return;
        }
    } else {
        m_inReachSince = 0;
    }
    if (away > kAskSwingRange) {
        return; // still walking over there; nothing to ask yet
    }
    if (now < m_lastSwingAsk + kRetrySwingMs) {
        return;
    }
    m_lastSwingAsk = now;
    session.attack(m_attacking);
    log::debug("hud: asking for a swing at {:#x} ({:.1f} y)", m_attacking, away);
}

// The damage text. The client's CombatText floats up from the victim's middle for a moment; we do
// the same, in the draw() pass, from what the session collected here.
void Hud::collectCombatText(client::Session& session) {
    const auto now = session.now();
    std::erase_if(m_floating, [&](const FloatingText& f) { return now - f.born >= kFloatMs; });
    const auto push = [&](CombatText text) {
        float offset = 0.0f;
        for (const auto& f : m_floating) {
            if (f.guid == text.guid && now - f.born < 400) {
                offset += kFloatStack;
            }
        }
        m_floating.push_back(
            {.guid = text.guid, .text = std::move(text.text), .color = text.color, .born = now, .offset = offset});
    };
    for (const auto& event : session.takeCombatEvents()) {
        if (event.target == m_attacking) {
            ++m_hitsOnTarget; // it is being hit after all
        }
        auto text = combatText(event, session.playerGuid());
        log::debug("hud: {:#x} -> {:#x}: {}{} at {:.1f}s", event.attacker, event.target, event.crit ? "critical " : "",
                   text.text, event.at / 1000.0);
        push(std::move(text));
    }
    for (const auto error : session.takeSwingErrors()) {
        push(swingErrorText(error));
        // Out of range and wrong facing are not refusals of the target, only of the moment: we are
        // walking towards it and asking again. "Cannot attack" and "dead target" are about the target.
        if (error == net::SwingError::CantAttack || error == net::SwingError::DeadTarget) {
            refuseTarget(session);
        }
    }
}

// The server will not have this one: stop asking and let the picker choose again. Our faction
// reaction is not the server's (T-0122), so a rabbit or a turkey can look hostile here and be
// refused there - exactly what happens in the client when you try to attack one.
void Hud::refuseTarget(client::Session& session) {
    if (m_attacking == 0 || m_refused.contains(m_attacking)) {
        return;
    }
    const auto guid = m_attacking;
    m_refused.insert(guid);
    stopAttack(session);
    log::debug("hud: the server refused {:#x}, not trying it again", guid);
    if (m_rightDown) {
        m_attackNearest = true; // keep looking while the button is still held
    }
}

// Death, ghost and the requests around them, and the X key. Nothing else in the HUD applies while we
// are dead: no target, no attack, no picking - the client takes the input away the same way.
void Hud::updateLife(client::Session& session) {
    for (const auto event : session.takeLifeEvents()) {
        switch (event.kind) {
        case client::Session::LifeEvent::Kind::Died:
            stopAttack(session);
            m_refused.clear();
            m_target = 0;
            m_releasePressed = false;
            break;
        case client::Session::LifeEvent::Kind::Ghost: m_releasePressed = false; break;
        case client::Session::LifeEvent::Kind::Resurrect: m_resurrectRequest.reset(); break;
        case client::Session::LifeEvent::Kind::Health: break;
        }
    }
    if (const auto request = session.takeResurrectRequest()) {
        m_resurrectRequest = *request;
        log::debug("hud: {} wants to resurrect us", m_resurrectRequest->resurrectorName);
    }
    if (m_acceptResurrect && m_resurrectRequest) {
        session.answerResurrect(m_resurrectRequest->resurrector, true);
        m_resurrectRequest.reset();
    }
    if (m_declineResurrect && m_resurrectRequest) {
        session.answerResurrect(m_resurrectRequest->resurrector, false);
        m_resurrectRequest.reset();
    }
    if (m_releaseSpirit) {
        m_releaseSpirit = false;
        m_releasePressed = true; // so the prompt shows what we asked for
        session.releaseSpirit();
    }
    if (m_sitStandPressed) {
        m_sitStandPressed = false;
        // orig: Script_SitStandOrDescendStart @ 0x0051B1D0 - sit when standing, else stand (not while
        // flying, where the key descends).
        if (!session.dead()) {
            session.requestStandState(session.standState() == 0 ? 1 : 0);
        }
    }
}

SpellBar::Target Hud::spellTargetFor(const client::Session& session, std::uint64_t guid) const {
    SpellBar::Target t{.guid = guid};
    if (const auto* o = (guid != 0u) ? session.objects().find(guid) : nullptr) {
        t.hostile = canAttack(*o, session);
        t.friendly = reactionOf(*o, session) >= kReactionFriendly;
    }
    return t;
}

// orig: RunMacro (0x00566DC0 -> 0x00564DB0) hands each line to the chat box, whose slash commands are Lua. The ones
// macro.hpp reads act here, in order, so "/target X" then "/cast Y" casts at X; the chat ones go to say(); a
// conditional or another slash command is logged and skipped.
void Hud::castSpellNow(client::Session& session, std::uint32_t spellId) {
    if (m_scene == nullptr) {
        m_spellBar->pressSpell(spellId);
        return;
    }
    m_spellBar->castOn(session, m_scene->player(), spellId, spellTargetOf(session));
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> Hud::zoneKey() const {
    if (m_scene == nullptr || m_scene->world() == nullptr || m_scene->player() == nullptr) {
        return std::nullopt;
    }
    return m_scene->world()->zoneKey(m_scene->player()->position());
}

void Hud::runMacro(client::Session& session, world::PlayerController* player, std::uint32_t id) {
    const auto* macro = session.macro(id);
    if (macro == nullptr) {
        log::debug("hud: macro {} is not one we have", id);
        return;
    }
    log::debug("hud: running macro {} \"{}\"", id, macro->name);
    forEachMacroLine(macro->body, [&](std::string_view text, const MacroLine& line) {
        using Kind = MacroLine::Kind;
        switch (line.kind) {
        case Kind::Skip: break;
        case Kind::Cast: m_spellBar->castNamed(session, player, line.arg, spellTargetOf(session)); break;
        case Kind::Target: setTarget(session, unitNamed(session, line.arg)); break;
        case Kind::ClearTarget: setTarget(session, 0); break;
        case Kind::StartAttack:
            if (const auto* o = m_target ? session.objects().find(m_target) : nullptr; o && canAttack(*o, session)) {
                attack(session, player, *o);
            }
            break;
        case Kind::StopAttack: stopAttack(session); break;
        case Kind::Chat: say(session, line.arg); break;
        case Kind::Unsupported: log::debug("hud: macro line \"{}\" is not run yet", text); break;
        }
    });
}

// TargetUnit("name") for a name that is not a unit token: the nearest unit called that, without case; else the
// nearest whose name starts with it. 0 when nothing near is.
std::uint64_t Hud::unitNamed(client::Session& session, std::string_view name) {
    const auto* const me = session.objects().find(session.playerGuid());
    if ((me == nullptr) || name.empty()) {
        return 0;
    }
    const auto at = me->position();
    std::uint64_t exact = 0;
    std::uint64_t prefix = 0;
    double exactD = 1e30;
    double prefixD = 1e30;
    session.objects().forEach([&](const object::Object& o) {
        if (!object::isUnit(o) || o.guid() == session.playerGuid()) {
            return;
        }
        const auto n = nameOf(o, session);
        if (n.empty()) {
            return;
        }
        const auto& p = o.position();
        const double d = (p.x - at.x) * (p.x - at.x) + (p.y - at.y) * (p.y - at.y) + (p.z - at.z) * (p.z - at.z);
        if (core::iequals(n, name) && d < exactD) {
            exact = o.guid();
            exactD = d;
        } else if (core::istartsWith(n, name) && d < prefixD) {
            prefix = o.guid();
            prefixD = d;
        }
    });
    return exact != 0 ? exact : prefix;
}

void Hud::CursorDeleter::operator()(SDL_Cursor* cursor) const { SDL_DestroyCursor(cursor); }

// The client swaps to its cast cursor while a spell waits for a place (0x004F66C0: cursor 2, Cast, where it may go,
// 0x1C, UnableCast, where not; the names: the table at 0x00AD2808, loaded by 0x006163B0).
void Hud::showTargetingCursor(std::optional<PlaceState> state) {
    if (state == m_cursorState) {
        return;
    }
    m_cursorState = state;
    if (!state) {
        SDL_SetCursor(SDL_GetDefaultCursor());
        return;
    }
    SDL_Cursor* cursor = *state == PlaceState::Valid ? m_castCursor.get() : m_unableCastCursor.get();
    if (cursor == nullptr) {
        if (!m_crosshair) {
            m_crosshair.reset(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR));
        }
        cursor = m_crosshair.get();
    }
    if (cursor != nullptr) {
        SDL_SetCursor(cursor);
    }
}

void Hud::update(client::Session& session, world::PlayerController* player, const world::World& world,
                 const ObjectPresenter& presenter, const world::Camera& camera) {
    if (m_target != 0 && session.objects().find(m_target) == nullptr) {
        m_target = 0; // gone: out of range
        // orig: 0x00524350 for the target going away: the shooting stops, then GameUI_ClearTarget 0x005241B0 calls the
        // combat off (CGPlayer_C_OnCancelCombat).
        session.stopAutoRepeat(true);
        stopAttack(session);
    }
    if (m_attacking != 0 && session.objects().find(m_attacking) == nullptr) {
        m_attacking = 0;
    }
    // A forced reaction (SMSG_SET_FORCED_REACTIONS) wins over the template test from the player's
    // side. The server sends the whole table, so hand it over when it changed (it arrives at login).
    syncForcedReactions(session);
    updateLife(session);
    if (m_sendChatPressed) {
        m_sendChatPressed = false;
        sendChat(session);
    }
    // In this order: the ground-spell clicks, then the target changes and the mouse-over pick, then the
    // spell bar (it sees this frame's target) and the cursor (graded on the frame the pick ran).
    m_spellBar->setWorld(&world);
    updateTargeting(session, player, world, camera);
    updateSelection(session, player, world, presenter, camera);
    updateTargetingCursor(session, player, world, camera);
    updateSpellBar(session, player);
    m_spellBar->setWorld(nullptr);
    m_casting = session.spells().castOf(session.playerGuid()) != nullptr;
    collectCombatText(session);
    takeChat(session);
    if (m_chat.size() > kMaxChatLines) {
        m_chat.erase(m_chat.begin(), m_chat.end() - kMaxChatLines);
    }

    // What the server made of CMSG_SET_SELECTION: our own UNIT_FIELD_TARGET (debug output only).
    if (const auto* self = session.objects().find(session.playerGuid())) {
        if (const auto serverTarget = self->u64(uf::UNIT_FIELD_TARGET); serverTarget != m_serverTarget) {
            m_serverTarget = serverTarget;
            log::debug("hud: the server has our target as {:#x}", serverTarget);
        }
    }
}

void Hud::updateTargeting(client::Session& session, world::PlayerController* player, const world::World& world,
                          const world::Camera& camera) {
    // A ground spell waiting for its place takes the clicks: the left button casts it where the
    // mouse points, the right one and Escape drop it (FrameXML's ToggleGameMenu asks SpellIsTargeting
    // before it stops a cast). orig: 0x00527360 hands the world point to 0x0080C340.
    if (m_spellBar->targeting()) {
        if (m_click && !session.dead()) {
            const Ray ray = screenRay(camera, m_click->first, m_click->second, m_width, m_height);
            if (const auto place = world.rayHit(ray.origin, glm::vec3(ray.direction), kGroundClickRange)) {
                m_spellBar->castAt(session, player, *place);
            } else {
                log::debug("hud: the click met no ground");
            }
            m_click.reset();
        }
        if (m_rightClick || std::exchange(m_cancelCastPressed, false)) {
            m_spellBar->stopTargeting();
            m_rightClick.reset();
            m_rightRelease.reset();
        }
    }
    if (m_cancelCastPressed) {
        SpellBar::cancel(session);
    }
    m_cancelCastPressed = false;
}

void Hud::updateTargetingCursor(client::Session& session, world::PlayerController* player, const world::World& world,
                                const world::Camera& camera) {
    m_spellBar->update(session, player, spellTargetOf(session));
    // The targeting cursor follows the place under the mouse, graded at the mouse-over pick's pace.
    // The circle goes with the cursor: graded with it, so a camera moving under a still mouse moves it at the pick's
    // pace, where the client grades both every frame (0x004F66C0).
    if (!m_spellBar->targeting()) {
        showTargetingCursor(std::nullopt);
        m_groundCircle.reset();
    } else if (m_lastPick == session.now() || !m_cursorState) {
        std::optional<glm::dvec3> hit;
        if (m_mouseX >= 0.0f) {
            const Ray ray = screenRay(camera, m_mouseX, m_mouseY, m_width, m_height);
            hit = world.rayHit(ray.origin, glm::vec3(ray.direction), kGroundClickRange);
        }
        const auto state = m_spellBar->placeState(session, player, hit ? std::optional(glm::vec3(*hit)) : std::nullopt);
        showTargetingCursor(state);
        m_groundCircle.reset();
        if (const auto circle = state && hit ? m_spellBar->placeCircle(session, player, *state) : std::nullopt) {
            m_groundCircle =
                world::GroundCircle{.centre = *hit, .radius = circle->radius, .acceptable = circle->acceptable};
        }
    }
}

void Hud::updateSelection(client::Session& session, world::PlayerController* player, const world::World& world,
                          const ObjectPresenter& presenter, const world::Camera& camera) {
    if (m_clearPressed) {
        setTarget(session, 0);
    }
    if (m_tabPressed && !session.dead()) {
        tab(session, m_tabReverse);
    }
    if (m_click && !session.dead()) {
        log::debug("hud: click at ({:.0f}, {:.0f})", m_click->first, m_click->second);
        // A click on nothing clears the target, as in the client.
        setTarget(session, objectAt(m_click->first, m_click->second, session, world, presenter, camera));
    }
    updateCombat(session, player, world, presenter, camera);
    m_clearPressed = m_tabPressed = m_tabReverse = false;
    m_acceptResurrect = m_declineResurrect = false;
    m_click.reset();
    m_rightClick.reset();
    m_attackPressed = 0;
    // The unit under the mouse: picked again when the mouse moved, else a few times a second for the
    // units and the camera that move under a still cursor - not a full pick every frame.
    if (m_pressed) {
        m_mouseOver = 0;
    } else if (const auto now = session.now(); std::exchange(m_mouseMoved, false) || now - m_lastPick >= kPickMs) {
        m_mouseOver = objectAt(m_mouseX, m_mouseY, session, world, presenter, camera);
        m_lastPick = now;
    }
    if (std::exchange(m_targetNearest, false) && m_target == 0 && !session.dead()) {
        if (const auto* o = nearestAttackable(session)) {
            setTarget(session, o->guid());
        }
    }
}

void Hud::updateCombat(client::Session& session, world::PlayerController* player, const world::World& world,
                       const ObjectPresenter& presenter, const world::Camera& camera) {
    // The right button: press on a hostile attacks it, release stops (vanilla auto-attack). While we
    // are dead or a spirit there is nothing to attack (the client refuses it the same way).
    if (m_attackNearest && !session.dead()) {
        m_attackNearest = false;
        m_rightDown = true;
        if (const auto* o = nearestAttackable(session)) {
            attack(session, player, *o);
        }
    }
    if ((m_rightClick || m_attackPressed != 0) && !session.dead()) {
        auto press = m_attackPressed;
        if (press == 0 && m_rightClick) {
            press = objectAt(m_rightClick->first, m_rightClick->second, session, world, presenter, camera);
        }
        rightClick(session, player, world, press);
    }
    rightClickGround(session, player, world, presenter, camera);
    updateInteractions(session, player, world);
    if (!m_rightDown && m_attacking != 0) {
        stopAttack(session);
    }
    // Not attacking (any more): the controller stops walking at the target. Without this a stopped attack left the
    // walk on, and the controller turned every step away from the corpse back into a run at it.
    if (m_attacking == 0 && player != nullptr) {
        player->setCombatTarget(std::nullopt);
    }
    if (m_attacking != 0 && !session.attacking()) {
        retryAttack(session, player);
    }
    if (session.combatCancels() != m_combatCancelsSeen) {
        m_combatCancelsSeen = session.combatCancels();
        cancelAutoCombat(session); // SMSG_CANCEL_COMBAT: the client's 0x006E1660
    }
    tickAutoCombat(session, player);
}

void Hud::updateSpellBar(client::Session& session, world::PlayerController* player) {
    if (const auto macro = m_spellBar->takeMacro()) {
        runMacro(session, player, *macro);
    }
    if (m_spellBar->takeAttackToggle()) {
        // Auto Attack on the bar: the swing the right button starts, but it stays on until pressed again.
        if (m_attacking != 0) {
            m_rightDown = false;
        } else if (const auto* o = (m_target != 0u) ? session.objects().find(m_target) : nullptr;
                   (o != nullptr) && canAttack(*o, session)) {
            attack(session, player, *o);
            m_rightDown = true;
        }
    }
}

// Chat: keep what the session drained, the newest kMaxChatLines. Under FrameXML (not drawn) the chat frame takes
// the lines instead (HudWorld::takeChatLines).
void Hud::takeChat(client::Session& session) {
    if (!m_drawn) {
        return;
    }
    for (const auto& line : session.takeChatLines()) {
        if (!line.text.empty()) {
            m_chat.push_back(ChatEntry::from(line, session.playerGuid()));
        }
    }
    // The logs' lines (experience, items received) are FrameXML's (HudWorld::takeChatLines); this box shows chat.
    (void)session.takeXpEvents();
    (void)session.takeItemPushes();
}

// --- names -------------------------------------------------------------------------------------

void Hud::syncForcedReactions(const client::Session& session) {
    if (session.loginState().forcedReactions != m_forcedReactions) {
        m_factions.setForcedReactions(session.loginState().forcedReactions);
        m_forcedReactions = session.loginState().forcedReactions;
    }
}

int Hud::reactionOf(const object::Object& o, const client::Session& session) const {
    const auto* self = session.objects().find(session.playerGuid());
    if ((self == nullptr) || o.guid() == self->guid()) {
        return kReactionFriendly;
    }
    return m_factions.reactionFromPlayer(self->u32(uf::UNIT_FIELD_FACTIONTEMPLATE),
                                         o.u32(uf::UNIT_FIELD_FACTIONTEMPLATE), session);
}

namespace {

// Where we are: the controller's position (it moves us between our movement packets, and a teleport lands there
// first); our object's last known one without it.
net::Vec3 ourPosition(const client::Session& session, const world::PlayerController* player,
                      const object::Object& self) {
    if (player != nullptr) {
        const auto p = player->position();
        return {.x = static_cast<float>(p.x), .y = static_cast<float>(p.y), .z = static_cast<float>(p.z)};
    }
    return self.estimatedPosition(session.now());
}

} // namespace

void Hud::rightClick(client::Session& session, world::PlayerController* player, const world::World& world,
                     std::uint64_t press) {
    if (const auto* o = session.objects().find(press)) {
        if (o->type() == net::ObjectTypeId::GameObject && m_attackPressed == 0) {
            rightClickGameObject(session, player, *o);
        } else if (m_attackPressed == 0 && rightClickInteract(session, player, *o)) {
            // looted or talking (or walking there is the client's; we do nothing out of range)
        } else if (canAttack(*o, session) && m_attackPressed == 0 && autoInteract(session)) {
            rightClickAttack(session, player, world, *o);
        } else if (canAttack(*o, session)) {
            attack(session, player, *o);
        } else {
            setTarget(session, press); // friendly: the client targets it and swings at nothing
        }
    }
}

void Hud::updateInteractions(client::Session& session, world::PlayerController* player, const world::World& world) {
    if (const auto* self = session.objects().find(session.playerGuid())) {
        m_selfPosition = ourPosition(session, player, *self);
    }
    if (!m_interactName.empty() && session.now() >= m_interactRetryAt) {
        interactNamed(session, player, world);
    }
    if (m_interactGuid != 0) {
        const std::uint64_t guid = std::exchange(m_interactGuid, 0);
        log::info("hud: test right-click on {:#x}", guid);
        rightClick(session, player, world, guid);
    }
    if (std::exchange(m_lootNearest, false) || (m_lootRetryAt != 0 && session.now() >= m_lootRetryAt)) {
        lootNearest(session, player);
    }
}

void Hud::lootNearest(client::Session& session, world::PlayerController* player) {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr) {
        return;
    }
    const auto at = ourPosition(session, player, *self);
    const object::Object* best = nullptr;
    float bestSq = 0.0f;
    session.objects().forEach([&](const object::Object& o) {
        const auto what = o.type() == net::ObjectTypeId::Unit
                              ? client::unitInteraction(*self, o, false, 0, session.isGroupMember(o))
                              : client::Interaction::None;
        if (what != client::Interaction::Loot && what != client::Interaction::Skin) {
            return;
        }
        const auto p = o.estimatedPosition(session.now());
        const float d = ((p.x - at.x) * (p.x - at.x)) + ((p.y - at.y) * (p.y - at.y)) + ((p.z - at.z) * (p.z - at.z));
        if (best == nullptr || d < bestSq) {
            best = &o;
            bestSq = d;
        }
    });
    if (best == nullptr) {
        log::info("hud: --loot-after: no corpse to loot or skin");
        return;
    }
    // Out of reach the client walks there with autoInteract on; without it the scripted run teleports onto it as
    // owbot --loot does (a GM account), and right-clicks again two seconds later.
    const auto p = best->estimatedPosition(session.now());
    if (std::sqrt(bestSq) > client::lootRange(*self, *best) && m_lootRetryAt == 0 && !autoInteract(session)) {
        log::info("hud: --loot-after: {:#x} is out of reach, going there", best->guid());
        session.say(std::format(".go xyz {:.2f} {:.2f} {:.2f}", p.x, p.y, p.z));
        m_lootRetryAt = session.now() + 2000;
        return;
    }
    m_lootRetryAt = 0;
    log::info("hud: --loot-after: right-click on {:#x}", best->guid());
    rightClickInteract(session, player, *best);
}

void Hud::interactNamed(client::Session& session, world::PlayerController* player, const world::World& world) {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr) {
        return;
    }
    const auto at = ourPosition(session, player, *self);
    const object::Object* best = nullptr;
    float bestSq = 0.0f;
    session.objects().forEach([&](const object::Object& o) {
        if (o.type() != net::ObjectTypeId::Unit || nameOf(o, session) != m_interactName) {
            return;
        }
        const auto p = o.estimatedPosition(session.now());
        const float d = ((p.x - at.x) * (p.x - at.x)) + ((p.y - at.y) * (p.y - at.y)) + ((p.z - at.z) * (p.z - at.z));
        if (best == nullptr || d < bestSq) {
            best = &o;
            bestSq = d;
        }
    });
    if (best == nullptr) {
        // The names come from the creature cache: try again a second later, at most for a while.
        if (m_interactRetryAt == 0) { // once
            log::info("hud: --interact-after: no unit named \"{}\" yet", m_interactName);
        }
        m_interactRetryAt = session.now() + 1000;
        return;
    }
    const auto p = best->estimatedPosition(session.now());
    if (std::sqrt(bestSq) > client::npcInteractRange(*best) && !m_interactTeleported && !autoInteract(session)) {
        log::info("hud: --interact-after: {:#x} is out of reach, going there", best->guid());
        session.say(std::format(".go xyz {:.2f} {:.2f} {:.2f}", p.x, p.y, p.z));
        m_interactTeleported = true;
        m_interactRetryAt = session.now() + 2000;
        return;
    }
    log::info("hud: --interact-after: right-click on {:#x} ({})", best->guid(), m_interactName);
    rightClick(session, player, world, best->guid()); // the whole click: talk, loot or skin, else attack
    m_interactName.clear();
    m_interactTeleported = false;
}

bool Hud::rightClickInteract(client::Session& session, world::PlayerController* player, const object::Object& target) {
    const auto* self = session.objects().find(session.playerGuid());
    if (self == nullptr || !isUnit(target)) {
        return false;
    }
    // The client's talk test (0x00729530): both at least neutral to each other.
    const bool talkable =
        reactionOf(target, session) >= kReactionNeutral && reaction(target, *self, session) >= kReactionNeutral;
    const auto what = client::unitInteraction(*self, target, talkable, session.questGiverStatus(target.guid()),
                                              session.isGroupMember(target));
    const auto a = ourPosition(session, player, *self);
    const auto b = target.estimatedPosition(session.now());
    const bool autoInteract = this->autoInteract(session);
    if (what == client::Interaction::Gossip || what == client::Interaction::QuestGiver ||
        what == client::Interaction::Vendor || what == client::Interaction::Trainer ||
        what == client::Interaction::SpellClick) {
        // orig: InteractUnit 0x005277B0 targets it, then the NPC chooser 0x006DDBB0 asks within its reach + 4.
        setTarget(session, target.guid());
        if (std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) > client::npcInteractRange(target)) {
            // orig: 0x006DDBB0 - with autoInteract the client walks there; when that does not start, or without
            // it, the NPC is too far away (error 0x2C9).
            if (!autoInteract || !walkTo(session, player, target, ClickToMoveAction::Npc)) {
                gameError(session, "ERR_TOO_FAR_TO_INTERACT");
            }
            return true;
        }
        session.interact(target.guid(), what);
        return true;
    }
    if (what == client::Interaction::Skin) {
        rightClickSkin(session, player, *self, target);
        return true; // the client's dead-unit branch ends here whatever came of it
    }
    if (what != client::Interaction::Loot) {
        return false;
    }
    // orig: 0x00731260 - a player who is not standing (vtable +0x138: our stand state) stands up first, or with
    // the autoStand cvar off is told to (error 0x8E) and loots nothing.
    if (session.standState() != 0) {
        if (m_autoStand != nullptr && !m_autoStand->getBool()) {
            gameError(session, "ERR_LOOT_NOTSTANDING");
            return true;
        }
        session.requestStandState(0);
    }
    const bool autoLoot = autoLootThisClick();
    // orig: 0x006DAD90 - out of the melee range the client walks there with autoInteract; when that does not
    // start, or without it, CMSG_LOOT goes out from where we stand and the server answers.
    if (autoInteract && std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) > client::lootRange(*self, target) &&
        walkTo(session, player, target, ClickToMoveAction::Loot)) {
        m_arrivedAutoLoot = autoLoot;
        return true;
    }
    session.interact(target.guid(), client::Interaction::Loot, autoLoot);
    return true;
}

bool Hud::autoLootThisClick() const {
    const bool shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
    return (m_autoLootDefault != nullptr && m_autoLootDefault->getBool()) != shift;
}

// orig: SpellBook_GetSkinSpell @ 0x0053BCE0, a creature's half (docs/re/click-to-move.md "Skinning")
std::uint32_t Hud::skinSpellFor(client::Session& session, const object::Object& target) const {
    // orig: 0x00715E50 reads the creature's cache record (+0x964); without one yet the kind is 0, plain skinning.
    const auto* creature = session.creatureName(target.u32(uf::OBJECT_FIELD_ENTRY), target.guid());
    const std::uint32_t kind = client::skinKind(creature != nullptr ? creature->typeFlags : 0);
    return skinSpell(session.spells().known(), m_spellBar->book(), kind);
}

// orig: CGUnit_C_OnRightClick @ 0x00731260, the skinning branch (docs/re/click-to-move.md "Skinning")
void Hud::rightClickSkin(client::Session& session, world::PlayerController* player, const object::Object& self,
                         const object::Object& target) {
    if (target.type() != net::ObjectTypeId::Unit) {
        // A player's corpse (a battleground's insignia): the client casts 0x00BE5D7C (effect 0x74) after the
        // assist test 0x007293D0 (ui::canAssist) fails. Not here.
        log::debug("hud: skinning a player's corpse is not done");
        return;
    }
    const std::uint32_t spell = skinSpellFor(session, target);
    const auto* info = spell != 0 ? m_spellBar->book().find(spell) : nullptr;
    if (info == nullptr) {
        return; // no spell for this kind of creature: the client does nothing
    }
    const auto skill =
        m_spellBar->book().skillLine(spell, self.byte(uf::UNIT_FIELD_BYTES_0, 0), self.byte(uf::UNIT_FIELD_BYTES_0, 1));
    const int have = skinningValue(*info, skill != 0 ? object::skillWithBonuses(self, skill) : 0);
    const int needed = client::skinningSkillNeeded(static_cast<int>(target.u32(uf::UNIT_FIELD_LEVEL)));
    if (have < needed) {
        // error 0xEF "Requires %s %d": the spell's name and the skill needed.
        auto text = Spellbook::withArgument(m_spellBar->book().text("ERR_USE_LOCKED_WITH_SPELL_KNOWN_SI"), info->name);
        if (const auto at = text.find("%d"); at != std::string::npos) {
            text.replace(at, 2, std::to_string(needed));
        }
        m_spellBar->error(std::move(text), session.now());
        return;
    }
    skinUnit(session, player, self, target, spell, autoInteract(session), true);
}

// orig: CGPlayer_C_SkinUnit @ 0x006D6F40 (docs/re/click-to-move.md "Skinning")
void Hud::skinUnit(client::Session& session, world::PlayerController* player, const object::Object& self,
                   const object::Object& target, std::uint32_t spell, bool rangeCheck, bool setAutoLoot) {
    // The spell's maximum range (0x00802C30 -> Spell_C_GetRangeFor): the skinning spells' range row has neither a
    // friendly half nor a melee flag, so it is the row's maximum.
    const auto* info = m_spellBar->book().find(spell);
    const float range = info != nullptr ? info->maxRange : 0.0f;
    const auto a = ourPosition(session, player, self);
    const auto b = target.estimatedPosition(session.now());
    const bool inRange = std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) < range;
    if (inRange || !rangeCheck) {
        // orig: 0x0080DA40 - Spell_C_CastSpell at the unit's guid, whatever our target is.
        m_spellBar->castOn(session, player, spell,
                           {
                               .guid = target.guid(),
                               .hostile = canAttack(target, session),
                               .friendly = reactionOf(target, session) >= kReactionFriendly,
                           });
    } else {
        // orig: CGUnit_C_StartClickToMove(guid, 9); when it does not start nothing else happens.
        walkTo(session, player, target, ClickToMoveAction::Skin);
    }
    if (setAutoLoot) {
        // orig: player +0x18E8 = GameUI_AutoLootThisClick(). With a loot window already open the client also takes
        // everything in it now (LootFrame_TakeAll(0)); that part is not done.
        session.setAutoLoot(autoLootThisClick());
    }
}

namespace {

// Our mover as click-to-move reads it. The flags are the last movement packet's, a frame old.
ClickToMove::Mover clickToMoveMover(const client::Session& session, const world::PlayerController& player) {
    namespace flag = net::movement_flag;
    const std::uint32_t flags = session.moverMovementFlags();
    return {
        .position = glm::vec3(player.position()),
        .facing = player.orientation(),
        .moving = (flags & (flag::Forward | flag::Backward)) != 0,
        .swimsOrFlies = (flags & (flag::Swimming | flag::Flying)) != 0,
        // orig: 0x007317A0 reads the mover's walk speed with MovementFlags & 0x100, else the run speed.
        .speed = (flags & flag::Walking) != 0 ? player.walkSpeed() : player.runSpeed(),
    };
}

glm::vec3 positionOf(const object::Object& o, std::uint32_t now) {
    const auto p = o.estimatedPosition(now);
    return {p.x, p.y, p.z};
}

} // namespace

// orig: 0x00721F50 - the senders' range test: we are alive and the autoInteract cvar is on.
bool Hud::autoInteract(const client::Session& session) const {
    return m_autoInteract != nullptr && m_autoInteract->getBool() && !session.dead();
}

void Hud::gameError(client::Session& session, std::string_view key) {
    m_spellBar->error(m_spellBar->book().text(key), session.now());
}

bool Hud::walkTo(client::Session& session, const world::PlayerController* player, const object::Object& target,
                 ClickToMoveAction action, std::optional<float> arrivalOverride) {
    const auto* self = session.objects().find(session.playerGuid());
    const bool gameObject = action == ClickToMoveAction::GameObject;
    if (player == nullptr || self == nullptr || target.guid() == self->guid() || (!gameObject && !isUnit(target))) {
        return false; // the corpse object's walk (5 yards) is not here: nothing right-clicks one yet
    }
    const auto health = [](const object::Object& o) { return static_cast<std::int32_t>(o.u32(uf::UNIT_FIELD_HEALTH)); };
    if ((action == ClickToMoveAction::Loot || action == ClickToMoveAction::Skin) && health(target) > 0) {
        return false;
    }
    if (health(*self) < 1) {
        return false;
    }
    float arrival = arrivalOverride.value_or(0.0f);
    if (arrivalOverride) {
        // action 7: 0x0072B730 starts the walk before writing 0x00CA11E8, so it reads the previous reach.
    } else if (action == ClickToMoveAction::Npc) {
        arrival = clickToMoveNpcArrival(target.f32(uf::UNIT_FIELD_COMBATREACH));
    } else if (action == ClickToMoveAction::Skin) {
        // orig: 0x0071B3B0 case 9 - no spell for the unit: no walk.
        const auto* spell = m_spellBar->book().find(skinSpellFor(session, target));
        if (spell == nullptr) {
            return false;
        }
        arrival = clickToMoveSkinArrival(spell->maxRange);
    } else {
        arrival = clickToMoveLootArrival(client::lootRange(*self, target));
    }
    const bool started = m_clickToMove.start(action, target.guid(), positionOf(target, session.now()), arrival,
                                             clickToMoveMover(session, *player), session.now());
    noteFollowEnd();
    if (!started) {
        gameError(session, "ERR_AUTOFOLLOW_TOO_FAR"); // error 0x139, from 0x00715C70
        return false;
    }
    m_teleportsSeen = player->teleports();
    log::debug("hud: click-to-move to {:#x} (action {}), {:.2f} yards away, stopping {:.2f} yards from it",
               target.guid(), std::to_underlying(action),
               glm::distance(glm::vec3(player->position()), positionOf(target, session.now())), arrival);
    // orig: 0x00727400's end - a player who is not standing stands up.
    if (session.standState() != 0) {
        session.requestStandState(0);
    }
    return true;
}

// orig: 0x006E4950's range test - only while mounted (+0x9C0): beyond the melee range (or the ranged auto
// attack's, with autoRangedCombat) in 3D no swing.
bool Hud::startAttackRefused(const object::Object& self, const object::Object& target, const glm::vec3& from,
                             std::uint32_t now, float reach) {
    if (self.u32(uf::UNIT_FIELD_MOUNTDISPLAYID) == 0) {
        return false;
    }
    const glm::vec3 d = positionOf(target, now) - from;
    return glm::dot(d, d) > reach * reach;
}

// orig: GameUI_OnWorldClick 0x00527360 - a right click on no unit gives the world point to 0x0072B6D0, which walks
// there with autoInteract on.
void Hud::rightClickGround(client::Session& session, const world::PlayerController* player, const world::World& world,
                           const ObjectPresenter& presenter, const world::Camera& camera) {
    const auto release = std::exchange(m_rightRelease, std::nullopt);
    if (!release || !autoInteract(session) ||
        objectAt(release->first, release->second, session, world, presenter, camera) != 0) {
        return;
    }
    const Ray ray = screenRay(camera, release->first, release->second, m_width, m_height);
    if (const auto place = world.rayHit(ray.origin, glm::vec3(ray.direction), kGroundClickRange)) {
        walkToPlace(session, player, glm::vec3(*place));
    }
}

void Hud::walkToPlace(client::Session& session, const world::PlayerController* player, const glm::vec3& place) {
    const auto* self = session.objects().find(session.playerGuid());
    if (player == nullptr || self == nullptr) {
        return;
    }
    // orig: 0x0072B6D0 - alive (autoInteract tested it), then 0x00727400(4, no guid, the point); a place has no
    // range, so it always starts.
    (void)m_clickToMove.start(ClickToMoveAction::Point, 0, place, kPointArrival, clickToMoveMover(session, *player),
                              session.now());
    noteFollowEnd();
    m_teleportsSeen = player->teleports();
    log::debug("hud: click-to-move to ({:.2f}, {:.2f}, {:.2f}), {:.2f} yards away", place.x, place.y, place.z,
               glm::distance(glm::vec3(player->position()), place));
    if (session.standState() != 0) {
        session.requestStandState(0);
    }
}

void Hud::rightClickAttack(client::Session& session, world::PlayerController* player, const world::World& world,
                           const object::Object& target) {
    const auto* self = session.objects().find(session.playerGuid());
    if (player == nullptr || self == nullptr) {
        return;
    }
    setTarget(session, target.guid());
    const glm::vec3 us(player->position());
    const float melee = client::lootRange(*self, target); // CGUnit_C_GetMeleeRange 0x004F5F40
    // orig: 0x006D71E0 - autoRangedCombat with a known auto shot or wand picks the ranged form and its range.
    const std::uint32_t ranged = rangedAttackSpell(session);
    const auto rangedRange =
        ranged != 0 ? m_spellBar->rangeTo(session, ranged, spellTargetFor(session, target.guid())) : std::nullopt;
    const float rangedMax = rangedRange && rangedRange->max > 0.0f ? rangedRange->max : 0.0f;
    const float attackReach = rangedMax != 0.0f ? rangedMax : melee;
    // orig: 0x006E4950(guid, 0, autoInteract) - on foot the swing goes out wherever the unit is (the original sent
    // CMSG_ATTACKSWING 40 yards away, then walked); mounted (player +0x9C0, which Script_IsMounted reads) only within
    // the attack's reach (3D, 0x004F61D0), and the silent form says nothing beyond it. Within reach the mount is
    // cleared first (0x007412E0), which we cannot mirror: openwow keeps it in the server's update fields only.
    if (!startAttackRefused(*self, target, us, session.now(), attackReach)) { // refused, the walk below still starts
        attack(session, player, target, false);
        m_rightDown = true; // the client's attack stays on; the interim one stops when the button is released
    }
    // orig: 0x0072EE20 - within the melee reach, strictly, turn to it (0x0072B660, action 2); else walk to the
    // floor under it (0x00783A40), with action 10, or 11 for the ranged auto attack. Action 11 tracks the unit.
    glm::vec3 at = positionOf(target, session.now());
    if (const auto floor = world.groundHeight(glm::dvec3(at), 2.0)) {
        at.z = static_cast<float>(*floor); // orig: 0x00783A40 + its plane's height under the unit
    }
    if (glm::dot(at - us, at - us) < melee * melee) {
        (void)m_clickToMove.start(ClickToMoveAction::TurnOnly, 0, {}, 0.0f, clickToMoveMover(session, *player),
                                  session.now(), angleTo(us, at));
        noteFollowEnd();
        m_teleportsSeen = player->teleports();
        return;
    }
    // orig: 0x0071B3B0 cases 10 and 11 - the melee range less 4/3, or 0.9 of the ranged auto attack's range.
    const ClickToMoveAction action = rangedMax != 0.0f ? ClickToMoveAction::RangedAttack : ClickToMoveAction::Attack;
    const float arrival = rangedMax != 0.0f ? clickToMoveSkinArrival(rangedMax) : clickToMoveLootArrival(melee);
    const bool started =
        m_clickToMove.start(action, target.guid(), at, arrival, clickToMoveMover(session, *player), session.now());
    noteFollowEnd();
    if (!started) {
        gameError(session, "ERR_AUTOFOLLOW_TOO_FAR"); // 0x139, from 0x00715C70: 80 yards or more
        return;
    }
    m_teleportsSeen = player->teleports();
    log::debug("hud: click-to-move {} {:#x}, {:.2f} yards away, stopping {:.2f} yards from it",
               action == ClickToMoveAction::RangedAttack ? "to shoot" : "to attack", target.guid(),
               glm::distance(us, at), arrival);
    if (session.standState() != 0) {
        session.requestStandState(0);
    }
}

bool Hud::useGameObject(client::Session& session, world::PlayerController* player, const object::Object& target) {
    const auto* self = session.objects().find(session.playerGuid());
    if (player == nullptr || self == nullptr) {
        return false;
    }
    const float range = client::gameObjectUseRange(target);
    const glm::vec3 at = positionOf(target, session.now());
    const glm::vec3 us(player->position());
    const glm::vec3 delta = at - us;
    // orig: 0x0070FA70 tests the player's position against the object's model box expanded by `range`; the centre's
    // distance is close for the small chest and herb models (the box also adds about half a yard of leeway).
    if (range <= 0.0f || glm::dot(delta, delta) <= range * range) {
        session.interact(target.guid(), client::Interaction::UseGameObject);
        return true;
    }
    if (!autoInteract(session)) {
        gameError(session, "ERR_USE_TOO_FAR"); // error 0xF0, from the type handler's check
        return false;
    }
    // orig: 0x0072B730 - the walk starts with the *previous* reach, then the new one is written at 0x00CA11E8.
    const float arrival = m_gameObjectArrival;
    if (!walkTo(session, player, target, ClickToMoveAction::GameObject, arrival)) {
        return false;
    }
    m_gameObjectArrival = range * 0.9f;
    return false;
}

void Hud::rightClickGameObject(client::Session& session, world::PlayerController* player,
                               const object::Object& target) {
    // orig: InteractUnit 0x005277B0 selects the object, then calls its vtable +0xB0 (CGGameObject_C_Use).
    setTarget(session, target.guid());
    useGameObject(session, player, target);
}

void Hud::arrived(client::Session& session, world::PlayerController* player, const ClickToMove::Arrival& arrival) {
    const auto* self = session.objects().find(session.playerGuid());
    const auto* target = session.objects().find(arrival.guid);
    if (self == nullptr || target == nullptr) {
        return; // the client looks the guid up, and drops it when it is gone
    }
    if (arrival.action == ClickToMoveAction::GameObject) {
        // orig: 0x0071B1E0 case 7 -> CGGameObject_C_Use 0x0070F680 again, no distance test here.
        useGameObject(session, player, *target);
        return;
    }
    if (!isUnit(*target)) {
        return; // the attack and interaction arrivals all look the guid up as a unit
    }
    if (arrival.action == ClickToMoveAction::Attack || arrival.action == ClickToMoveAction::RangedAttack) {
        // orig: 0x0071B1E0 -> 0x006E4950(guid, 0, 0): not silent now, so mounted and out of the attack's reach it
        // says so (error 0x86) and does not start the fight.
        const auto us = m_selfPosition.value_or(net::Vec3{});
        const std::uint32_t ranged = rangedAttackSpell(session);
        const auto range =
            ranged != 0 ? m_spellBar->rangeTo(session, ranged, spellTargetFor(session, target->guid())) : std::nullopt;
        const float reach = (range && range->max > 0.0f) ? range->max : client::lootRange(*self, *target);
        if (startAttackRefused(*self, *target, glm::vec3(us.x, us.y, us.z), session.now(), reach)) {
            gameError(session, "ERR_OUT_OF_RANGE");
            return;
        }
        // attack() sends the melee swing straight away; with a ranged auto attack it arms the tick instead.
        attack(session, player, *target, false);
        m_rightDown = true;
        return;
    }
    const bool talkable =
        reactionOf(*target, session) >= kReactionNeutral && reaction(*target, *self, session) >= kReactionNeutral;
    const auto what = client::unitInteraction(*self, *target, talkable, session.questGiverStatus(target->guid()),
                                              session.isGroupMember(*target));
    if (arrival.action == ClickToMoveAction::Loot) {
        // orig: CGPlayer_C_LootUnit(unit, 0) - still lootable, and no range test this time.
        if (what == client::Interaction::Loot) {
            session.interact(target->guid(), what, m_arrivedAutoLoot);
        }
        return;
    }
    if (arrival.action == ClickToMoveAction::Skin) {
        // orig: CGPlayer_C_SkinUnit(unit, 0, 0) - the cast with no range test and no word on auto-loot; nothing
        // looks again at whether it is still a corpse to skin, the cast's own checks and the server do.
        if (const std::uint32_t spell = skinSpellFor(session, *target); spell != 0) {
            skinUnit(session, player, *self, *target, spell, false, false);
        }
        return;
    }
    // orig: CGPlayer_C_InteractNpc(unit, 0) - the chooser asks within the NPC's reach + 4, else error 0x2C9. It
    // does not test again that the unit is an NPC we may talk to; unitInteraction does, so one that stopped
    // being that on our way gets nothing here.
    const glm::vec3 at = positionOf(*target, session.now());
    const auto us = m_selfPosition.value_or(net::Vec3{});
    if (glm::distance(at, glm::vec3(us.x, us.y, us.z)) > client::npcInteractRange(*target)) {
        gameError(session, "ERR_TOO_FAR_TO_INTERACT");
        return;
    }
    if (what == client::Interaction::Gossip || what == client::Interaction::QuestGiver ||
        what == client::Interaction::Vendor || what == client::Interaction::Trainer ||
        what == client::Interaction::SpellClick) {
        session.interact(target->guid(), what);
    }
}

void Hud::follow(client::Session& session, std::string_view text, std::optional<std::uint64_t> found) {
    // orig: 0x00520190 - the UI resolved the token or searched the names (ui::unitByName); none is an empty `found`.
    const std::uint64_t guid = found.value_or(0);
    log::debug("hud: FollowUnit(\"{}\") names {:#x}", text, guid);
    if (guid == 0 || session.objects().find(guid) == nullptr) {
        const bool target = text.empty() || core::iequals(text, "target");
        gameError(session, target ? "ERR_GENERIC_NO_TARGET" : "ERR_UNIT_NOT_FOUND"); // 199, 0x13A
        return;
    }
    if (session.objects().find(session.playerGuid()) != nullptr) {
        m_followAsked = guid;
    }
}

void Hud::noteFollowEnd() {
    if (m_clickToMove.takeFollowEnded()) {
        m_followEvents.push_back({.begin = false, .name = {}});
    }
}

void Hud::startFollow(client::Session& session, const world::PlayerController& player, std::uint64_t guid) {
    const auto* self = session.objects().find(session.playerGuid());
    const auto* target = session.objects().find(guid);
    if (self == nullptr || target == nullptr || guid == self->guid()) {
        return;
    }
    // orig: 0x00729BD0 - a player, not charmed, of our faction group (or one of the templates unknown), and one we
    // cannot attack.
    const auto group = [this](const object::Object& o) {
        const auto* t = m_factions.find(o.u32(uf::UNIT_FIELD_FACTIONTEMPLATE));
        return t != nullptr ? std::optional(t->factionGroup) : std::nullopt;
    };
    const auto ours = group(*self);
    const auto theirs = group(*target);
    const bool valid = target->type() == net::ObjectTypeId::Player && target->u64(uf::UNIT_FIELD_CHARMEDBY) == 0 &&
                       (!ours || !theirs || *ours == *theirs) && !canAttack(*target, session);
    if (!valid) {
        gameError(session, "ERR_INVALID_FOLLOW_TARGET"); // 0x13B
        return;
    }
    if (static_cast<std::int32_t>(self->u32(uf::UNIT_FIELD_HEALTH)) < 1) {
        gameError(session, "ERR_PLAYER_DEAD"); // 0x87
        return;
    }
    if ((self->u32(uf::UNIT_FIELD_FLAGS) & kUnitFlagStunned) != 0) {
        gameError(session, "ERR_GENERIC_STUNNED"); // 0x1B2
        return;
    }
    if (self->u32(uf::UNIT_CHANNEL_SPELL) != 0) {
        gameError(session, "ERR_TOOBUSYTOFOLLOW"); // 0x147
        return;
    }
    // orig: 0x0072B4A0 -> 0x00727400 with the follow's 3 yards (9.0 at 0x00ADAAA0); a walk under way ends first.
    const bool started = m_clickToMove.start(ClickToMoveAction::Follow, guid, positionOf(*target, session.now()),
                                             kFollowArrival, clickToMoveMover(session, player), session.now());
    noteFollowEnd();
    if (!started) {
        gameError(session, "ERR_AUTOFOLLOW_TOO_FAR"); // 0x139, beyond 30 yards
        return;
    }
    m_teleportsSeen = player.teleports();
    m_followEvents.push_back({.begin = true, .name = std::string(nameOf(*target, session))}); // event 0x165
    log::debug("hud: following {:#x}", guid);
    if (session.standState() != 0) {
        session.requestStandState(0);
    }
}

void Hud::clickToMove(client::Session& session, world::PlayerController& player, world::PlayerInput& input) {
    clickToMoveStep(session, player, input);
    // orig: 0x0073DAB0 reads g_clickToMoveAction (0x00CA11F4) for the spine twist: not 0xD (none), ours takes it all.
    player.clickToMove = m_clickToMove.active();
}

void Hud::clickToMoveStep(client::Session& session, world::PlayerController& player, world::PlayerInput& input) {
    // orig: 0x007413F0 - after a stop that leaves us standing (MovementFlags & 0xC010FF clear) the pending
    // action runs (0x0071B1E0). An arrival that stopped nothing (we were not walking) waits for the next stop.
    const bool moving = (session.moverMovementFlags() & client::Session::kNoLootWhileFlags) != 0;
    finishClickToMoveArrival(session, player, moving);
    m_wasMoving = moving;
    if (const auto asked = std::exchange(m_followAsked, std::nullopt)) {
        startFollow(session, player, *asked);
    }
    if (!m_clickToMove.active()) {
        return;
    }
    // orig: every move call of ours that click-to-move did not make ends it (0x0072E5D0 and its siblings, the
    // mouse's set-facing 0x0072EA50), as do a knockback (0x0072D1B0) and a teleport (move event 0xC7).
    if (input.forward || input.backward || input.strafeLeft || input.strafeRight || input.turnLeft || input.turnRight ||
        input.jump || (input.steer && input.lookX != 0.0f) || player.moveState().launch ||
        player.teleports() != m_teleportsSeen) {
        log::debug("hud: click-to-move ended by our own movement");
        m_clickToMove.stop();
        noteFollowEnd();
        return;
    }
    const auto at = clickToMoveTargetPosition(session);
    const auto action = m_clickToMove.action();
    const auto step = m_clickToMove.update(clickToMoveMover(session, player), at, session.now());
    noteFollowEnd();
    if (step.facing) {
        player.faceToward(*step.facing);
    }
    // The client starts the run only while we are alive and in control; the controller holds a dead or rooted
    // player still by itself.
    input.forward = step.forward;
    if (m_clickToMove.action() == ClickToMoveAction::Follow && step.forward != m_followRuns) {
        log::debug("hud: follow {} at {:.2f} yards", step.forward ? "runs" : "stands",
                   at ? glm::distance(glm::vec3(player.position()), *at) : 0.0f);
    }
    m_followRuns = step.forward;
    if (step.arrival) {
        log::debug("hud: click-to-move arrived at {:#x}", step.arrival->guid);
        m_arrived = step.arrival;
    } else if (!m_clickToMove.active()) {
        log::debug("hud: click-to-move {}", action == ClickToMoveAction::TurnOnly ? "turned" : "gave up");
    }
}

void Hud::finishClickToMoveArrival(client::Session& session, world::PlayerController& player, bool moving) {
    if (!m_arrived || !m_wasMoving || moving) {
        return;
    }
    if (const auto* self = session.objects().find(session.playerGuid())) {
        m_selfPosition = ourPosition(session, &player, *self);
    }
    const ClickToMove::Arrival arrival = *m_arrived;
    m_arrived.reset();
    arrived(session, &player, arrival);
}

std::optional<glm::vec3> Hud::clickToMoveTargetPosition(client::Session& session) const {
    // orig: 0x007317A0's target - gone, on a taxi (UNIT_FIELD_FLAGS 0x100000), or dead when we came to talk.
    const auto* target = session.objects().find(m_clickToMove.target());
    if (target == nullptr) {
        return std::nullopt;
    }
    const bool unit = isUnit(*target);
    const bool gone = unit && ((target->u32(uf::UNIT_FIELD_FLAGS) & kUnitFlagTaxiFlight) != 0 ||
                               (static_cast<std::int32_t>(target->u32(uf::UNIT_FIELD_HEALTH)) < 1 &&
                                m_clickToMove.action() != ClickToMoveAction::Loot &&
                                m_clickToMove.action() != ClickToMoveAction::Skin));
    if (gone && !m_clickToMove.fixedDestination()) { // 4 and 10 test nothing about it (0x007317A0)
        return std::nullopt;
    }
    return positionOf(*target, session.now());
}

int Hud::reaction(const object::Object& unit, const object::Object& other, const client::Session& session) const {
    // A game object reacts as the unit that made it, else by its own faction template; without one it is neutral
    // (orig: 0x0070EDD0).
    const object::Object* subject = &unit;
    if (unit.type() == net::ObjectTypeId::GameObject) {
        const auto* creator = session.objects().find(unit.u64(uf::OBJECT_FIELD_CREATED_BY));
        if (creator == nullptr ||
            (creator->type() != net::ObjectTypeId::Unit && creator->type() != net::ObjectTypeId::Player)) {
            const std::uint32_t faction = unit.u32(uf::GAMEOBJECT_FACTION);
            return faction == 0 ? kReactionNeutral
                                : m_factions.reaction(faction, other.u32(uf::UNIT_FIELD_FACTIONTEMPLATE));
        }
        subject = creator;
    }
    return unitReaction(m_factions, *subject, other, session);
}

std::string_view Hud::nameOf(const object::Object& o, client::Session& session) {
    if (o.guid() == session.playerGuid()) {
        return session.character().name;
    }
    if (o.type() == net::ObjectTypeId::Player) {
        if (const auto* name = session.playerName(o.guid())) {
            return name->name;
        }
    } else if (const auto* creature = session.creatureName(o.u32(uf::OBJECT_FIELD_ENTRY), o.guid())) {
        return creature->name;
    }
    return {}; // asked; the answer comes in a later frame
}

// --- drawing -----------------------------------------------------------------------------------

void Hud::shadowed(const ui::Font& font, float x, float y, std::string_view text, vec4 color, float scale) {
    m_draw->text(font, x + 1, y + 1, text, {0, 0, 0, color.a}, scale);
    m_draw->text(font, x, y, text, color, scale);
}

void Hud::drawUnitFrame(float x, float y, const object::Object& o, client::Session& session, bool isTarget) {
    const ui::Rect frame{.x = x, .y = y, .w = kFrameW, .h = kFrameH};
    m_draw->rect(frame, kPanel);
    m_draw->border(frame, 1.0f,
                   isTarget ? reactionColor(reactionOf(o, session), o.type() == net::ObjectTypeId::Player) : kBorder);

    const std::string_view name = nameOf(o, session);
    shadowed(m_body, x + 8, y + 4, name.empty() ? "..." : name, kText);
    std::uint32_t rank = 0;
    if (o.type() == net::ObjectTypeId::Unit) {
        if (const auto* c = session.creatureName(o.u32(uf::OBJECT_FIELD_ENTRY), o.guid())) {
            rank = c->rank;
        }
    }
    UnitTextBuffer buf;
    const std::string_view level = levelText(o.u32(uf::UNIT_FIELD_LEVEL), rank, buf);
    shadowed(m_body, x + kFrameW - 8 - m_body.width(level), y + 4, level, kGold);

    const ui::Rect healthBar{.x = x + 8, .y = y + 26, .w = kFrameW - 16, .h = 14};
    const auto health = o.u32(uf::UNIT_FIELD_HEALTH);
    const auto maxHealth = o.u32(uf::UNIT_FIELD_MAXHEALTH);
    m_draw->rect(healthBar, kBarBack);
    if (maxHealth > 0) {
        const float f = std::clamp(static_cast<float>(health) / static_cast<float>(maxHealth), 0.0f, 1.0f);
        m_draw->rect({.x = healthBar.x, .y = healthBar.y, .w = healthBar.w * f, .h = healthBar.h}, kHealth);
    }
    m_draw->centred(m_body, healthBar, healthText(o, buf), isDead(o) ? kDead : kText, 0.8f);

    if (const auto power = powerShown(o)) {
        const ui::Rect powerBar{.x = x + 8, .y = y + 44, .w = kFrameW - 16, .h = 12};
        m_draw->rect(powerBar, kBarBack);
        const float f = std::clamp(static_cast<float>(power->current) / static_cast<float>(power->max), 0.0f, 1.0f);
        m_draw->rect({.x = powerBar.x, .y = powerBar.y, .w = powerBar.w * f, .h = powerBar.h},
                     kPowerColors[power->type]);
        m_draw->centred(m_body, powerBar, core::formatTo(buf, "{} / {}", power->current, power->max), kText, 0.75f);
    }
}

// Players other than us always (UnitNamePlayer* default 1); NPCs only when targeted or under the
// mouse (UnitNameNPC defaults to 0); our own never (UnitNameOwn 0). orig: the CVars FUN_007E6150.
void Hud::drawNames(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                    const world::Camera& camera) {
    session.objects().forEach([&](const object::Object& o) {
        if (!isUnit(o) || o.guid() == session.playerGuid()) {
            return;
        }
        const bool player = o.type() == net::ObjectTypeId::Player;
        if (!player && o.guid() != m_target && o.guid() != m_mouseOver) {
            return;
        }
        const auto unit = presenter.unitOf(o.guid());
        const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
        if (!bounds) {
            return;
        }
        const glm::dvec3 top = boundsTop(*bounds) + glm::dvec3(0.0, 0.0, 0.4);
        if (glm::distance(top, camera.position) > 100.0) {
            return; // the client's name distance is a CVar too
        }
        const auto at = projectToScreen(camera, top, m_width, m_height);
        if (!at || at->x < 0 || at->y < 0 || at->x > m_width || at->y > m_height) {
            return;
        }
        const std::string_view name = nameOf(o, session);
        if (name.empty()) {
            return;
        }
        const vec4 color = isDead(o) ? kDead : reactionColor(reactionOf(o, session), player);
        const float w = m_body.width(name);
        shadowed(m_body, at->x - w * 0.5f, at->y - m_body.lineHeight(), name, color);
    });
}

void Hud::setUnitNames(const ui::GameWorld* world, const core::CVarRegistry& cvars, ui::UnitNameStrings strings) {
    m_nameWorld = world;
    for (std::size_t i = 0; i < m_nameCVars.size(); ++i) {
        m_nameCVars.at(i) = cvars.find(ui::unitname::kCVars.at(i).cvar);
    }
    m_nameStrings = std::move(strings);
}

// orig: PlayerName.cpp - 0x007E6390 per unit (the show test, vtable +0xD0), 0x007E5640 (the text, vtable +0xCC; the
// colour, +0x78; the place, +0x20 raised by the text's lines). The client writes world text through UNIT_NAME_FONT
// (0x007E64D0) at 0.2 yards a line (taller units' bigger, 0x007E5420), so it shrinks with distance; openwow writes
// screen text as tall as that line projects at the point.
void Hud::drawUnitNames(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                        const world::Camera& camera) {
    std::uint32_t mask = 0;
    for (std::size_t i = 0; i < m_nameCVars.size(); ++i) {
        if (const auto* cvar = m_nameCVars.at(i); cvar != nullptr && cvar->getBool()) {
            mask |= ui::unitname::kCVars.at(i).bit;
        }
    }
    const auto now = session.now();
    for (auto& [guid, entry] : m_names) {
        entry.seen = false;
    }
    session.objects().forEach([&](const object::Object& o) {
        if (!ui::unitShowsName(*m_nameWorld, o, mask)) {
            return;
        }
        const auto self = o.guid() == session.playerGuid();
        const auto unit = self ? presenter.selfUnit() : presenter.unitOf(o.guid());
        const auto point =
            namePointFor(o, now, m_nameWorld, unit != 0 ? world.unitNamePoint(unit) : std::nullopt, self);
        auto& entry = m_names[o.guid()];
        entry.seen = true;
        if (entry.text.empty() || entry.mask != mask || static_cast<std::int32_t>(now - entry.refreshAt) >= 0) {
            auto text = ui::unitNameText(*m_nameWorld, o, mask, m_nameStrings);
            entry.text = std::move(text.text);
            entry.lines = text.lines;
            entry.mask = mask;
            entry.refreshAt = now + kNameRefreshMs;
        }
        const bool swingTarget = o.guid() == m_target && m_attacking == m_target && canAttack(o, session);
        // The client raises the point by the block's height (+0x30, lines times the line) and writes the block above
        // that: its last line ends one block over the point. A line is the font's size, 0.2 yards here.
        const double lineYards = ui::kUnitNameLineYards * ui::unitNameScale(*m_nameWorld, o);
        const double block = lineYards * entry.lines;
        const auto bottom = projectToScreen(camera, point + glm::dvec3(0.0, 0.0, block), m_width, m_height);
        const auto top = projectToScreen(camera, point + glm::dvec3(0.0, 0.0, 2.0 * block), m_width, m_height);
        if (!bottom || !top || top->y >= bottom->y) {
            return;
        }
        const float linePx = (bottom->y - top->y) / static_cast<float>(entry.lines);
        const float scale = linePx / m_body.pixelSize();
        const auto c =
            ui::unitNameColor(*m_nameWorld, o, swingTarget ? std::optional(m_attackPulse.at(now)) : std::nullopt);
        const vec4 color(static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f,
                         static_cast<float>(c.b) / 255.0f, static_cast<float>(c.a) / 255.0f);
        // The text block stands on the point: its last line ends there.
        float y = top->y;
        for (const auto line : std::views::split(std::string_view(entry.text), '\n')) {
            const std::string_view l(line.begin(), line.end());
            shadowed(m_body, bottom->x - (m_body.width(l, scale) * 0.5f), y, l, color, scale);
            y += linePx;
        }
    });
    std::erase_if(m_names, [](const auto& kv) { return !kv.second.seen; });
}

// A ring on the ground around the target, the width of its model (the client draws a decal,
// Spells\SelectionCircle; this is the outline only).
void Hud::drawSelectionRing(const object::Object& target, const client::Session& session, const world::World& world,
                            const ObjectPresenter& presenter, const world::Camera& camera) {
    const auto unit = presenter.unitOf(target.guid());
    const auto bounds = (unit != 0u) ? world.unitBounds(unit) : std::nullopt;
    if (!bounds) {
        return;
    }
    const glm::vec3 extent = bounds->max - bounds->min;
    const float scale = glm::length(bounds->axes[0]);
    const double radius = std::max(0.6, 0.5 * std::max(extent.x, extent.y) * scale);
    const glm::dvec3 centre = bounds->position + glm::dvec3(0.0, 0.0, 0.05);
    const vec4 color =
        isDead(target) ? kDead : reactionColor(reactionOf(target, session), target.type() == net::ObjectTypeId::Player);
    std::optional<glm::vec2> previous;
    for (int i = 0; i <= kRingSegments; ++i) {
        const double a = 2.0 * std::numbers::pi * i / kRingSegments;
        const auto at = projectToScreen(camera, centre + glm::dvec3(std::cos(a) * radius, std::sin(a) * radius, 0.0),
                                        m_width, m_height);
        if (at && previous) {
            m_draw->line(*previous, *at, 2.0f, color);
        }
        previous = at;
    }
}

// The numbers and words that float up from whoever was hit, and vanish (the client's CombatText,
// which fades and moves up over about a second and a half).
void Hud::drawCombatText(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                         const world::Camera& camera) {
    constexpr float kHeadHeight = 2.2f; // above our own feet, where our own text starts
    const auto now = session.now();
    for (const auto& f : m_floating) {
        glm::dvec3 top;
        if (f.guid == 0) {
            // Our own character has no world unit (the player controller draws it), so take the
            // position the server has for us.
            const auto* self = session.objects().find(session.playerGuid());
            if (self == nullptr) {
                continue;
            }
            const auto p = self->estimate(now).position;
            top = glm::dvec3(p.x, p.y, p.z + kHeadHeight);
        } else {
            const auto unit = presenter.unitOf(f.guid);
            const auto bounds = (unit != 0u) ? world.unitBounds(unit) : std::nullopt;
            if (!bounds) {
                continue;
            }
            top = boundsTop(*bounds) + glm::dvec3(0.0, 0.0, 0.2);
        }
        const auto at = projectToScreen(camera, top, m_width, m_height);
        if (!at) {
            continue;
        }
        const float t = static_cast<float>(now - f.born) / kFloatMs;
        const float rise = t * kFloatRise;
        const auto age = now - f.born;
        const auto ageMs = static_cast<float>(age);
        const float alpha = ageMs < kFadeStartMs
                                ? 1.0f
                                : 1.0f - ((ageMs - kFadeStartMs) / (static_cast<float>(kFloatMs) - kFadeStartMs));
        const float y = at->y - m_body.lineHeight() - rise - f.offset;
        const float w = m_body.width(f.text);
        shadowed(m_body, at->x - w * 0.5f, y, f.text,
                 vec4(f.color.r, f.color.g, f.color.b, f.color.a * std::clamp(alpha, 0.0f, 1.0f)));
    }
}

void Hud::draw(const gx::FrameContext& frame, client::Session& session, const world::World& world,
               const ObjectPresenter& presenter, const world::Camera& camera) {
    m_width = static_cast<float>(frame.extent.width);
    m_height = static_cast<float>(frame.extent.height);
    if (!m_drawn) {
        if (m_nameWorld != nullptr) {
            m_draw->begin(frame);
            drawUnitNames(session, world, presenter, camera);
            m_draw->end();
        }
        return;
    }
    m_draw->begin(frame);
    const auto* target = (m_target != 0u) ? session.objects().find(m_target) : nullptr;
    if (target != nullptr) {
        drawSelectionRing(*target, session, world, presenter, camera);
    }
    drawNames(session, world, presenter, camera);
    drawCombatText(session, world, presenter, camera);
    if (const auto* self = session.objects().find(session.playerGuid())) {
        drawUnitFrame(kMargin, kMargin, *self, session, false);
    }
    if (target != nullptr) {
        drawUnitFrame(kMargin * 2 + kFrameW, kMargin, *target, session, true);
        m_spellBar->drawTarget(*m_draw, m_body, *m_icons, session, target->guid(), kMargin * 2 + kFrameW,
                               kMargin + kFrameH + 4, kFrameW);
    }
    drawLifeState(session);
    drawMirrorTimers(session);
    drawChat(session);
    m_spellBar->draw(*m_draw, m_body, *m_icons, session, m_width, m_height, kMargin + kChatW + kMargin);
    m_draw->end();
}

// The interim chat box: the last lines at the bottom left, the edit line under them while it is open.
// The client's chat frame (fonts, channels, scrollback, the scroll wheel) is T-0114; this is the
// minimum a player needs to talk, to answer a whisper and to run a `.` command.
void Hud::drawChat(client::Session& session) {
    const float line = m_body.lineHeight() + 1.0f;
    const float boxW = kChatW;
    // The last lines that fit above the edit line, in a panel no taller than 60% of the window.
    const auto capacity = static_cast<std::size_t>(std::max(1.0f, std::floor((m_height * 0.6f) / line)));
    const std::size_t first = m_chat.size() > capacity ? m_chat.size() - capacity : 0;
    const float rows = static_cast<float>(m_chat.size() - first) + (m_chatOpen ? 2.0f : 1.0f);
    const float bottom = m_height - kMargin;
    const ui::Rect panel{.x = kMargin, .y = bottom - rows * line - 4.0f, .w = boxW, .h = rows * line + 4.0f};
    m_draw->rect(panel, kChatPanel);

    float y = panel.y + 3.0f;
    for (std::size_t i = first; i < m_chat.size(); ++i) {
        auto& entry = m_chat[i];
        // The name of a sender that the packet did not carry comes from the session's cache, which
        // asks the server for it - so the line is built again (and the name appears) as soon as the
        // answer is in, as long as it is still in the box. That is what the client does too.
        if (entry.needsName()) {
            if (const auto name = nameOf(entry.sender, session); !name.empty()) {
                entry.setName(name);
            }
        }
        shadowed(m_body, kMargin + 6.0f, y, entry.line, entry.color);
        y += line;
    }
    if (m_chatOpen) {
        const std::string_view typed = m_chatInput.text();
        shadowed(m_body, kMargin + 6.0f, y + line, typed, kGold);
        shadowed(m_body, kMargin + 6.0f + m_body.width(typed), y + line, "|", kGold); // the caret
    }
}

// What the client's unit frame says about our own life. The client draws "Release Spirit" on our
// frame while we lie dead, and a popup with the healer's name and Accept/Decline when someone offers
// to bring us back; there is no frame yet (T-0114), so this is our own text in the same corner.
void Hud::drawLifeState(const client::Session& session) {
    std::vector<std::string> lines;
    if (session.ghost()) {
        lines.emplace_back("You are a spirit");
    } else if (session.dead()) {
        lines.emplace_back(m_releasePressed ? "Releasing your spirit..."
                                            : "You are dead - press R to release your spirit");
    }
    if (m_resurrectRequest) {
        const auto& r = *m_resurrectRequest;
        std::string who = r.resurrectorName;
        if (who.empty()) {
            who = (r.resurrectionSickness != 0u) ? "An NPC" : "Someone";
        }
        lines.push_back(std::format("{} offers to resurrect you", who));
        lines.emplace_back("Y to accept, N to decline");
    }
    float y = kMargin + kFrameH + 8.0f;
    for (const auto& line : lines) {
        shadowed(m_body, kMargin, y, line, kDead);
        y += m_body.lineHeight() + 2.0f;
    }
}

// orig: MirrorTimer.lua's MirrorTimer_Show / MirrorTimerFrame_OnUpdate over the session's timers
// (NetClient_HandleMirrorTimer @ 0x00519A50). The label is the timer's spell when it names one,
// else GlobalStrings' BREATH_LABEL etc. (0x005199A0).
void Hud::drawMirrorTimers(const client::Session& session) {
    const auto& timers = session.mirrorTimers();
    for (auto& bar : m_mirrorBars) {
        if (!bar.type) {
            continue;
        }
        const auto type = *bar.type;
        if (type >= timers.size() || !timers[type]) {
            bar.type.reset(); // MIRROR_TIMER_STOP hides the frame
        }
    }
    for (std::uint32_t type = 0; type < timers.size(); ++type) {
        const auto& timer = timers[type];
        if (!timer) {
            continue;
        }
        auto* it = std::ranges::find(m_mirrorBars, std::optional{type}, &MirrorBar::type);
        if (it == m_mirrorBars.end()) {
            it = std::ranges::find(m_mirrorBars, std::optional<std::uint32_t>{}, &MirrorBar::type);
        }
        if (it->type == type && it->spellId == timer->spellId && !it->label.empty()) {
            continue;
        }
        it->type = type;
        it->spellId = timer->spellId;
        const auto* spell = (it->spellId != 0u) ? m_spellBar->book().find(it->spellId) : nullptr;
        it->label = (spell != nullptr) ? spell->name : m_spellBar->book().text(mirrorTimerLabelKey(type));
    }
    const auto now = session.now();
    float y = kMirrorTop;
    for (const auto& bar : m_mirrorBars) {
        if (!bar.type || *bar.type >= timers.size()) {
            y += kMirrorFrameH;
            continue;
        }
        const auto& timer = timers[*bar.type];
        if (!timer) {
            y += kMirrorFrameH;
            continue;
        }
        const ui::Rect back{
            .x = (m_width - kMirrorBarW) * 0.5f,
            .y = y + 2.0f,
            .w = kMirrorBarW,
            .h = kMirrorBarH,
        };
        m_draw->rect(back, kMirrorBack);
        const float fill = mirrorTimerFill(*timer, now);
        m_draw->rect({.x = back.x, .y = back.y, .w = back.w * fill, .h = back.h}, mirrorTimerColor(*bar.type));
        m_draw->border(back, 1.0f, kBorder);
        shadowed(m_body, back.x + (back.w - m_body.width(bar.label)) * 0.5f,
                 back.y + (back.h - m_body.lineHeight()) * 0.5f, bar.label, kText);
        y += kMirrorFrameH; // the frames are anchored one under the other, shown or not
    }
}

} // namespace ow::app
