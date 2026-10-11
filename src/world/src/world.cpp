#include "ow/world/world.hpp"

#include "ow/core/log.hpp"
#include "ow/formats/adt.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/m2.hpp"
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

World::World(const gx::Device& device, const vfs::FileSystem& fs, vk::Format colorFormat, vk::Format depthFormat)
    : m_device(device), m_fs(fs), m_textures(device, fs), m_uniforms(device) {
    m_terrain = std::make_unique<TerrainRenderer>(device, m_textures, m_uniforms, colorFormat, depthFormat);
    m_wmos = std::make_unique<WmoRenderer>(device, fs, m_textures, m_uniforms, colorFormat, depthFormat);
    m_m2s = std::make_unique<M2Renderer>(device, fs, m_textures, m_uniforms, colorFormat, depthFormat);
}

World::~World() {
    m_device.device().waitIdle();
    m_m2s.reset();
    m_wmos.reset();
    m_terrain.reset();
}

std::expected<std::size_t, std::string> World::loadAround(std::string_view mapDirectory, double x, double y, int radius) {
    auto wdtBytes = m_fs.read(formats::wdtPath(mapDirectory));
    if (!wdtBytes) return std::unexpected(std::format("{} not found", formats::wdtPath(mapDirectory)));
    auto wdt = formats::parseWdt(*wdtBytes);
    if (!wdt) return std::unexpected(wdt.error());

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
            const auto wmoDoodads = m_wmos->addPlacements(adt->wmos, uploader);
            m_m2s->addInstances(wmoDoodads, uploader);
            m_m2s->addPlacements(adt->doodads, uploader);
            ++loaded;
        }
    }
    uploader.flush();
    log::info("world: loaded {} tiles of {} around ({:.1f}, {:.1f}): {} WMOs, {} doodads ({} models), {} textures",
              loaded, mapDirectory, x, y, m_wmos->instanceCount(), m_m2s->instanceCount(), m_m2s->modelCount(),
              m_textures.textureCount());
    return loaded;
}

void World::draw(const gx::FrameContext& frame, const Camera& camera) {
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);
    m_uniforms.update(frame.frameSlot,
                      SceneUniformData{camera.viewProjection(aspect), glm::vec4(glm::normalize(lighting.sunDirection), 0),
                                       glm::vec4(lighting.sunColor, 0), glm::vec4(lighting.ambientColor, 0),
                                       glm::vec4(lighting.fogColor, 0), glm::vec4(lighting.fogStart, lighting.fogEnd, 0, 0)});
    m_terrain->draw(frame, camera);
    m_wmos->draw(frame, camera, false);
    m_m2s->draw(frame, camera, false);
    m_wmos->draw(frame, camera, true); // transparent geometry after everything opaque
    m_m2s->draw(frame, camera, true);
}

} // namespace ow::world
