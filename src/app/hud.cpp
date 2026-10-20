#include "hud.hpp"

#include "icons.hpp"
#include "online.hpp"
#include "screens.hpp"

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/gx/device.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/object/object_manager.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <span>

namespace ow::app {
namespace {

namespace uf = net::uf;
using glm::vec4;

constexpr vec4 kPanel{0.04f, 0.05f, 0.08f, 0.78f};
constexpr vec4 kBorder{0.42f, 0.36f, 0.20f, 1.0f};
constexpr vec4 kGold{1.00f, 0.82f, 0.00f, 1.0f};
constexpr vec4 kText{0.94f, 0.92f, 0.84f, 1.0f};
constexpr vec4 kBarBack{0.0f, 0.0f, 0.0f, 0.6f};
constexpr vec4 kHealth{0.0f, 0.8f, 0.0f, 1.0f};
constexpr vec4 kDead{0.5f, 0.5f, 0.5f, 1.0f};
// Chat: our own lines, whispers, channel lines, the server's, and the panel behind them.
constexpr vec4 kOurs{1.0f, 1.0f, 1.0f, 1.0f};
constexpr vec4 kWhisper{0.75f, 0.6f, 1.0f, 1.0f};
constexpr vec4 kChannel{0.65f, 0.9f, 0.65f, 1.0f};
constexpr vec4 kChatPanel{0.0f, 0.0f, 0.0f, 0.35f};
// Combat text: what we dealt, what we took, a crit, and the words for a refused swing. The client's
// own colours (CombatText.lua) are yellow crits, white damage and grey/white miss words.
constexpr vec4 kDamage{1.0f, 1.0f, 1.0f, 1.0f};
constexpr vec4 kDamageTaken{1.0f, 0.35f, 0.3f, 1.0f};
constexpr vec4 kCrit{1.0f, 0.82f, 0.0f, 1.0f};
constexpr vec4 kSpellDamage{1.0f, 1.0f, 0.3f, 1.0f};
constexpr vec4 kHeal{0.2f, 1.0f, 0.2f, 1.0f};
constexpr vec4 kMissWord{0.85f, 0.85f, 0.85f, 1.0f};
constexpr vec4 kErrorWord{1.0f, 0.4f, 0.4f, 1.0f};
// Name and ring colours by reaction: hostile, unfriendly, neutral, friendly; friendly players blue.
constexpr vec4 kHostile{1.0f, 0.15f, 0.1f, 1.0f};
constexpr vec4 kUnfriendly{1.0f, 0.5f, 0.0f, 1.0f};
constexpr vec4 kNeutral{1.0f, 1.0f, 0.0f, 1.0f};
constexpr vec4 kFriendly{0.25f, 1.0f, 0.25f, 1.0f};
constexpr vec4 kFriendlyPlayer{0.35f, 0.6f, 1.0f, 1.0f};

// The power bar colours by UNIT_FIELD_BYTES_0 byte 3 (FrameXML's PowerBarColor): mana, rage, focus,
// energy, happiness, runes, runic power.
constexpr vec4 kPowerColors[] = {{0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.5f, 0.25f, 1.0f},
                                 {1.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 1.0f, 1.0f}, {0.5f, 0.5f, 0.5f, 1.0f},
                                 {0.0f, 0.82f, 1.0f, 1.0f}};
// Rage and runic power are kept in tenths.
constexpr bool powerInTenths(std::uint8_t type) { return type == 1 || type == 6; }

constexpr float kFrameW = 232, kFrameH = 64, kMargin = 16;
constexpr float kChatW = 420;      // the chat box's width; the action bar keeps clear of it
constexpr float kClickSlop = 4.0f; // pixels a press may move and still be a click, not a drag
constexpr int kRingSegments = 40;
// How long a damage number stays up, how far it rises (pixels) and the fade at the end.
constexpr std::uint32_t kFloatMs = 1400;
constexpr float kFloatRise = 46.0f, kFadeStartMs = 700.0f;
// Numbers of several swings on one unit are stacked instead of drawn on top of each other.
constexpr float kFloatStack = 14.0f;
// The longest line the chat box takes (the client's chat frame is 255 wide; ours is a plain string).
constexpr std::size_t kMaxInput = 250;
// How often we ask for a swing again while the server refuses it (we are walking into reach), and
// how long we keep asking while standing next to it before the server's silence counts.
constexpr std::uint32_t kRetrySwingMs = 500, kServerRefusalMs = 1500;
// Close enough to ask for a swing (the server's own melee reach is about 5 yards), and close enough
// that the range cannot be the reason it will not fight (its reach grows with the target's size).
constexpr double kAskSwingRange = 6.0, kInReachForRefusal = 5.0;
// How long we keep after one target before deciding we cannot get at it (or that it will not let us).
constexpr std::uint32_t kReachTimeoutMs = 15000;

// UNIT_FIELD_FLAGS that make a unit no target for Tab: 0x2 non-attackable, 0x80 / 0x10000 /
// 0x100000 (the client's CanAttack rejects them too), 0x2000000 not selectable (orig: 0x00729740).
constexpr std::uint32_t kNoAttackFlags = 0x2 | 0x80 | 0x10000 | 0x100000 | 0x2000000;
constexpr std::uint32_t kUnitFlagPlayerControlled = 0x8;
constexpr std::uint32_t kDynamicFlagDead = 0x20;
// UNIT_FIELD_BYTES_2 byte 1.
constexpr std::uint8_t kPvpFlag = 0x1, kSanctuary = 0x8;
// UNIT_FIELD_FLAGS 0x2000000: not selectable at all (clicks pass through it).
constexpr std::uint32_t kNotSelectable = 0x2000000;

bool isUnit(const object::Object& o) {
    return o.type() == net::ObjectTypeId::Unit || o.type() == net::ObjectTypeId::Player;
}

bool isDead(const object::Object& o) {
    return (o.u32(uf::UNIT_FIELD_HEALTH) == 0 && o.u32(uf::UNIT_FIELD_MAXHEALTH) != 0) ||
           (o.u32(uf::UNIT_DYNAMIC_FLAGS) & kDynamicFlagDead) != 0;
}

// The word for a swing that dealt nothing, from the victim state SMSG_ATTACKERSTATEUPDATE carries.
// The client builds the same list from its own table (FUN_0074D4C0 / FUN_0074D4F0).
std::string_view missWord(std::uint32_t victimState) {
    switch (victimState) {
    case 2: return "Dodge";
    case 3: return "Parry";
    case 4:
    case 5: return "Block";
    case 6: return "Miss";
    default: return {};
    }
}

// What a refused swing says (FUN_006CEE70). The client puts these in the chat frame; there is no
// chat yet (T-0124), so they float over us instead.
std::string_view swingErrorText(net::SwingError error) {
    switch (error) {
    case net::SwingError::NotInRange: return "Out of range";
    case net::SwingError::BadFacing: return "Wrong facing";
    case net::SwingError::DeadTarget: return "Target is dead";
    case net::SwingError::CantAttack: return "Unable to attack";
    }
    return {};
}

vec4 reactionColor(int reaction, bool player) {
    if (reaction <= kReactionHostile) return kHostile;
    if (reaction == kReactionUnfriendly) return kUnfriendly;
    if (reaction == kReactionNeutral) return kNeutral;
    return player ? kFriendlyPlayer : kFriendly;
}

} // namespace

Hud::Hud(const gx::Device& device) : m_device(&device) {}

Hud::~Hud() {
    if (m_draw) m_draw->release(*m_device); // frames in flight may still read the 2D layer
}

std::expected<std::unique_ptr<Hud>, std::string> Hud::create(const gx::Device& device, vk::Format colorFormat,
                                                             const vfs::FileSystem& fs, const db::Database& db) {
    std::unique_ptr<Hud> hud(new Hud(device));
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) return std::unexpected(draw.error());
    hud->m_draw = std::move(*draw);
    const auto ttf = loadScreenFont(fs);
    if (ttf.empty()) return std::unexpected("hud: no font");
    auto body = hud->m_draw->addFont(std::as_bytes(std::span(ttf)), 15.0f);
    if (!body) return std::unexpected(body.error());
    hud->m_body = *body;
    gx::Uploader uploader(device);
    if (auto built = hud->m_draw->build(uploader); !built) return std::unexpected(built.error());
    hud->m_factions = Factions::load(db);
    hud->m_icons = std::make_unique<IconCache>(device, fs, *hud->m_draw);
    hud->m_spellBar = std::make_unique<SpellBar>(db, fs);
    return hud;
}

// --- input -------------------------------------------------------------------------------------

bool Hud::handle(const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        m_mouseX = e.motion.x;
        m_mouseY = e.motion.y;
        if (m_pressed) m_dragged += std::abs(e.motion.xrel) + std::abs(e.motion.yrel);
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e.button.button != SDL_BUTTON_LEFT && e.button.button != SDL_BUTTON_RIGHT) return true;
        m_pressed = true;
        m_pressX = e.button.x;
        m_pressY = e.button.y;
        m_dragged = 0;
        // The right button attacks: pressed on a hostile it starts, released it stops - the
        // vanilla "hold the button to attack" (Script_StartAttack / Script_StopAttack).
        if (e.button.button == SDL_BUTTON_RIGHT) {
            m_rightDown = true;
            m_rightClick = std::pair{e.button.x, e.button.y};
        }
        return true;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.button == SDL_BUTTON_RIGHT) m_rightDown = false;
        if (m_pressed && m_dragged <= kClickSlop && e.button.button == SDL_BUTTON_LEFT)
            m_click = std::pair{m_pressX, m_pressY};
        m_pressed = false;
        return true;
    case SDL_EVENT_TEXT_INPUT: {
        // Text goes to the chat box, which opens by itself - as in the client, where typing opens the
        // chat frame if it is closed. SDL gives a zero-terminated string.
        const std::string_view typed{e.text.text};
        if (!typed.empty() && typed.find('\0') == std::string_view::npos) typeChat(std::string{typed});
        return true;
    }
    case SDL_EVENT_KEY_DOWN:
        // While the chat line is open the keys are the line's, not the character's: that includes the
        // movement keys, which main.cpp keeps out of the player by asking chatOpen().
        if (m_chatOpen) {
            if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) {
                m_sendChatPressed = true;
            } else if (e.key.key == SDLK_BACKSPACE) {
                backspaceChat();
            } else if (e.key.key == SDLK_ESCAPE) {
                cancelChat();
            }
            return true; // no Tab, no target, no attack while typing
        }
        if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) {
            openChat();
            return true;
        }
        if (e.key.key == SDLK_TAB) {
            m_tabPressed = true;
            m_tabReverse = (e.key.mod & SDL_KMOD_SHIFT) != 0;
            return true;
        }
        // Death and ghost: our own stand-ins for the client's buttons. The client puts "Release
        // Spirit" on the unit frame and a spirit healer's "Accept"/"Decline" in a popup; there is no
        // frame yet (T-0114), so R releases, Y accepts and N declines - each only when it applies.
        if (e.key.key == SDLK_R) {
            m_releaseSpirit = true;
            return true;
        }
        if (e.key.key == SDLK_Y) {
            m_acceptResurrect = true;
            return true;
        }
        if (e.key.key == SDLK_N) {
            m_declineResurrect = true;
            return true;
        }
        if (m_spellBar->key(e.key.key)) return true; // 1..9, 0, -, =: the first action bar
        if (e.key.key == SDLK_ESCAPE && m_casting) { // the client's Escape stops a cast first...
            m_cancelCastPressed = true;
            return true;
        }
        if (e.key.key == SDLK_ESCAPE && m_target != 0) { // ... then clears the target
            m_clearPressed = true;
            return true;
        }
        return e.key.key != SDLK_ESCAPE;
    default: return true;
    }
}

// The name to show for a sender: the packet carries one only for the types that have no name of
// their own, so the rest come from the name cache (which asks the server once per guid).
std::string Hud::nameOf(std::uint64_t guid, client::Session& session) const {
    if (guid == session.playerGuid()) return session.character().name;
    if (const auto* n = session.playerName(guid)) return n->name;
    return {};
}

void Hud::openChat() {
    m_chatOpen = true;
    m_chatInput.clear();
}

void Hud::typeChat(const std::string& text) {
    if (!m_chatOpen) openChat();
    // The client's chat line takes what fits; ours grows until the box is full.
    if (m_chatInput.size() + text.size() > kMaxInput) return;
    m_chatInput += text;
}

void Hud::backspaceChat() {
    if (m_chatInput.empty()) return;
    // Only whole UTF-8 sequences go: a half code point would be sent as broken text.
    std::size_t cut = m_chatInput.size() - 1;
    while (cut > 0 && (static_cast<unsigned char>(m_chatInput[cut]) & 0xC0) == 0x80) --cut;
    m_chatInput.erase(cut);
}

// What a line means is net::parseChatCommand's business (it is the client's own command table that
// this stands in for, until the real chat frame arrives with T-0114); here we only turn the answer
// into the packet it asks for.
void Hud::say(client::Session& session, const std::string& text) {
    const auto command = net::parseChatCommand(text);
    if (!command) return; // empty, or a "/w" without a name or a message: the client refuses those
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
    const auto line = std::exchange(m_chatInput, std::string());
    m_chatOpen = false;
    say(session, line);
}

void Hud::setTarget(client::Session& session, std::uint64_t guid) {
    if (guid == m_target) return;
    m_target = guid;
    session.setSelection(guid);
    log::debug("hud: target {:#x}", guid);
}

std::uint64_t Hud::unitAt(float x, float y, const client::Session& session, const world::World& world,
                          const ObjectPresenter& presenter, const world::Camera& camera) const {
    if (m_width <= 0 || m_height <= 0 || x < 0 || y < 0) return 0;
    const Ray ray = screenRay(camera, x, y, m_width, m_height);
    std::uint64_t best = 0;
    double bestDistance = camera.farPlane;
    session.objects().forEach([&](const object::Object& o) {
        if (!isUnit(o) || o.guid() == session.playerGuid() || (o.u32(uf::UNIT_FIELD_FLAGS) & kNotSelectable)) return;
        const auto unit = presenter.unitOf(o.guid());
        const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
        if (!bounds) return;
        if (const auto d = rayBoxDistance(ray, *bounds); d && *d < bestDistance) {
            bestDistance = *d;
            best = o.guid();
        }
    });
    return best;
}

// The candidates: living units we can attack (the client's CanAttack, without duels and the finer
// PvP rules), measured from where we stand and face.
bool Hud::canAttack(const object::Object& o, const client::Session& session) const {
    const auto* self = session.objects().find(session.playerGuid());
    if (!self || o.guid() == self->guid()) return false;
    if (!isUnit(o) || isDead(o)) return false;
    if (o.u32(uf::UNIT_FIELD_FLAGS) & kNoAttackFlags) return false;
    if (o.byte(uf::UNIT_FIELD_BYTES_2, 1) & kSanctuary) return false;
    // Not friendly (or better): CGUnit_C::IsFriendlyTo is UnitReaction(other) >= 4, so a neutral
    // unit is still attackable, exactly as in the client (orig: 0x00514050).
    if (m_factions.reaction(self->u32(uf::UNIT_FIELD_FACTIONTEMPLATE), o.u32(uf::UNIT_FIELD_FACTIONTEMPLATE)) >=
        kReactionFriendly)
        return false;
    // Another player (or a pet) only when it is flagged for PvP.
    if ((o.u32(uf::UNIT_FIELD_FLAGS) & kUnitFlagPlayerControlled) && !(o.byte(uf::UNIT_FIELD_BYTES_2, 1) & kPvpFlag))
        return false;
    return true;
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
    if (!self) {
        log::debug("hud: --attack-after, but we are not in the object manager yet");
        return nullptr;
    }
    const auto here = self->estimate(session.now()).position;
    const object::Object* best = nullptr;
    double bestSq = kReach * kReach;
    int units = 0, refused = 0;
    session.objects().forEach([&](const object::Object& o) {
        if (!isUnit(o) || o.guid() == self->guid()) return;
        ++units;
        if (m_refused.contains(o.guid())) {
            ++refused;
            return;
        }
        if (!canAttack(o, session)) return;
        const auto p = o.estimate(session.now()).position;
        const double dx = p.x - here.x, dy = p.y - here.y, dz = p.z - here.z;
        if (const double sq = dx * dx + dy * dy + dz * dz; sq < bestSq) {
            bestSq = sq;
            best = &o;
        }
    });
    log::debug("hud: --attack-after: {} units in reach, {} refused by the server, nearest {:.1f} y", units, refused,
               std::sqrt(bestSq));
    return best;
}

void Hud::tab(client::Session& session, bool reverse) {
    const auto* self = session.objects().find(session.playerGuid());
    if (!self) return;
    const auto selfTemplate = self->u32(uf::UNIT_FIELD_FACTIONTEMPLATE);
    const auto here = self->estimate(session.now());
    const glm::vec3 from(here.position.x, here.position.y, here.position.z);
    const auto collect = [&] {
        std::vector<TabCandidate> out;
        session.objects().forEach([&](const object::Object& o) {
            if (!canAttack(o, session)) return;
            const auto p = o.estimate(session.now()).position;
            if (auto c = tabCandidate(o.guid(), from, here.orientation, glm::vec3(p.x, p.y, p.z))) out.push_back(*c);
        });
        return out;
    };
    const auto valid = [&](std::uint64_t guid) {
        const auto* o = session.objects().find(guid);
        return o && canAttack(*o, session);
    };
    if (const auto next = m_tab.next(reverse, session.now(), m_target, collect, valid)) {
        if (const auto* o = session.objects().find(*next))
            log::debug("hud: tab -> {:#x} (template {} vs our {}, reaction {})", *next,
                       o->u32(uf::UNIT_FIELD_FACTIONTEMPLATE), selfTemplate,
                       m_factions.reaction(selfTemplate, o->u32(uf::UNIT_FIELD_FACTIONTEMPLATE)));
        setTarget(session, *next);
    }
}

// Starting an attack: target it, turn to face it (the client sends MSG_MOVE_SET_FACING before the
// swing, which our mover does on the next frame) and ask the server for a swing. While we are out
// of reach the server refuses it, and we ask again as we walk closer - the client's auto-attack
// behaves the same way.
void Hud::attack(client::Session& session, world::PlayerController* player, const object::Object& target) {
    setTarget(session, target.guid());
    if (player) {
        const auto& self = player->position();
        const auto at = target.estimate(session.now()).position;
        // World orientation: 0 = north (+x), growing towards +y (west) - the same angle the
        // movement packets carry, so atan2(y, x) is the facing.
        player->faceToward(std::atan2(at.y - self.y, at.x - self.x));
        player->setCombatTarget(glm::dvec3(at.x, at.y, at.z));
    }
    m_attacking = target.guid();
    m_lastSwingAsk = 0;
    m_attackStartedAt = session.now();
    m_hitsOnTarget = 0;
    m_inReachSince = 0;
    session.attack(target.guid());
    const auto at0 = target.estimate(session.now()).position;
    const double away = player ? glm::distance(player->position(), glm::dvec3(at0.x, at0.y, at0.z)) : 0.0;
    log::debug("hud: attacking {:#x} (entry {}, type {}, {:.1f} yards away)", target.guid(),
               target.u32(uf::OBJECT_FIELD_ENTRY), static_cast<int>(std::to_underlying(target.type())), away);
}

void Hud::stopAttack(client::Session& session) {
    if (m_attacking == 0) return;
    m_attacking = 0;
    session.stopAttack();
    log::debug("hud: stopped attacking");
}

// Asking again while we close the distance: the server refuses a swing it considers out of reach, so
// an attack that starts far away only begins once we are close. We therefore walk towards the target
// silently and only send swings once it is within kAskSwingRange - the client checks the same thing
// locally (CGUnit_C::MeleeAttack) instead of asking and being refused. The walk itself is the player
// controller's (setCombatTarget).
void Hud::retryAttack(client::Session& session, world::PlayerController* player) {
    if (m_attacking == 0) return;
    const auto* target = session.objects().find(m_attacking);
    if (!target) {
        stopAttack(session);
        if (player) player->setCombatTarget(std::nullopt);
        return;
    }
    const auto now = session.now();
    const auto at = target->estimate(now).position;
    double away = 0.0;
    if (player) {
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
        if (m_inReachSince == 0) m_inReachSince = now;
        if (!session.attacking() && now - m_inReachSince >= kServerRefusalMs) {
            log::debug("hud: the server will not fight {:#x} at {:.1f} y, moving on", m_attacking, away);
            refuseTarget(session);
            return;
        }
    } else {
        m_inReachSince = 0;
    }
    if (away > kAskSwingRange) return; // still walking over there; nothing to ask yet
    if (now < m_lastSwingAsk + kRetrySwingMs) return;
    m_lastSwingAsk = now;
    session.attack(m_attacking);
    log::debug("hud: asking for a swing at {:#x} ({:.1f} y)", m_attacking, away);
}

// The damage text. The client's CombatText floats up from the victim's middle for a moment; we do
// the same, in the draw() pass, from what the session collected here.
void Hud::collectCombatText(client::Session& session) {
    const auto now = session.now();
    std::erase_if(m_floating, [&](const FloatingText& f) { return now - f.born >= kFloatMs; });
    const auto push = [&](std::uint64_t guid, std::string text, glm::vec4 color) {
        float offset = 0.0f;
        for (const auto& f : m_floating)
            if (f.guid == guid && now - f.born < 400) offset += kFloatStack;
        m_floating.push_back({guid, std::move(text), color, now, offset});
    };
    for (const auto& event : session.takeCombatEvents()) {
        if (event.target == m_attacking) ++m_hitsOnTarget; // it is being hit after all
        const auto word = missWord(event.victimState);
        if (!word.empty() && event.damage == 0) {
            push(event.target, std::string(word), kMissWord);
            log::debug("hud: {:#x} -> {:#x}: {}", event.attacker, event.target, word);
            continue;
        }
        const bool taken = event.target == session.playerGuid();
        if (event.heal) {
            push(event.target, std::format("+{}", event.damage), kHeal);
            continue;
        }
        // A spell's damage is yellow over the victim, a swing's white (the client's CombatText).
        const vec4 color = event.crit ? kCrit : taken ? kDamageTaken : event.spellId ? kSpellDamage : kDamage;
        push(event.target, std::format("{}", event.damage), color);
        log::debug("hud: {:#x} -> {:#x}: {}{} at {:.1f}s", event.attacker, event.target, event.crit ? "critical " : "",
                   event.damage, event.at / 1000.0);
    }
    for (const auto error : session.takeSwingErrors()) {
        push(0, std::string(swingErrorText(error)), kErrorWord);
        // Out of range and wrong facing are not refusals of the target, only of the moment: we are
        // walking towards it and asking again. "Cannot attack" and "dead target" are about the target.
        if (error == net::SwingError::CantAttack || error == net::SwingError::DeadTarget) refuseTarget(session);
    }
}

// The server will not have this one: stop asking and let the picker choose again. Our faction
// reaction is not the server's (T-0122), so a rabbit or a turkey can look hostile here and be
// refused there - exactly what happens in the client when you try to attack one.
void Hud::refuseTarget(client::Session& session) {
    if (m_attacking == 0 || m_refused.contains(m_attacking)) return;
    const auto guid = m_attacking;
    m_refused.insert(guid);
    stopAttack(session);
    log::debug("hud: the server refused {:#x}, not trying it again", guid);
    if (m_rightDown) m_attackNearest = true; // keep looking while the button is still held
}

void Hud::update(client::Session& session, world::PlayerController* player, const world::World& world,
                 const ObjectPresenter& presenter, const world::Camera& camera) {
    if (m_target != 0 && session.objects().find(m_target) == nullptr) m_target = 0; // gone: out of range
    if (m_attacking != 0 && session.objects().find(m_attacking) == nullptr) m_attacking = 0;
    // Death, ghost and the requests around them. Nothing else in the HUD applies while we are dead:
    // no target, no attack, no picking - the client takes the input away the same way.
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
    if (m_sendChatPressed) {
        m_sendChatPressed = false;
        sendChat(session);
    }
    if (m_cancelCastPressed) m_spellBar->cancel(session);
    m_cancelCastPressed = false;
    if (m_clearPressed) setTarget(session, 0);
    if (m_tabPressed && !session.dead()) tab(session, m_tabReverse);
    if (m_click && !session.dead()) {
        log::debug("hud: click at ({:.0f}, {:.0f})", m_click->first, m_click->second);
        // A click on nothing clears the target, as in the client.
        setTarget(session, unitAt(m_click->first, m_click->second, session, world, presenter, camera));
    }
    // The right button: press on a hostile attacks it, release stops (vanilla auto-attack). While we
    // are dead or a spirit there is nothing to attack (the client refuses it the same way).
    if (m_attackNearest && !session.dead()) {
        m_attackNearest = false;
        m_rightDown = true;
        if (const auto* o = nearestAttackable(session)) attack(session, player, *o);
    }
    if ((m_rightClick || m_attackPressed != 0) && !session.dead()) {
        const auto press = m_attackPressed != 0
                               ? m_attackPressed
                               : unitAt(m_rightClick->first, m_rightClick->second, session, world, presenter, camera);
        if (const auto* o = session.objects().find(press)) {
            if (canAttack(*o, session)) {
                attack(session, player, *o);
            } else {
                setTarget(session, press); // friendly: the client targets it and swings at nothing
            }
        }
    }
    if (!m_rightDown && m_attacking != 0) stopAttack(session);
    if (m_attacking != 0 && session.attacking() == false) retryAttack(session, player);
    m_clearPressed = m_tabPressed = m_tabReverse = false;
    m_acceptResurrect = m_declineResurrect = false;
    m_click.reset();
    m_rightClick.reset();
    m_attackPressed = 0;
    m_mouseOver = m_pressed ? 0 : unitAt(m_mouseX, m_mouseY, session, world, presenter, camera);
    if (std::exchange(m_targetNearest, false) && m_target == 0 && !session.dead())
        if (const auto* o = nearestAttackable(session)) setTarget(session, o->guid());
    SpellBar::Target spellTarget{m_target};
    if (const auto* o = m_target ? session.objects().find(m_target) : nullptr) {
        spellTarget.hostile = canAttack(*o, session);
        spellTarget.friendly = reactionOf(*o, session) >= kReactionFriendly;
    }
    m_spellBar->update(session, player, spellTarget);
    if (m_spellBar->takeAttackToggle()) {
        // Auto Attack on the bar: the swing the right button starts, but it stays on until pressed again.
        if (m_attacking != 0) {
            m_rightDown = false;
        } else if (const auto* o = m_target ? session.objects().find(m_target) : nullptr; o && canAttack(*o, session)) {
            attack(session, player, *o);
            m_rightDown = true;
        }
    }
    m_casting = session.spells().castOf(session.playerGuid()) != nullptr;
    collectCombatText(session);
    // Chat: keep what the session drained, and put our own lines in as we send them (the server
    // does not echo them back).
    for (const auto& line : session.takeChatLines()) {
        ChatEntry entry;
        entry.sender = line.sender;
        entry.type = line.type;
        entry.notification = line.notification;
        entry.ours = line.sender == session.playerGuid();
        // Only what the packet carried; a missing sender name is filled in at draw time.
        entry.name = line.senderName;
        entry.text = line.text;
        m_chat.push_back(std::move(entry));
    }
    if (m_chat.size() > kMaxChatLines) m_chat.erase(m_chat.begin(), m_chat.end() - kMaxChatLines);

    // What the server made of CMSG_SET_SELECTION: our own UNIT_FIELD_TARGET (debug output only).
    if (const auto* self = session.objects().find(session.playerGuid())) {
        if (const auto serverTarget = self->u64(uf::UNIT_FIELD_TARGET); serverTarget != m_serverTarget) {
            m_serverTarget = serverTarget;
            log::debug("hud: the server has our target as {:#x}", serverTarget);
        }
    }
}

// --- names -------------------------------------------------------------------------------------

int Hud::reactionOf(const object::Object& o, const client::Session& session) const {
    const auto* self = session.objects().find(session.playerGuid());
    if (!self || o.guid() == self->guid()) return kReactionFriendly;
    return m_factions.reaction(self->u32(uf::UNIT_FIELD_FACTIONTEMPLATE), o.u32(uf::UNIT_FIELD_FACTIONTEMPLATE));
}

std::string Hud::nameOf(const object::Object& o, client::Session& session) const {
    if (o.guid() == session.playerGuid()) return session.character().name;
    if (o.type() == net::ObjectTypeId::Player) {
        if (const auto* name = session.playerName(o.guid())) return name->name;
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
    const ui::Rect frame{x, y, kFrameW, kFrameH};
    m_draw->rect(frame, kPanel);
    m_draw->border(frame, 1.0f,
                   isTarget ? reactionColor(reactionOf(o, session), o.type() == net::ObjectTypeId::Player) : kBorder);

    const std::string name = nameOf(o, session);
    shadowed(m_body, x + 8, y + 4, name.empty() ? "..." : name, kText);
    std::string level = std::format("{}", o.u32(uf::UNIT_FIELD_LEVEL));
    if (o.type() == net::ObjectTypeId::Unit) {
        if (const auto* c = session.creatureName(o.u32(uf::OBJECT_FIELD_ENTRY), o.guid())) {
            if (c->rank == 1 || c->rank == 2) level += "+"; // elite, rare elite
            if (c->rank == 3) level = "??";                 // boss
        }
    }
    shadowed(m_body, x + kFrameW - 8 - m_body.width(level), y + 4, level, kGold);

    const ui::Rect healthBar{x + 8, y + 26, kFrameW - 16, 14};
    const auto health = o.u32(uf::UNIT_FIELD_HEALTH), maxHealth = o.u32(uf::UNIT_FIELD_MAXHEALTH);
    m_draw->rect(healthBar, kBarBack);
    if (maxHealth > 0) {
        const float f = std::clamp(static_cast<float>(health) / static_cast<float>(maxHealth), 0.0f, 1.0f);
        m_draw->rect({healthBar.x, healthBar.y, healthBar.w * f, healthBar.h}, kHealth);
    }
    const std::string healthText = isDead(o) ? "Dead" : std::format("{} / {}", health, maxHealth);
    m_draw->centred(m_body, healthBar, healthText, isDead(o) ? kDead : kText, 0.8f);

    const auto powerType = o.byte(uf::UNIT_FIELD_BYTES_0, 3);
    if (powerType < std::size(kPowerColors)) {
        const auto field = static_cast<std::uint16_t>(uf::UNIT_FIELD_POWER1 + powerType);
        const auto maxField = static_cast<std::uint16_t>(uf::UNIT_FIELD_MAXPOWER1 + powerType);
        auto power = o.u32(field), maxPower = o.u32(maxField);
        if (maxPower > 0) {
            if (powerInTenths(powerType)) {
                power /= 10;
                maxPower /= 10;
            }
            const ui::Rect powerBar{x + 8, y + 44, kFrameW - 16, 12};
            m_draw->rect(powerBar, kBarBack);
            const float f = std::clamp(static_cast<float>(power) / static_cast<float>(maxPower), 0.0f, 1.0f);
            m_draw->rect({powerBar.x, powerBar.y, powerBar.w * f, powerBar.h}, kPowerColors[powerType]);
            m_draw->centred(m_body, powerBar, std::format("{} / {}", power, maxPower), kText, 0.75f);
        }
    }
}

// Players other than us always (UnitNamePlayer* default 1); NPCs only when targeted or under the
// mouse (UnitNameNPC defaults to 0); our own never (UnitNameOwn 0). orig: the CVars FUN_007E6150.
void Hud::drawNames(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                    const world::Camera& camera) {
    session.objects().forEach([&](const object::Object& o) {
        if (!isUnit(o) || o.guid() == session.playerGuid()) return;
        const bool player = o.type() == net::ObjectTypeId::Player;
        if (!player && o.guid() != m_target && o.guid() != m_mouseOver) return;
        const auto unit = presenter.unitOf(o.guid());
        const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
        if (!bounds) return;
        const glm::dvec3 top = boundsTop(*bounds) + glm::dvec3(0.0, 0.0, 0.4);
        if (glm::distance(top, camera.position) > 100.0) return; // the client's name distance is a CVar too
        const auto at = projectToScreen(camera, top, m_width, m_height);
        if (!at || at->x < 0 || at->y < 0 || at->x > m_width || at->y > m_height) return;
        const std::string name = nameOf(o, session);
        if (name.empty()) return;
        const vec4 color = isDead(o) ? kDead : reactionColor(reactionOf(o, session), player);
        const float w = m_body.width(name);
        shadowed(m_body, at->x - w * 0.5f, at->y - m_body.lineHeight(), name, color);
    });
}

// A ring on the ground around the target, the width of its model (the client draws a decal,
// Spells\SelectionCircle; this is the outline only).
void Hud::drawSelectionRing(const object::Object& target, const client::Session& session, const world::World& world,
                            const ObjectPresenter& presenter, const world::Camera& camera) {
    const auto unit = presenter.unitOf(target.guid());
    const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
    if (!bounds) return;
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
        if (at && previous) m_draw->line(*previous, *at, 2.0f, color);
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
            if (!self) continue;
            const auto p = self->estimate(now).position;
            top = glm::dvec3(p.x, p.y, p.z + kHeadHeight);
        } else {
            const auto unit = presenter.unitOf(f.guid);
            const auto bounds = unit ? world.unitBounds(unit) : std::nullopt;
            if (!bounds) continue;
            top = boundsTop(*bounds) + glm::dvec3(0.0, 0.0, 0.2);
        }
        const auto at = projectToScreen(camera, top, m_width, m_height);
        if (!at) continue;
        const float t = static_cast<float>(now - f.born) / kFloatMs;
        const float rise = t * kFloatRise;
        const auto age = now - f.born;
        const float alpha = age < kFadeStartMs ? 1.0f : 1.0f - (age - kFadeStartMs) / (kFloatMs - kFadeStartMs);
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
    m_draw->begin(frame);
    const auto* target = m_target ? session.objects().find(m_target) : nullptr;
    if (target) drawSelectionRing(*target, session, world, presenter, camera);
    drawNames(session, world, presenter, camera);
    drawCombatText(session, world, presenter, camera);
    if (const auto* self = session.objects().find(session.playerGuid()))
        drawUnitFrame(kMargin, kMargin, *self, session, false);
    if (target) {
        drawUnitFrame(kMargin * 2 + kFrameW, kMargin, *target, session, true);
        m_spellBar->drawTarget(*m_draw, m_body, *m_icons, session, target->guid(), kMargin * 2 + kFrameW,
                               kMargin + kFrameH + 4, kFrameW);
    }
    drawLifeState(session);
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
    const ui::Rect panel{kMargin, bottom - rows * line - 4.0f, boxW, rows * line + 4.0f};
    m_draw->rect(panel, kChatPanel);

    float y = panel.y + 3.0f;
    for (std::size_t i = first; i < m_chat.size(); ++i) {
        auto& entry = m_chat[i];
        // The name of a sender that the packet did not carry comes from the session's cache, which
        // asks the server for it - so the line is drawn again (and the name appears) as soon as the
        // answer is in, as long as it is still in the box. That is what the client does too.
        if (entry.name.empty() && !entry.notification && entry.sender != 0) entry.name = nameOf(entry.sender, session);
        std::string prefix;
        glm::vec4 color = kText;
        // The server's own lines: a notification, or the type-0 system messages (module
        // announcements, zone names, most of what a fresh server says on login).
        if (entry.notification || entry.type == net::ChatType::System) {
            prefix = "[server] ";
            color = kGold;
        } else if (entry.type == net::ChatType::Whisper || entry.type == net::ChatType::WhisperInform) {
            prefix = entry.ours ? "to " + entry.name + ": " : entry.name + " whispers: ";
            color = kWhisper;
        } else if (entry.type == net::ChatType::Channel) {
            prefix = "[" + std::string(entry.name.empty() ? entry.text : entry.name) + "] ";
            color = kChannel;
        } else if (!entry.name.empty()) {
            prefix = entry.name + ": ";
            color = entry.ours ? kOurs : kText;
        }
        shadowed(m_body, kMargin + 6.0f, y, prefix + net::stripChatCodes(entry.text), color);
        y += line;
    }
    if (m_chatOpen) shadowed(m_body, kMargin + 6.0f, y + line, m_chatInput + "|", kGold);
}

// What the client's unit frame says about our own life. The client draws "Release Spirit" on our
// frame while we lie dead, and a popup with the healer's name and Accept/Decline when someone offers
// to bring us back; there is no frame yet (T-0114), so this is our own text in the same corner.
void Hud::drawLifeState(const client::Session& session) {
    std::vector<std::string> lines;
    if (session.ghost()) {
        lines.push_back("You are a spirit");
    } else if (session.dead()) {
        lines.push_back(m_releasePressed ? "Releasing your spirit..."
                                         : "You are dead - press R to release your spirit");
    }
    if (m_resurrectRequest) {
        const auto& r = *m_resurrectRequest;
        const std::string who =
            r.resurrectorName.empty() ? (r.resurrectionSickness ? "An NPC" : "Someone") : r.resurrectorName;
        lines.push_back(std::format("{} offers to resurrect you", who));
        lines.push_back("Y to accept, N to decline");
    }
    float y = kMargin + kFrameH + 8.0f;
    for (const auto& line : lines) {
        shadowed(m_body, kMargin, y, line, kDead);
        y += m_body.lineHeight() + 2.0f;
    }
}

} // namespace ow::app
