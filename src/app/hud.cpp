#include "hud.hpp"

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
constexpr float kClickSlop = 4.0f; // pixels a press may move and still be a click, not a drag
constexpr int kRingSegments = 40;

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
        return true;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (m_pressed && m_dragged <= kClickSlop) m_click = std::pair{m_pressX, m_pressY};
        m_pressed = false;
        return true;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.key == SDLK_TAB) {
            m_tabPressed = true;
            m_tabReverse = (e.key.mod & SDL_KMOD_SHIFT) != 0;
            return true;
        }
        if (e.key.key == SDLK_ESCAPE && m_target != 0) { // the client's Escape clears the target first
            m_clearPressed = true;
            return true;
        }
        return e.key.key != SDLK_ESCAPE;
    default: return true;
    }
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

// The candidates: living units we can attack (the client's CanAttack, without duels and the
// finer PvP rules), measured from where we stand and face.
void Hud::tab(client::Session& session, bool reverse) {
    const auto* self = session.objects().find(session.playerGuid());
    if (!self) return;
    const auto selfTemplate = self->u32(uf::UNIT_FIELD_FACTIONTEMPLATE);
    const auto here = self->estimate(session.now());
    const glm::vec3 from(here.position.x, here.position.y, here.position.z);
    const auto attackable = [&](const object::Object& o) {
        if (!isUnit(o) || o.guid() == self->guid() || isDead(o)) return false;
        if (o.u32(uf::UNIT_FIELD_FLAGS) & kNoAttackFlags) return false;
        if (o.byte(uf::UNIT_FIELD_BYTES_2, 1) & kSanctuary) return false;
        if (m_factions.reaction(selfTemplate, o.u32(uf::UNIT_FIELD_FACTIONTEMPLATE)) >= kReactionFriendly) return false;
        // Another player (or a pet) only when it is flagged for PvP.
        if ((o.u32(uf::UNIT_FIELD_FLAGS) & kUnitFlagPlayerControlled) &&
            !(o.byte(uf::UNIT_FIELD_BYTES_2, 1) & kPvpFlag))
            return false;
        return true;
    };
    const auto collect = [&] {
        std::vector<TabCandidate> out;
        session.objects().forEach([&](const object::Object& o) {
            if (!attackable(o)) return;
            const auto p = o.estimate(session.now()).position;
            if (auto c = tabCandidate(o.guid(), from, here.orientation, glm::vec3(p.x, p.y, p.z))) out.push_back(*c);
        });
        return out;
    };
    const auto valid = [&](std::uint64_t guid) {
        const auto* o = session.objects().find(guid);
        return o && attackable(*o);
    };
    if (const auto next = m_tab.next(reverse, session.now(), m_target, collect, valid)) {
        if (const auto* o = session.objects().find(*next))
            log::debug("hud: tab -> {:#x} (template {} vs our {}, reaction {})", *next,
                       o->u32(uf::UNIT_FIELD_FACTIONTEMPLATE), selfTemplate,
                       m_factions.reaction(selfTemplate, o->u32(uf::UNIT_FIELD_FACTIONTEMPLATE)));
        setTarget(session, *next);
    }
}

void Hud::update(client::Session& session, const world::World& world, const ObjectPresenter& presenter,
                 const world::Camera& camera) {
    if (m_target != 0 && session.objects().find(m_target) == nullptr) m_target = 0; // gone: out of range
    if (m_clearPressed) setTarget(session, 0);
    if (m_tabPressed) tab(session, m_tabReverse);
    if (m_click) {
        log::debug("hud: click at ({:.0f}, {:.0f})", m_click->first, m_click->second);
        // A click on nothing clears the target, as in the client.
        setTarget(session, unitAt(m_click->first, m_click->second, session, world, presenter, camera));
    }
    m_clearPressed = m_tabPressed = m_tabReverse = false;
    m_click.reset();
    m_mouseOver = m_pressed ? 0 : unitAt(m_mouseX, m_mouseY, session, world, presenter, camera);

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

void Hud::draw(const gx::FrameContext& frame, client::Session& session, const world::World& world,
               const ObjectPresenter& presenter, const world::Camera& camera) {
    m_width = static_cast<float>(frame.extent.width);
    m_height = static_cast<float>(frame.extent.height);
    m_draw->begin(frame);
    const auto* target = m_target ? session.objects().find(m_target) : nullptr;
    if (target) drawSelectionRing(*target, session, world, presenter, camera);
    drawNames(session, world, presenter, camera);
    if (const auto* self = session.objects().find(session.playerGuid()))
        drawUnitFrame(kMargin, kMargin, *self, session, false);
    if (target) drawUnitFrame(kMargin * 2 + kFrameW, kMargin, *target, session, true);
    m_draw->end();
}

} // namespace ow::app
