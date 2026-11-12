#include "ow/app/glue_model.hpp"

#include "ow/app/online_helpers.hpp"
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
// nothing was added, the model keeps its own lights. Omni (point) lights are left out: the client keeps the
// nearest four for its point lighting, which openwow does not have; the glue's RaceLights has none.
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

// The model's lights at `t`, the way the glue backgrounds use them: their ambient and diffuse summed
// (ResetLights' "default lights for the background", GlueParent.lua), unless the background's light set had a light
// added. The model lights' direction is not read; the glue backgrounds' diffuse intensity is 0.
world::LightState sceneLight(const formats::M2Model& m2, const world::AnimTime& t, const ui::Frame::ModelScene& model) {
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
    using SetId = ui::Frame::ModelScene::LightSetId;
    if (const auto set = setLight(model.lightSet(SetId::Background))) {
        light.colors[std::to_underlying(world::LightColor::Ambient)] = set->ambient;
        light.colors[std::to_underlying(world::LightColor::Direct)] = set->direct;
        light.lightDirection = set->towards;
    }
    light.colors[std::to_underlying(world::LightColor::Fog)] = glm::vec3(model.fogColor);
    light.fogStart = model.fog ? model.fogNear : kNoFog;
    light.fogEnd = model.fog ? model.fogFar : kNoFog + 1.0f;
    light.glow = model.glow;
    return light;
}

} // namespace

GlueModelScene::GlueModelScene(const vfs::FileSystem& fs, std::unique_ptr<world::World> world)
    : m_fs(&fs), m_world(std::move(world)) {}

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
    return std::unique_ptr<GlueModelScene>(new GlueModelScene(fs, std::move(*world)));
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

void GlueModelScene::removeCharacter() {
    if (m_characterTicket != 0) {
        m_world->cancelUnit(m_characterTicket);
    }
    if (m_characterUnit != 0) {
        m_world->removeUnit(m_characterUnit);
    }
    m_characterTicket = 0;
    m_characterUnit = 0;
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
    if (character == nullptr || m_world->characters() == nullptr) {
        return;
    }
    auto look = m_world->characters()->character(appearanceOf(*character), characterSelectEquipment(*character));
    if (!look) {
        log::warn("glue: character {}: {}", character->name, look.error());
        return;
    }
    m_characterScale = look->scale;
    m_characterTicket = m_world->requestUnit(std::move(*look));
}

// The character on the background's attachment 0 at this moment: the attachment's bone, as the background is
// placed (at the origin, unturned, the frame's scale), then the character's own facing and its look's scale.
// Without that attachment (or a background) the client leaves the model unattached: at the scene's origin.
void GlueModelScene::placeCharacter() {
    if (m_characterTicket != 0) {
        if (const auto unit = m_world->takeUnit(m_characterTicket)) {
            m_characterTicket = 0;
            m_characterUnit = *unit;
            if (m_characterUnit == 0) {
                log::warn("glue: the character's model did not load");
            } else {
                m_world->setUnitOwnLight(m_characterUnit, true);
            }
        }
    }
    if (m_characterUnit == 0) {
        return;
    }
    glm::vec3 position(0.0f);
    glm::mat3 basis(1.0f);
    const formats::M2Attachment* point = m_m2 ? m_m2->findAttachment(0) : nullptr;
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
    const glm::quat facing = glm::angleAxis(m_facing, glm::vec3(0.0f, 0.0f, 1.0f));
    m_world->setUnitTransform(m_characterUnit, glm::dvec3(position), turn * facing, boneScale * m_characterScale);
}

void GlueModelScene::draw(const gx::FrameContext& frame, const vk::Rect2D& area) {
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
    m_world->setSceneLight(sceneLight(*m_m2, t, model));
    // The character's set (AddCharacterLight); without one it is lit as the background.
    m_world->setUnitLight(setLight(model.lightSet(ui::Frame::ModelScene::LightSetId::Character)));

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
