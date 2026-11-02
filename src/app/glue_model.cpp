#include "ow/app/glue_model.hpp"

#include "ow/core/log.hpp"
#include "ow/ui/widget.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/world.hpp"

#include <cmath>
#include <utility>

namespace ow::app {
namespace {

// Fog that never reaches the model: the frame's ClearFog.
constexpr float kNoFog = 1.0e6f;

// The model's lights at `t`, the way the glue backgrounds use them: their ambient and diffuse summed
// (ResetLights' "default lights for the background", GlueParent.lua). The directional light's direction is
// not read yet; the glue backgrounds' diffuse intensity is 0, so only the ambient shows.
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
}

void GlueModelScene::draw(const gx::FrameContext& frame, const vk::Rect2D& area) {
    if (m_frame == nullptr || m_unit == 0 || !m_m2 || area.extent.width == 0 || area.extent.height == 0) {
        return;
    }
    const auto& model = m_frame->model;
    const world::AnimTime t{
        .sequence = m_data,
        .time = static_cast<std::uint32_t>(m_timeMs),
        .global = static_cast<std::uint64_t>(m_globalMs),
    };
    const float aspect = static_cast<float>(area.extent.width) / static_cast<float>(area.extent.height);
    // Without a camera the client sets up a default view (0x004BEE60) we do not have yet.
    if (model.camera < 0 || static_cast<std::size_t>(model.camera) >= m_m2->cameras.size()) {
        return;
    }
    const world::Camera camera =
        world::m2CameraView(m_m2->cameras[static_cast<std::size_t>(model.camera)], t, m_m2->globalLoops, aspect);
    m_world->setSceneLight(sceneLight(*m_m2, t, model));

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
