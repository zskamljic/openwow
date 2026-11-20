#include "ow/app/glue_model.hpp"

#include "ow/app/online_helpers.hpp"
#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/net/char_enum.hpp"
#include "ow/ui/widget.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/character.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/world.hpp"

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

namespace ow::app {
namespace {

// Fog that never reaches the model: the frame's ClearFog.
constexpr float kNoFog = 1.0e6f;

// A light set's lights merged as the client's lighting callback adds them (orig: 0x004E3A20: a set with an added
// light is cleared, 0x004E2730, and lit with its lights only; CGxLightSet_AddLight skips a disabled one). nullopt:
// nothing was added, the model keeps its own lights. Only the frame's directional lights are folded into this
// merged light: the model's point lights stay separate (samplePointLights, World::setScenePointLights) because the
// client keeps the nearest four as D3D point lights (CGxLightSet_AddLight 0x00834F60); the glue's RaceLights has none.
std::optional<world::ModelLight> setLight(const ui::Frame::ModelScene::LightSet& set) {
    if (!set.added) {
        return std::nullopt;
    }
    std::array<world::GxDirectionalLight, 4> lights{};
    std::size_t count = 0;
    for (std::size_t i = 0; i < set.count && i < set.lights.size(); ++i) {
        const auto& light = set.lights.at(i);
        if (light.enabled && !light.omni) {
            lights.at(count++) = world::GxDirectionalLight{
                .direction = light.direction,
                .ambient = light.ambient,
                .diffuse = light.diffuse,
            };
        }
    }
    return world::mergeDirectionalLights(std::span(lights.data(), count));
}

// The model's directional lights at `t`, the way the glue backgrounds use them: their ambient and diffuse summed
// (ResetLights' "default lights for the background", GlueParent.lua), unless the background's light set had a light
// added. Point lights are handled separately (samplePointLights); the model lights' direction is not read and the
// glue backgrounds' diffuse intensity is 0.
// `fog` false: the light set's fog was cleared (a ghost's default light, see GlueModelScene::modelFog).
world::LightState sceneLight(const formats::M2Model& m2, const world::AnimTime& t, const ui::Frame::ModelScene& model,
                             const std::optional<world::ModelLight>& set, bool fog) {
    world::LightState light;
    glm::vec3 ambient(0.0f);
    glm::vec3 direct(0.0f);
    for (const auto& l : m2.lights) {
        if (!l.visible.empty() && world::sampleTrack(l.visible, t, m2.globalLoops, std::uint8_t{1}) == 0) {
            continue;
        }
        ambient += world::sampleTrack(l.ambientColor, t, m2.globalLoops, glm::vec3(0.0f)) *
                   world::sampleTrack(l.ambientIntensity, t, m2.globalLoops, 0.0f);
        direct += world::sampleTrack(l.diffuseColor, t, m2.globalLoops, glm::vec3(0.0f)) *
                  world::sampleTrack(l.diffuseIntensity, t, m2.globalLoops, 0.0f);
    }
    light.colors[std::to_underlying(world::LightColor::Ambient)] = ambient;
    light.colors[std::to_underlying(world::LightColor::Direct)] = direct;
    // GlueParent.lua's SetLighting: the background's set (AddLight), when one was added, instead.
    if (set) {
        light.colors[std::to_underlying(world::LightColor::Ambient)] = set->ambient;
        light.colors[std::to_underlying(world::LightColor::Direct)] = set->direct;
        light.lightDirection = set->towards;
    }
    light.colors[std::to_underlying(world::LightColor::Fog)] = glm::vec3(model.fogColor);
    light.fogStart = fog && model.fog ? model.fogNear : kNoFog;
    light.fogEnd = fog && model.fog ? model.fogFar : kNoFog + 1.0f;
    light.glow = model.glow;
    return light;
}

// The background M2's point lights, sampled at the frame's time and hung on their animated bones, as the
// client keeps them in the model's own CGxLightSet alongside the frame's directional lights (0x004E3A20 only
// clears the frame's set; CM2Model_AnimateBones 0x0082F0F0 still samples the M2's lights). The positions are
// world positions; World::draw makes them camera-relative with the nearest-four selection.
void samplePointLights(const formats::M2Model& m2, const world::AnimTime& t, std::span<const glm::mat4> bones,
                       float scale, std::vector<world::GxPointLight>& out) {
    out.clear();
    for (const auto& l : m2.lights) {
        if (l.type != 1) { // 0 directional, 1 point (wowdev.wiki/M2 "Lights")
            continue;
        }
        if (!l.visible.empty() && world::sampleTrack(l.visible, t, m2.globalLoops, std::uint8_t{1}) == 0) {
            continue;
        }
        glm::vec3 position(l.position[0], l.position[1], l.position[2]);
        if (l.bone >= 0 && static_cast<std::size_t>(l.bone) < bones.size()) {
            position = glm::vec3(bones[static_cast<std::size_t>(l.bone)] * glm::vec4(position, 1.0f));
        }
        const glm::vec3 color = world::sampleTrack(l.diffuseColor, t, m2.globalLoops, glm::vec3(0.0f)) *
                                world::sampleTrack(l.diffuseIntensity, t, m2.globalLoops, 0.0f);
        out.push_back(world::GxPointLight{.position = position * scale, .color = color});
    }
}

} // namespace

GlueModelScene::GlueModelScene(const vfs::FileSystem& fs, const db::Database& db, std::unique_ptr<world::World> world)
    : m_fs(&fs), m_db(&db), m_world(std::move(world)), m_visuals(std::make_unique<DbVisualCatalog>(db)) {
    constexpr std::uint32_t kGhostLightParams = 3;
    if (const auto ghost = m_world->lightParams(kGhostLightParams, 0.0f)) {
        m_ghostLight = world::ModelLight{
            .towards = glm::vec3(0.0f, 0.0f, 1.0f),
            .direct = ghost->color(world::LightColor::Direct),
            .ambient = ghost->color(world::LightColor::Ambient),
        };
    }
}

// The World waits for the GPU before it frees its resources.
GlueModelScene::~GlueModelScene() = default;

std::expected<std::unique_ptr<GlueModelScene>, std::string> GlueModelScene::create(const gx::Device& device,
                                                                                   vk::Format colorFormat,
                                                                                   const vfs::FileSystem& fs,
                                                                                   const db::Database& db) {
    auto world = world::World::create(device, fs, db, colorFormat, gx::Renderer::kDepthFormat);
    if (!world) {
        return std::unexpected(world.error());
    }
    (*world)->setSkyVisible(false);
    return std::unique_ptr<GlueModelScene>(new GlueModelScene(fs, db, std::move(*world)));
}

void GlueModelScene::load(const std::string& file) {
    if (m_unit != 0) {
        m_world->removeUnit(m_unit);
    }
    m_unit = 0;
    m_m2.reset();
    m_bones.clear();
    m_sequence = -1;
    m_file = file;
    if (file.empty()) {
        return;
    }
    const std::string path = formats::m2Path(file);
    const auto bytes = m_fs->read(path);
    auto m2 = bytes ? formats::parseM2(*bytes) : std::unexpected(std::string("not in the archives"));
    if (!m2) {
        log::warn("glue: model {}: {}", path, m2.error());
        return;
    }
    m_unit = m_world->addModel(path);
    if (m_unit == 0) {
        log::warn("glue: model {} did not load", path);
        return;
    }
    m_m2 = std::move(*m2);
    m_bones.assign(m_m2->bones.size(), glm::mat4(1.0f));
    log::debug("glue: model {} ({} cameras, {} lights)", path, m_m2->cameras.size(), m_m2->lights.size());
}

void GlueModelScene::update(const ui::Frame* frame, float elapsed) {
    m_frame = frame;
    if (frame == nullptr) {
        return;
    }
    const auto& model = frame->model;
    if (model.file != m_file) {
        load(model.file);
    }
    if (m_unit == 0 || !m_m2) {
        return;
    }
    m_world->setUnitTransform(m_unit, glm::dvec3(0.0), 0.0f, model.scale);
    if (model.sequence != m_sequence) {
        m_sequence = model.sequence;
        m_world->setUnitAnimation(m_unit, static_cast<std::uint16_t>(model.sequence));
        const auto index = m_m2->findSequence(static_cast<std::uint16_t>(model.sequence)).value_or(0);
        m_data = m_m2->sequences.empty() ? 0 : m_m2->dataSequence(index);
        m_timeMs = 0.0;
    }
    m_timeMs += static_cast<double>(elapsed) * 1000.0;
    m_globalMs += static_cast<double>(elapsed) * 1000.0;
    if (m_data < m_m2->sequences.size() && m_m2->sequences[m_data].duration > 0) {
        m_timeMs = std::fmod(m_timeMs, static_cast<double>(m_m2->sequences[m_data].duration));
    }
    placeCharacter();
}

world::AnimTime GlueModelScene::animTime() const {
    return world::AnimTime{
        .sequence = m_data,
        .time = static_cast<std::uint32_t>(m_timeMs),
        .global = static_cast<std::uint64_t>(m_globalMs),
    };
}

void GlueModelScene::Hung::remove(world::World& world) {
    if (ticket != 0) {
        world.cancelUnit(ticket);
    }
    if (unit != 0) {
        world.removeUnit(unit);
    }
    ticket = 0;
    unit = 0;
}

void GlueModelScene::Hung::request(world::World& world, world::CharacterLook look, float lookScale) {
    scale = lookScale;
    ticket = world.requestUnit(std::move(look));
}

// The light a model of the scene gets (orig: the lighting callback 0x004E3A20): its live set's lights when one was
// added; while the selected character is a ghost (flags 0x2000) its ghost set's instead, and without one a single
// light straight down with LightParams 3's direct and ambient colours at midnight (0x0065C290(3) on the table at
// 0x00AF4A1C, bands id * 18 - 17 + 0 and + 1 through 0x007EBF30 at time 0), which merges to just those colours.
std::optional<world::ModelLight> GlueModelScene::modelLight(const ui::Frame::ModelScene& model,
                                                            ui::Frame::ModelScene::LightSetId live) const {
    if (!m_ghost) {
        return setLight(model.lightSet(live));
    }
    const auto ghost = static_cast<ui::Frame::ModelScene::LightSetId>(std::to_underlying(live) + 1);
    if (auto set = setLight(model.lightSet(ghost))) {
        return set;
    }
    return m_ghostLight;
}

// Whether the model keeps the frame's fog. The ghost's default light (0x004E3A20, no ghost set added) starts from a
// zeroed light set (0x00834900 clears all 0xD4 bytes, the fog +0xA8..+0xC0 with them) and returns before the fog is
// set, so a ghost's background has none. GlueXML never adds a ghost set (GlueParent.lua's SetLighting adds
// LIGHT_LIVE only); with one, the callback clears the lights only and leaves the fog as it was, kept here.
bool GlueModelScene::modelFog(const ui::Frame::ModelScene& model, ui::Frame::ModelScene::LightSetId live) const {
    const auto ghost = static_cast<ui::Frame::ModelScene::LightSetId>(std::to_underlying(live) + 1);
    return !m_ghost || model.lightSet(ghost).added;
}

void GlueModelScene::removeCharacter() {
    m_character.remove(*m_world);
    m_pet.remove(*m_world);
    m_characterGuid.reset();
}

void GlueModelScene::setCharacter(const net::CharacterInfo* character, float facing) {
    m_facing = facing;
    const auto wanted = character != nullptr ? std::optional(character->guid) : std::nullopt;
    if (wanted == m_characterGuid) {
        return;
    }
    removeCharacter();
    m_characterGuid = wanted;
    constexpr std::uint32_t kGhost = 0x2000;
    m_ghost = character != nullptr && (character->flags & kGhost) != 0;
    if (character == nullptr || m_world->characters() == nullptr) {
        return;
    }
    auto look = m_world->characters()->character(appearanceOf(*character), characterSelectEquipment(*character));
    if (!look) {
        log::warn("glue: character {}: {}", character->name, look.error());
        return;
    }
    const float scale = look->scale;
    m_character.request(*m_world, std::move(*look), scale);
    // The pet (orig: 0x004E3CD0, the character's +0x164..+0x16C): its display's model at the family's scale.
    if (const auto petScale = characterSelectPetScale(*m_db, *character)) {
        if (auto pet = m_world->characters()->creature(character->petDisplayId)) {
            m_pet.request(*m_world, std::move(*pet), *petScale);
        } else {
            log::warn("glue: {}'s pet: {}", character->name, pet.error());
        }
    }
}

// The models on the background's attachments at this moment: each attachment's bone, as the background is placed
// (at the origin, unturned, the frame's scale), then the model's own turn and scale. The character (attachment 0)
// turns by the facing (0x004E2E70 -> 0x008251D0); the pet (attachment 1) keeps the attachment's turn. Without its
// attachment (or a background) the client leaves a model unattached: at the scene's origin.
void GlueModelScene::placeCharacter() {
    place(m_character, 0, m_facing, 0);
    place(m_pet, 1, 0.0f, 1);
}

// A ghost's look (orig: 0x004E3CD0 -> 0x004E2CE0): spell visual kit 989's effect models on the character's
// attachment points (0x004E2C30, skipped where the model has none) and the model colour and alpha of its CharProcs.
void GlueModelScene::dressGhost(std::uint32_t unit) {
    constexpr std::uint32_t kGhostKit = 989;
    const SpellKitData* kit = m_visuals->kitOf(kGhostKit);
    if (kit == nullptr) {
        return;
    }
    for (const auto& [attachment, effect] : kit->effects) {
        m_world->attachModel(unit, attachment, effect);
    }
    m_world->setUnitTint(unit, glm::vec4(kit->modelColor.value_or(glm::vec3(1.0f)), kit->modelAlpha.value_or(1.0f)));
}

void GlueModelScene::place(Hung& hung, std::uint32_t attachment, float facing, std::size_t lightSlot) {
    if (hung.ticket != 0) {
        if (const auto unit = m_world->takeUnit(hung.ticket)) {
            hung.ticket = 0;
            hung.unit = *unit;
            if (hung.unit == 0) {
                log::warn("glue: a model on attachment {} did not load", attachment);
            } else {
                m_world->setUnitOwnLight(hung.unit, lightSlot);
                if (&hung == &m_character && m_ghost) {
                    dressGhost(hung.unit);
                }
            }
        }
    }
    if (hung.unit == 0) {
        return;
    }
    glm::vec3 position(0.0f);
    glm::mat3 basis(1.0f);
    const formats::M2Attachment* point = m_m2 ? m_m2->findAttachment(attachment) : nullptr;
    if (point != nullptr && point->bone < m_bones.size()) {
        world::computeBoneMatrices(*m_m2, animTime(), m_bones); // NOLINT(bugprone-unchecked-optional-access) point
        const glm::mat4& bone = m_bones[point->bone];
        const float frameScale = m_frame != nullptr ? m_frame->model.scale : 1.0f;
        position =
            frameScale * glm::vec3(bone * glm::vec4(point->position[0], point->position[1], point->position[2], 1.0f));
        basis = frameScale * glm::mat3(bone);
    }
    // The bone's scale (uniform in the glue backgrounds) goes into the unit's scale, its rotation into the turn.
    const float boneScale = glm::length(basis[0]);
    const glm::quat turn = boneScale > 0.0f ? glm::quat_cast(basis / boneScale) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat local = glm::angleAxis(facing, glm::vec3(0.0f, 0.0f, 1.0f));
    m_world->setUnitTransform(hung.unit, glm::dvec3(position), turn * local, boneScale * hung.scale);
}

void GlueModelScene::draw(const gx::FrameContext& frame, const vk::Rect2D& area, const core::CVarRegistry& cvars) {
    if (m_frame == nullptr || m_unit == 0 || !m_m2 || area.extent.width == 0 || area.extent.height == 0) {
        return;
    }
    const auto& model = m_frame->model;
    const world::AnimTime t = animTime();
    const float aspect = static_cast<float>(area.extent.width) / static_cast<float>(area.extent.height);
    // Without a camera the client sets up a default view (0x004BEE60) we do not have yet.
    if (model.camera < 0 || static_cast<std::size_t>(model.camera) >= m_m2->cameras.size()) {
        return;
    }
    const world::Camera camera =
        world::m2CameraView(m_m2->cameras[static_cast<std::size_t>(model.camera)], t, m_m2->globalLoops, aspect);
    world::computeBoneMatrices(*m_m2, t, m_bones);
    samplePointLights(*m_m2, t, m_bones, model.scale, m_pointLights);
    m_world->setScenePointLights(m_pointLights);
    using SetId = ui::Frame::ModelScene::LightSetId;
    m_world->setSceneLight(
        sceneLight(*m_m2, t, model, modelLight(model, SetId::Background), modelFog(model, SetId::Background)));
    // The character's and the pet's sets (AddCharacterLight, AddPetLight); without one, lit as the background.
    m_world->setUnitLight(0, modelLight(model, SetId::Character));
    m_world->setUnitLight(1, modelLight(model, SetId::Pet));

    const auto& cmd = frame.cmd;
    cmd.setViewport(0, vk::Viewport{
                           .x = static_cast<float>(area.offset.x),
                           .y = static_cast<float>(area.offset.y),
                           .width = static_cast<float>(area.extent.width),
                           .height = static_cast<float>(area.extent.height),
                           .minDepth = 0.0f,
                           .maxDepth = 1.0f,
                       });
    cmd.setScissor(0, area);
    cmd.clearAttachments(
        vk::ClearAttachment{
            .aspectMask = vk::ImageAspectFlagBits::eDepth,
            .clearValue =
                vk::ClearValue{
                    .depthStencil =
                        vk::ClearDepthStencilValue{
                            .depth = 1.0f,
                            .stencil = 0,
                        },
                },
        },
        vk::ClearRect{.rect = area, .baseArrayLayer = 0, .layerCount = 1});
    const gx::FrameContext scene{
        .cmd = frame.cmd,
        .extent = area.extent,
        .frameSlot = frame.frameSlot,
        .time = frame.time,
        .glow = frame.glow,
    };
    m_world->draw(scene, camera);
    // A ghost's frame turns grey and pale blue (orig: 0x004E3CD0 switches the glue screens' effect from the glow,
    // *0x00B6A188, to ffxDeath, *0x00B6A184, and writes 0.15 (0x00AC4420) as its glow; the glow pass (0x004E6190)
    // is the model frame's own glow). The effect covers the model and what was drawn below it; the frames above
    // are drawn after it. With ffxDeath 0 the death effect is disabled (its vtable +4, 0x008C1270, needs the CVar's
    // value non-zero) and FFX_BeginScene/EndScene (0x008C1770/0x008C1010) apply no effect at all, not the glow.
    if (m_ghost) {
        constexpr float kGhostGlow = 0.15f;
        if (cvars.getInt("ffxDeath").value_or(1) != 0) {
            frame.glow->effect = gx::ScreenEffect::Death;
            frame.glow->glow = kGhostGlow;
        } else {
            frame.glow->effect = gx::ScreenEffect::Glow;
            frame.glow->glow = 0.0f; // out = scene
            frame.glow->blurAmount = 0.0f;
        }
    }
    (*frame.endScene)();
    cmd.setViewport(0, vk::Viewport{
                           .x = 0.0f,
                           .y = 0.0f,
                           .width = static_cast<float>(frame.extent.width),
                           .height = static_cast<float>(frame.extent.height),
                           .minDepth = 0.0f,
                           .maxDepth = 1.0f,
                       });
    cmd.setScissor(0, vk::Rect2D{.offset = vk::Offset2D{.x = 0, .y = 0}, .extent = frame.extent});
}

} // namespace ow::app
