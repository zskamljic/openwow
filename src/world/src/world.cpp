#include "ow/world/world.hpp"

#include "ow/core/log.hpp"
#include "ow/formats/adt.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/detail.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/liquid.hpp"
#include "ow/world/m2.hpp"
#include "ow/world/sky.hpp"
#include "ow/world/terrain.hpp"
#include "ow/world/wmo.hpp"

#include <cstring>

namespace ow::world {

// --- FrameUniforms ------------------------------------------------------------------

FrameUniforms::FrameUniforms(const gx::Device& device) : m_device(device) {
    const auto& dev = device.device();
    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eUniformBuffer, 1,
                                                 vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment};
    m_layout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize size{vk::DescriptorType::eUniformBuffer, gx::Renderer::kFramesInFlight};
    m_pool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                            .maxSets = gx::Renderer::kFramesInFlight,
                                            .poolSizeCount = 1,
                                            .pPoolSizes = &size});
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        Frame f;
        f.buffer = gx::Buffer(device, sizeof(SceneUniformData), vk::BufferUsageFlagBits::eUniformBuffer, true);
        const vk::DescriptorSetLayout layout = *m_layout;
        f.set = std::move(vk::raii::DescriptorSets(dev, {.descriptorPool = *m_pool, .descriptorSetCount = 1,
                                                         .pSetLayouts = &layout})[0]);
        const vk::DescriptorBufferInfo info{f.buffer.handle(), 0, sizeof(SceneUniformData)};
        dev.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *f.set,
                                                        .dstBinding = 0,
                                                        .descriptorCount = 1,
                                                        .descriptorType = vk::DescriptorType::eUniformBuffer,
                                                        .pBufferInfo = &info},
                                 {});
        m_frames.push_back(std::move(f));
    }
}

FrameUniforms::~FrameUniforms() {
    m_device.device().waitIdle();
    m_frames.clear(); // sets before the pool
}

void FrameUniforms::update(std::uint32_t frameSlot, const SceneUniformData& data) {
    std::memcpy(m_frames[frameSlot].buffer.mapped(), &data, sizeof data);
}

// --- World ----------------------------------------------------------------------------

World::World(const gx::Device& device, const vfs::FileSystem& fs, vk::Format colorFormat, vk::Format depthFormat,
             const core::RandomTable& randomTable)
    : m_device(device), m_fs(fs), m_textures(device, fs), m_uniforms(device) {
    if (auto lights = LightSystem::load(fs)) m_lights = std::make_unique<LightSystem>(std::move(*lights));
    else log::warn("world: {}; using fallback lighting", lights.error());
    m_sky = std::make_unique<SkyRenderer>(device, m_uniforms, colorFormat, depthFormat);
    m_terrain = std::make_unique<TerrainRenderer>(device, m_textures, m_uniforms, colorFormat, depthFormat);
    m_wmos = std::make_unique<WmoRenderer>(device, fs, m_textures, m_uniforms, colorFormat, depthFormat);
    m_m2s = std::make_unique<M2Renderer>(device, fs, m_textures, m_uniforms, colorFormat, depthFormat);
    if (auto effects = GroundEffects::load(fs))
        m_details = std::make_unique<DetailDoodadRenderer>(device, fs, m_textures, m_uniforms, colorFormat, depthFormat,
                                                           std::move(*effects), randomTable);
    else log::warn("world: ground effect DBCs missing; no ground clutter");
    if (auto types = LiquidTypes::load(fs))
        m_liquids = std::make_unique<LiquidRenderer>(device, fs, m_textures, m_uniforms, colorFormat, depthFormat,
                                                     std::move(*types));
    else log::warn("world: LiquidType.dbc missing; no liquids");
}

World::~World() {
    m_device.device().waitIdle();
    m_liquids.reset();
    m_details.reset();
    m_m2s.reset();
    m_wmos.reset();
    m_terrain.reset();
    m_sky.reset();
}

std::expected<std::size_t, std::string> World::loadAround(std::string_view mapDirectory, double x, double y, int radius) {
    auto wdtBytes = m_fs.read(formats::wdtPath(mapDirectory));
    if (!wdtBytes) return std::unexpected(std::format("{} not found", formats::wdtPath(mapDirectory)));
    auto wdt = formats::parseWdt(*wdtBytes);
    if (!wdt) return std::unexpected(wdt.error());

    if (m_lights) m_mapId = m_lights->mapId(mapDirectory).value_or(0);
    gx::Uploader uploader(m_device);
    const auto [cx, cy] = formats::tileAt(static_cast<float>(x), static_cast<float>(y));
    std::size_t loaded = 0;
    for (int ty = cy - radius; ty <= cy + radius; ++ty) {
        for (int tx = cx - radius; tx <= cx + radius; ++tx) {
            if (tx < 0 || ty < 0 || tx >= 64 || ty >= 64 || !wdt->hasTile(tx, ty)) continue;
            const auto path = formats::adtPath(mapDirectory, tx, ty);
            auto bytes = m_fs.read(path);
            if (!bytes) continue;
            auto adt = formats::parseAdt(*bytes, wdt->bigAlpha());
            if (!adt) {
                log::warn("world: {}: {}", path, adt.error());
                continue;
            }
            if (auto r = m_terrain->addTile(*adt, tx, ty, uploader); !r) return std::unexpected(r.error());
            const auto wmos = m_wmos->addPlacements(adt->wmos, uploader);
            m_m2s->addInstances(wmos.doodads, uploader);
            m_m2s->addPlacements(adt->doodads, uploader);
            if (m_details) m_details->addTile(*adt, tx, ty, uploader);
            if (m_liquids) {
                m_liquids->addTile(*adt, tx, ty, uploader);
                for (const auto& l : wmos.liquids)
                    m_liquids->addWmoLiquid(*l.liquid, l.type, l.placement.position, l.placement.rotation, uploader);
            }
            ++loaded;
        }
    }
    uploader.flush();
    log::info("world: loaded {} tiles of {} around ({:.1f}, {:.1f}): {} WMOs, {} doodads ({} models), {} textures",
              loaded, mapDirectory, x, y, m_wmos->instanceCount(), m_m2s->instanceCount(), m_m2s->modelCount(),
              m_textures.textureCount());
    return loaded;
}

void World::setGroundEffects(std::uint32_t density, float distance) {
    if (!m_details) return;
    m_details->setDensity(density);
    m_details->setDistance(distance);
}

void World::draw(const gx::FrameContext& frame, const Camera& camera) {
    LightState light;
    if (m_lights) {
        light = m_lights->evaluate(m_mapId, camera.position, timeOfDay);
    } else { // fallback: neutral daylight
        light.colors.fill(glm::vec3(0.6f));
        light.sunDirection = approximateSunDirection(timeOfDay);
    }
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);
    SceneUniformData u{};
    u.viewProj = camera.viewProjection(aspect);
    u.invViewProj = glm::inverse(u.viewProj);
    u.sunDirection = glm::vec4(light.sunDirection, 0);
    u.directColor = glm::vec4(light.color(LightColor::Direct), 0);
    u.ambientColor = glm::vec4(light.color(LightColor::Ambient), 0);
    u.fogColor = glm::vec4(light.color(LightColor::Fog), 0);
    u.fogRange = glm::vec4(light.fogStart, light.fogEnd, 0, 0);
    for (int i = 0; i < 5; ++i)
        u.sky[i] = glm::vec4(light.colors[static_cast<std::size_t>(LightColor::SkyTop) + static_cast<std::size_t>(i)], 0);
    u.sunColor = glm::vec4(light.color(LightColor::Sun), 0);
    u.sunHaloColor = glm::vec4(light.color(LightColor::SunHalo), 0);
    // Inside a WMO with no portal to the outside, the original draws no terrain, sky or outdoor
    // doodads; whatever the WMO doesn't cover shows the fog colour.
    // The client locates the player; a free camera stands in for the player's eye, so look up the
    // point where the feet would be (approximation, see docs/formats/wmo.md#indoor-culling).
    constexpr double kEyeHeight = 1.5;
    const auto location = m_wmos->locate(camera.position - glm::dvec3(0.0, 0.0, kEyeHeight));
    const bool outdoor = !location.interior || location.outdoorVisible;
    if (outdoor != m_outdoor) {
        log::debug("world: camera {} at ({:.1f}, {:.1f}, {:.1f})", outdoor ? "sees outdoors" : "is indoors, outdoors hidden",
                   camera.position.x, camera.position.y, camera.position.z);
        m_outdoor = outdoor;
    }
    if (!outdoor) {
        for (auto& sky : u.sky) sky = u.fogColor;
        u.sunColor = u.fogColor;
        u.sunHaloColor = glm::vec4(0.0f);
    }
    m_uniforms.update(frame.frameSlot, u);

    m_sky->draw(frame);
    if (outdoor) m_terrain->draw(frame, camera);
    m_wmos->draw(frame, camera, false);
    m_m2s->draw(frame, camera, false, outdoor);
    if (m_details && outdoor) m_details->draw(frame, camera);
    if (m_liquids) m_liquids->draw(frame, camera, light, static_cast<std::uint64_t>(frame.time * 1000.0), outdoor);
    m_wmos->draw(frame, camera, true); // transparent geometry after everything opaque
    m_m2s->draw(frame, camera, true, outdoor);
}

} // namespace ow::world
