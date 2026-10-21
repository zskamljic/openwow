#include "ow/world/world.hpp"

#include "ow/db/database.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/character.hpp"
#include "ow/world/detail.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/liquid.hpp"
#include "ow/world/m2.hpp"
#include "ow/world/sky.hpp"
#include "ow/world/terrain.hpp"
#include "ow/world/wmo.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string_view>
#include <thread>
#include <unordered_set>

namespace ow::world {

namespace {
// Test seam for the error policy: OW_FORCE_WORLD_FAILURE=<stage> (textures, uniforms or m2) makes
// World::create fail at that stage without allocating GPU memory, so the path from a failed factory
// through Scene::load's report to the app's clean exit can be exercised on any machine, including
// one with plenty of VRAM. Documented in docs/TESTING.md; unset in normal use.
std::optional<std::string> testForcedFailure(std::string_view stage) {
    const char* wanted = std::getenv("OW_FORCE_WORLD_FAILURE");
    if (wanted == nullptr || *wanted == '\0' || std::string_view(wanted) != stage) return std::nullopt;
    return std::format("forced failure at '{}' (OW_FORCE_WORLD_FAILURE)", stage);
}

// Reads an M2, its first skin and its textures into the file system's prefetch cache, so the main
// thread only parses and uploads them. `once(path)` is false for a path already read. Loader threads.
template <class Once> void prefetchM2(const vfs::FileSystem& fs, const std::string& modelPath, Once&& once) {
    const auto path = formats::m2Path(modelPath);
    if (!once(path)) return;
    auto bytes = fs.read(path);
    if (!bytes) return;
    if (auto model = formats::parseM2(*bytes))
        for (const auto& t : model->textures)
            if (once(t.filename)) fs.prefetch(t.filename);
    fs.keep(path, std::move(*bytes));
    fs.prefetch(formats::m2SkinPath(path, 0));
}
} // namespace

// --- FrameUniforms ------------------------------------------------------------------

std::expected<std::unique_ptr<FrameUniforms>, std::string> FrameUniforms::create(const gx::Device& device) {
    auto uniforms = std::unique_ptr<FrameUniforms>(new FrameUniforms(device));
    const auto& dev = device.device();
    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eUniformBuffer, 1,
                                                 vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment};
    uniforms->m_layout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize size{vk::DescriptorType::eUniformBuffer, gx::Renderer::kFramesInFlight};
    uniforms->m_pool = vk::raii::DescriptorPool(dev, {.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                      .maxSets = gx::Renderer::kFramesInFlight,
                                                      .poolSizeCount = 1,
                                                      .pPoolSizes = &size});
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        Frame f;
        auto uniform =
            gx::Buffer::create(device, sizeof(SceneUniformData), vk::BufferUsageFlagBits::eUniformBuffer, true);
        if (!uniform) return std::unexpected(std::format("frame {} uniform buffer: {}", i, uniform.error()));
        f.buffer = std::move(*uniform);
        const vk::DescriptorSetLayout layout = *uniforms->m_layout;
        f.set = std::move(vk::raii::DescriptorSets(
            dev, {.descriptorPool = *uniforms->m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
        const vk::DescriptorBufferInfo info{f.buffer.handle(), 0, sizeof(SceneUniformData)};
        dev.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = *f.set,
                                                        .dstBinding = 0,
                                                        .descriptorCount = 1,
                                                        .descriptorType = vk::DescriptorType::eUniformBuffer,
                                                        .pBufferInfo = &info},
                                 {});
        uniforms->m_frames.push_back(std::move(f));
    }
    return uniforms;
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
FrameUniforms::~FrameUniforms() {
    m_frames.clear(); // sets before the pool
}

void FrameUniforms::update(std::uint32_t frameSlot, const SceneUniformData& data) {
    m_frames[frameSlot].buffer.mappedAs<SceneUniformData>().front() = data;
}

// --- World ----------------------------------------------------------------------------

std::expected<std::unique_ptr<World>, std::string> World::create(const gx::Device& device, const vfs::FileSystem& fs,
                                                                 const db::Database& db, vk::Format colorFormat,
                                                                 vk::Format depthFormat,
                                                                 const core::RandomTable& randomTable) {
    if (auto forced = testForcedFailure("textures")) return std::unexpected(std::format("texture cache: {}", *forced));
    auto textures = TextureCache::create(device, fs);
    if (!textures) return std::unexpected(std::format("texture cache: {}", textures.error()));
    if (auto forced = testForcedFailure("uniforms")) return std::unexpected(std::format("frame uniforms: {}", *forced));
    auto uniforms = FrameUniforms::create(device);
    if (!uniforms) return std::unexpected(std::format("frame uniforms: {}", uniforms.error()));
    if (auto forced = testForcedFailure("m2")) return std::unexpected(std::format("m2: {}", *forced));
    auto m2s = M2Renderer::create(device, fs, **textures, **uniforms, colorFormat, depthFormat);
    if (!m2s) return std::unexpected(std::format("m2: {}", m2s.error()));
    return std::unique_ptr<World>(new World(device, fs, db, colorFormat, depthFormat, randomTable, std::move(*textures),
                                            std::move(*uniforms), std::move(*m2s)));
}

World::World(const gx::Device& device, const vfs::FileSystem& fs, const db::Database& db, vk::Format colorFormat,
             vk::Format depthFormat, const core::RandomTable& randomTable, std::unique_ptr<TextureCache> textures,
             std::unique_ptr<FrameUniforms> uniforms, std::unique_ptr<M2Renderer> m2s)
    : m_device(device), m_fs(fs), m_textures(std::move(textures)), m_uniforms(std::move(uniforms)),
      m_m2s(std::move(m2s)), m_modelLoader(std::make_unique<ModelLoader>(fs)) {
    if (auto lights = LightSystem::load(db))
        m_lights = std::make_unique<LightSystem>(std::move(*lights));
    else
        log::warn("world: {}; using fallback lighting", lights.error());
    m_sky = std::make_unique<SkyRenderer>(device, *m_uniforms, *m_textures, colorFormat, depthFormat);
    m_terrain = std::make_unique<TerrainRenderer>(device, *m_textures, *m_uniforms, colorFormat, depthFormat);
    m_wmos = std::make_unique<WmoRenderer>(device, fs, *m_textures, *m_uniforms, colorFormat, depthFormat);
    if (auto effects = GroundEffects::load(db))
        m_details = std::make_unique<DetailDoodadRenderer>(device, fs, *m_textures, *m_uniforms, colorFormat,
                                                           depthFormat, std::move(*effects), randomTable);
    else
        log::warn("world: {}; no ground clutter", effects.error());
    if (auto types = LiquidTypes::load(db))
        m_liquids = std::make_unique<LiquidRenderer>(device, fs, *m_textures, *m_uniforms, colorFormat, depthFormat,
                                                     std::move(*types));
    else
        log::warn("world: {}; no liquids", types.error());
    if (auto chars = CharacterLibrary::load(db))
        m_characters = std::make_unique<CharacterLibrary>(std::move(*chars));
    else
        log::warn("world: {}; no characters", chars.error());
}

World::~World() {
    m_streamer.reset();
    m_modelLoader.reset();
    m_device.device().waitIdle(); // lint: allow(wait-idle) teardown: one wait for every renderer below
    m_device.destroyRetired();    // retired tiles hold descriptor sets from the renderers' pools
    m_liquids.reset();
    m_details.reset();
    m_m2s.reset();
    m_wmos.reset();
    m_terrain.reset();
    m_sky.reset();
}

// --- Tile streaming ---------------------------------------------------------------------

// Reads and parses ADT files on a worker thread; World::update() integrates the results.
struct World::Streamer {
    struct Result {
        int tx = 0, ty = 0;
        std::expected<formats::AdtFile, std::string> adt = std::unexpected(std::string());
    };

    Streamer(const vfs::FileSystem& fs, std::string mapDirectory, bool bigAlpha)
        : m_fs(fs), m_mapDirectory(std::move(mapDirectory)), m_bigAlpha(bigAlpha),
          m_thread([this](std::stop_token stop) { run(stop); }) {}

    void request(int tx, int ty) {
        {
            std::scoped_lock lock(m_mutex);
            m_requests.push_back({tx, ty});
        }
        m_wake.notify_one();
    }
    std::optional<Result> poll() {
        std::scoped_lock lock(m_mutex);
        if (m_done.empty()) return std::nullopt;
        Result r = std::move(m_done.front());
        m_done.pop_front();
        return r;
    }

    // Parsing only touches the (thread-safe) file system and plain data, never the GPU.
    static Result load(const vfs::FileSystem& fs, std::string_view mapDirectory, bool bigAlpha, int tx, int ty) {
        Result r{tx, ty};
        const auto path = formats::adtPath(mapDirectory, tx, ty);
        auto bytes = fs.read(path);
        if (!bytes)
            r.adt = std::unexpected(std::format("{} not found", path));
        else if (auto adt = formats::parseAdt(*bytes, bigAlpha))
            r.adt = std::move(*adt);
        else
            r.adt = std::unexpected(std::format("{}: {}", path, adt.error()));
        return r;
    }

    void run(std::stop_token stop) {
        while (true) {
            std::pair<int, int> next;
            {
                std::unique_lock lock(m_mutex);
                if (!m_wake.wait(lock, stop, [&] { return !m_requests.empty(); })) return;
                next = m_requests.front();
                m_requests.pop_front();
            }
            auto result = load(m_fs, m_mapDirectory, m_bigAlpha, next.first, next.second);
            if (result.adt) prefetchModels(*result.adt, stop);
            std::scoped_lock lock(m_mutex);
            m_done.push_back(std::move(result));
        }
    }

    std::set<int> pending; // tile keys requested and not yet integrated (main thread only)

private:
    // Reads every model, WMO group and texture the tile needs into the file system's prefetch
    // cache, so the main thread only parses and uploads them. Each path once per streamer.
    void prefetchModels(const formats::AdtFile& adt, std::stop_token stop) {
        const auto once = [&](const std::string& path) {
            return !path.empty() && m_seen.insert(core::toLowerAscii(path)).second;
        };
        const auto m2 = [&](const std::string& modelPath) { prefetchM2(m_fs, modelPath, once); };
        for (const auto& t : adt.textures)
            if (once(t)) m_fs.prefetch(t);
        for (const auto& p : adt.wmos) {
            if (stop.stop_requested() || !once(p.model)) continue;
            auto bytes = m_fs.read(p.model);
            if (!bytes) continue;
            auto root = formats::parseWmoRoot(*bytes);
            m_fs.keep(p.model, std::move(*bytes));
            if (!root) continue;
            for (std::uint32_t g = 0; g < root->groupCount; ++g) m_fs.prefetch(formats::wmoGroupPath(p.model, g));
            for (const auto& m : root->materials)
                if (once(m.texture1)) m_fs.prefetch(m.texture1);
            for (const auto& d : root->doodads)
                if (d.nameOffset < root->doodadNames.size()) m2(std::string(root->doodadNames.data() + d.nameOffset));
        }
        for (const auto& p : adt.doodads) {
            if (stop.stop_requested()) return;
            m2(p.model);
        }
    }

    std::unordered_set<std::string> m_seen; // worker thread only
    const vfs::FileSystem& m_fs;
    const std::string m_mapDirectory;
    const bool m_bigAlpha;
    std::mutex m_mutex;
    std::condition_variable_any m_wake;
    std::deque<std::pair<int, int>> m_requests;
    std::deque<Result> m_done;
    std::jthread m_thread; // last: started after everything it uses, stopped and joined first
};

// Reads the models placed one at a time (spell effects) on a worker thread, as the Streamer does a
// tile's (T-0156): the main thread then only parses and uploads them, and the first cast of a spell
// does not wait on the archives.
struct World::ModelLoader {
    explicit ModelLoader(const vfs::FileSystem& fs) : m_fs(fs), m_thread([this](std::stop_token stop) { run(stop); }) {}

    // True once the files of `key` (a lower-cased .m2 path) have been read; asks for them the first time.
    bool ready(const std::string& key) {
        {
            std::scoped_lock lock(m_mutex);
            if (m_done.contains(key)) return true;
            if (!m_asked.insert(key).second) return false;
            m_requests.push_back(key);
        }
        m_wake.notify_one();
        return false;
    }

private:
    void run(std::stop_token stop) {
        const auto once = [&](const std::string& path) {
            return !path.empty() && m_seen.insert(core::toLowerAscii(path)).second;
        };
        while (true) {
            std::string key;
            {
                std::unique_lock lock(m_mutex);
                if (!m_wake.wait(lock, stop, [&] { return !m_requests.empty(); })) return;
                key = std::move(m_requests.front());
                m_requests.pop_front();
            }
            prefetchM2(m_fs, key, once);
            std::scoped_lock lock(m_mutex);
            m_done.insert(std::move(key));
        }
    }

    std::unordered_set<std::string> m_seen; // worker thread only
    const vfs::FileSystem& m_fs;
    std::mutex m_mutex;
    std::condition_variable_any m_wake;
    std::deque<std::string> m_requests;
    std::unordered_set<std::string> m_asked, m_done;
    std::jthread m_thread; // last: started after everything it uses, stopped and joined first
};

bool World::wanted(formats::TileCoord tile, const glm::dvec3& p, double distance) const {
    return tile.inMap() && m_wdt && m_wdt->hasTile(tile.tx, tile.ty) && tile.distanceTo(p.x, p.y) <= distance;
}

std::expected<std::size_t, std::string> World::loadAround(std::string_view mapDirectory, double x, double y) {
    auto wdtBytes = m_fs.read(formats::wdtPath(mapDirectory));
    if (!wdtBytes) return std::unexpected(std::format("{} not found", formats::wdtPath(mapDirectory)));
    auto wdt = formats::parseWdt(*wdtBytes);
    if (!wdt) return std::unexpected(wdt.error());

    m_device.device().waitIdle(); // lint: allow(wait-idle) (re)loading a map, not per frame
    m_streamer.reset();
    for (auto it = m_tiles.begin(); it != m_tiles.end();) removeTile((it++)->first);
    m_device.destroyRetired(); // idle already: no need to keep the old tiles for frames in flight
    m_mapDirectory = mapDirectory;
    m_wdt = std::make_unique<formats::WdtFile>(std::move(*wdt));
    if (m_lights) m_mapId = m_lights->mapId(mapDirectory).value_or(0);
    m_streamer = std::make_unique<Streamer>(m_fs, m_mapDirectory, m_wdt->bigAlpha());

    // Everything in range now, so the first frame (and every screenshot) is complete.
    const glm::dvec3 position(x, y, 0.0);
    const auto centre = formats::TileCoord::at(static_cast<float>(x), static_cast<float>(y));
    const int reach = static_cast<int>(m_streamDistance / formats::kTileSize) + 1;
    for (int ty = centre.ty - reach; ty <= centre.ty + reach; ++ty) {
        for (int tx = centre.tx - reach; tx <= centre.tx + reach; ++tx) {
            if (!wanted({tx, ty}, position, m_streamDistance)) continue;
            auto r = Streamer::load(m_fs, m_mapDirectory, m_wdt->bigAlpha(), tx, ty);
            if (!r.adt) {
                log::warn("world: {}", r.adt.error());
                continue;
            }
            addTile(tx, ty, *r.adt);
        }
    }
    log::info("world: loaded {} tiles of {} around ({:.1f}, {:.1f}): {} WMOs, {} doodads ({} models), {} textures",
              m_tiles.size(), mapDirectory, x, y, m_wmos->instanceCount(), m_m2s->instanceCount(), m_m2s->modelCount(),
              m_textures->textureCount());
    return m_tiles.size();
}

std::uint32_t World::addUnit(const CharacterLook& look) {
    gx::Uploader uploader(m_device);
    auto appearance = std::make_shared<ModelAppearance>(realizeLook(look, m_fs, *m_textures, uploader));
    const auto id = m_m2s->addUnit(look.model, std::move(appearance), uploader);
    if (id != 0) {
        m_m2s->setUnitTransform(id, glm::dvec3(0.0), 0.0f, look.scale);
        for (const auto& item : look.attachments) { // helm, shoulders, weapons: texture type 2
            auto skin = std::make_shared<ModelAppearance>();
            if (!item.texture.empty()) {
                skin->held.push_back(m_textures->acquire(item.texture, uploader));
                skin->textures[std::to_underlying(TextureType::ObjectSkin)] = skin->held.back().slot();
            }
            const auto point = std::to_underlying(item.attachment);
            if (m_m2s->attachUnit(id, point, item.model, std::move(skin), uploader) == 0)
                log::debug("world: {} not attached (point {})", item.model, point);
        }
    }
    uploader.flush();
    return id;
}

bool World::modelReady(const std::string& model) {
    return m_m2s->hasModel(model) || m_modelLoader->ready(core::toLowerAscii(formats::m2Path(model)));
}

std::uint32_t World::addModel(const std::string& model) {
    gx::Uploader uploader(m_device);
    const auto id = m_m2s->addUnit(model, std::make_shared<ModelAppearance>(), uploader);
    uploader.flush();
    return id;
}

std::uint32_t World::attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) {
    gx::Uploader uploader(m_device);
    const auto id = m_m2s->attachUnit(parent, attachmentId, model, std::make_shared<ModelAppearance>(), uploader);
    uploader.flush();
    return id;
}

void World::setUnitTransform(std::uint32_t id, const glm::dvec3& position, float orientation, float scale) {
    m_m2s->setUnitTransform(id, position, orientation, scale);
}

void World::setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation, float scale) {
    m_m2s->setUnitTransform(id, position, rotation, scale);
}

void World::removeUnit(std::uint32_t id) { m_m2s->removeUnit(id); }

bool World::setUnitAnimation(std::uint32_t id, std::uint16_t animationId, bool loop, float rate) {
    return m_m2s->setUnitAnimation(id, animationId, loop, rate);
}

std::uint32_t World::unitAnimationDuration(std::uint32_t id) const { return m_m2s->unitAnimationDuration(id); }

bool World::unitAnimationFinished(std::uint32_t id) const { return m_m2s->unitAnimationFinished(id); }

bool World::unitHasAnimation(std::uint32_t id, std::uint16_t animationId) const {
    return m_m2s->unitHasAnimation(id, animationId);
}

void World::setUnitGhost(std::uint32_t id, bool ghost) { m_m2s->setUnitGhost(id, ghost); }

std::pair<std::uint16_t, std::uint16_t> World::unitSwingAnimations(std::uint32_t id) const {
    return m_m2s->unitSwingAnimations(id);
}

std::optional<UnitBounds> World::unitBounds(std::uint32_t id) const { return m_m2s->unitBounds(id); }

std::optional<double> World::terrainHeight(double x, double y) const {
    const auto at = formats::TileCoord::chunkAt(x, y);
    const auto it = m_tiles.find(at.tile.key());
    if (it == m_tiles.end() || it->second.heights.empty()) return std::nullopt;
    const auto& c = it->second.heights[at.index()];
    const auto h = formats::terrainHeight(c.position, c.heights, c.holes, static_cast<float>(x), static_cast<float>(y));
    return h ? std::optional<double>(*h) : std::nullopt;
}

std::optional<double> World::groundHeight(const glm::dvec3& position, double stepUp) const {
    const double top = position.z + stepUp;
    std::optional<double> best;
    if (const auto h = terrainHeight(position.x, position.y); h && *h <= top) best = *h;
    for (const auto floor :
         {m_wmos->floorBelow({position.x, position.y, top}), m_m2s->floorBelow({position.x, position.y, top})})
        if (floor && (!best || *floor > *best)) best = floor;
    return best;
}

bool World::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                               std::vector<CollisionTriangle>& out) const {
    // Terrain: the cells of the chunks under the box, four triangles each around the cell's inner
    // vertex (as formats::terrainHeight splits them), facing up.
    constexpr double kTile = 1600.0 / 3.0, kUnit = formats::kUnitSize;
    const double x0 = origin.x + lo.x, x1 = origin.x + hi.x, y0 = origin.y + lo.y, y1 = origin.y + hi.y;
    // Global chunk rows count down from the map's high x (rows) and high y (columns).
    constexpr int kLast = formats::kTilesPerRow * 16 - 1;
    const auto chunkIndex = [](double w) {
        return static_cast<int>(std::floor((formats::kTilesPerRow / 2.0 - w / kTile) * 16.0));
    };
    for (int row = std::max(chunkIndex(x1), 0); row <= std::min(chunkIndex(x0), kLast); ++row) {
        for (int col = std::max(chunkIndex(y1), 0); col <= std::min(chunkIndex(y0), kLast); ++col) {
            const auto it = m_tiles.find(tileKey(col / 16, row / 16));
            if (it == m_tiles.end() || it->second.heights.empty()) continue;
            const auto& c = it->second.heights[static_cast<std::size_t>((row % 16) * 16 + col % 16)];
            const auto cell = [&](float corner, double w) {
                return std::clamp(static_cast<int>(std::floor((corner - w) / kUnit)), 0, 7);
            };
            const auto vertex = [&](float r, float q, std::size_t i) {
                return glm::vec3(static_cast<float>(c.position[0] - r * kUnit - origin.x),
                                 static_cast<float>(c.position[1] - q * kUnit - origin.y),
                                 static_cast<float>(c.position[2] + c.heights[i] - origin.z));
            };
            for (int r = cell(c.position[0], x1); r <= cell(c.position[0], x0); ++r) {
                for (int q = cell(c.position[1], y1); q <= cell(c.position[1], y0); ++q) {
                    if (c.holes & (1u << ((r / 2) * 4 + (q / 2)))) continue;
                    const auto rf = static_cast<float>(r), qf = static_cast<float>(q);
                    const auto outer = [&](int dr, int dq) {
                        return vertex(rf + static_cast<float>(dr), qf + static_cast<float>(dq),
                                      static_cast<std::size_t>((r + dr) * 17 + q + dq));
                    };
                    const glm::vec3 centre = vertex(rf + 0.5f, qf + 0.5f, static_cast<std::size_t>(r * 17 + 9 + q));
                    const std::array<glm::vec3, 4> ring{outer(0, 0), outer(0, 1), outer(1, 1), outer(1, 0)};
                    for (std::size_t k = 0; k < 4; ++k) {
                        auto t = CollisionTriangle::make(centre, ring[k], ring[(k + 1) % 4]);
                        if (t && t->normal.z < 0.0f) t = CollisionTriangle::make(centre, ring[(k + 1) % 4], ring[k]);
                        if (t) out.push_back(*t);
                    }
                }
            }
        }
    }
    m_wmos->collisionTriangles(origin, lo, hi, out);
    m_m2s->collisionTriangles(origin, lo, hi, out);
    const auto here = formats::TileCoord::chunkAt(origin.x, origin.y).tile;
    return m_tiles.contains(here.key());
}

void World::update(const glm::dvec3& position) {
    if (!m_streamer) return;
    // Drop tiles well out of range (the margin keeps a tile on a boundary from flickering in and out).
    constexpr double kUnloadMargin = 200.0;
    std::vector<int> drop;
    for (const auto& [key, tileState] : m_tiles) {
        const auto tile = formats::TileCoord::fromKey(key);
        if (!wanted(tile, position, m_streamDistance + kUnloadMargin)) drop.push_back(key);
    }
    for (const int key : drop) removeTile(key); // GPU data is retired, not freed: frames in flight may use it

    // Request what's missing, nearest first.
    const auto centre = formats::TileCoord::at(static_cast<float>(position.x), static_cast<float>(position.y));
    const int reach = static_cast<int>(m_streamDistance / formats::kTileSize) + 1;
    std::vector<formats::TileCoord> missing;
    for (int ty = centre.ty - reach; ty <= centre.ty + reach; ++ty)
        for (int tx = centre.tx - reach; tx <= centre.tx + reach; ++tx)
            if (!m_tiles.contains(tileKey(tx, ty)) && !m_streamer->pending.contains(tileKey(tx, ty)) &&
                wanted({tx, ty}, position, m_streamDistance))
                missing.emplace_back(tx, ty);
    // Nearest to the centre first, so the tile under the camera arrives before its neighbours.
    std::ranges::sort(missing, {}, [&](const formats::TileCoord& t) {
        return std::abs(t.tx - centre.tx) + std::abs(t.ty - centre.ty);
    });
    for (const auto& [tx, ty] : missing) {
        m_streamer->pending.insert(tileKey(tx, ty));
        m_streamer->request(tx, ty);
    }

    // Integrate at most one parsed tile per frame; it uploads its GPU data synchronously.
    if (auto r = m_streamer->poll()) {
        const int key = tileKey(r->tx, r->ty);
        m_streamer->pending.erase(key);
        if (!r->adt)
            log::warn("world: {}", r->adt.error());
        else if (!m_tiles.contains(key) && wanted({r->tx, r->ty}, position, m_streamDistance + kUnloadMargin)) {
            const auto t0 = std::chrono::steady_clock::now();
            addTile(r->tx, r->ty, *r->adt);
            log::debug("world: streamed in tile {}_{} in {:.1f} ms ({} tiles)", r->tx, r->ty,
                       std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                       m_tiles.size());
        }
    }
}

void World::addTile(int tx, int ty, formats::AdtFile& adt) {
    gx::Uploader uploader(m_device);
    if (auto r = m_terrain->addTile(adt, tx, ty, uploader); !r) {
        log::warn("world: tile {}_{}: {}", tx, ty, r.error());
        return;
    }
    TileState tile;
    tile.heights.resize(256);
    for (const auto& c : adt.chunks)
        if (c.indexX < 16 && c.indexY < 16) tile.heights[c.indexY * 16 + c.indexX] = {c.position, c.heights, c.holes};
    for (const auto& p : adt.wmos)
        if (std::ranges::find(tile.wmoIds, p.uniqueId) == tile.wmoIds.end()) tile.wmoIds.push_back(p.uniqueId);
    for (const auto& p : adt.doodads)
        if (std::ranges::find(tile.m2Ids, p.uniqueId) == tile.m2Ids.end()) tile.m2Ids.push_back(p.uniqueId);
    for (const auto id : tile.wmoIds) ++m_wmoRefs[id];
    for (const auto id : tile.m2Ids) ++m_m2Refs[id];

    // The renderers skip placements that are already there (listed by a neighbouring tile).
    const auto wmos = m_wmos->addPlacements(adt.wmos, uploader);
    m_m2s->addInstances(wmos.doodads, uploader);
    m_m2s->addPlacements(adt.doodads, uploader);
    if (m_details) m_details->addTile(adt, tx, ty, uploader);
    // The liquid grid answers "how deep is it here" every frame for swimming, so it is filled with the
    // same values the renderer draws from (the renderer's own copy lives on the GPU).
    m_liquidGrid.addTile(tx, ty, adt);
    for (const auto& l : wmos.liquids)
        m_liquidGrid.addWmoLiquid(*l.liquid, l.type, l.placement.position, l.placement.rotation, l.uniqueId);
    if (m_liquids) {
        m_liquids->addTile(adt, tx, ty, uploader);
        for (const auto& l : wmos.liquids)
            m_liquids->addWmoLiquid(*l.liquid, l.type, l.placement.position, l.placement.rotation, l.uniqueId,
                                    uploader);
    }
    uploader.flush();
    m_tiles.emplace(tileKey(tx, ty), std::move(tile));
}

// The caller makes sure the GPU is no longer using the tile's resources.
void World::removeTile(int key) {
    const auto it = m_tiles.find(key);
    if (it == m_tiles.end()) return;
    const auto tile = formats::TileCoord::fromKey(key);
    m_terrain->removeTile(tile.tx, tile.ty);
    if (m_details) m_details->removeTile(tile.tx, tile.ty);
    m_liquidGrid.removeTile(tile.tx, tile.ty);
    if (m_liquids) m_liquids->removeTile(tile.tx, tile.ty);
    // A placement goes when the last tile listing it does.
    for (const auto id : it->second.wmoIds) {
        if (--m_wmoRefs[id] > 0) continue;
        m_wmoRefs.erase(id);
        m_wmos->remove(id);
        m_m2s->remove(wmoDoodadOwner(id));
        m_liquidGrid.removeWmo(id);
        if (m_liquids) m_liquids->removeWmo(id);
    }
    for (const auto id : it->second.m2Ids) {
        if (--m_m2Refs[id] > 0) continue;
        m_m2Refs.erase(id);
        m_m2s->remove(id);
    }
    m_tiles.erase(it);
}

void World::setGroundEffects(std::uint32_t density, float distance) {
    if (!m_details) return;
    m_details->setDensity(density);
    m_details->setDistance(distance);
}

void World::setSpecular(bool enabled) {
    m_specular = enabled;
    m_terrain->setSpecular(enabled);
}

void World::draw(const gx::FrameContext& frame, const Camera& viewCamera) {
    // What nobody has used for the grace period goes: models first, so their textures go idle too.
    m_wmos->collect();
    m_m2s->collect();
    m_textures->collect();
    Camera camera = viewCamera;
    LightState light;
    if (m_lights) {
        light = m_lights->evaluate(m_mapId, camera.position, timeOfDay);
    } else { // fallback: neutral daylight
        light.colors.fill(glm::vec3(0.6f));
        const auto bodies = skyBodies(timeOfDay);
        light.sunDirection = bodies.sun;
        light.moonDirection = bodies.moon;
        light.lightDirection = lightDirection(timeOfDay);
    }
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);
    SceneUniformData u{};
    u.viewProj = camera.viewProjection(aspect);
    camera.frustum = Frustum::fromViewProjection(u.viewProj);
    u.invViewProj = glm::inverse(u.viewProj);
    u.sunDirection = glm::vec4(light.sunDirection, 0);
    u.lightDirection = glm::vec4(light.lightDirection, 0);
    if (frame.glow) frame.glow->glow = light.glow;
    u.directColor = glm::vec4(light.color(LightColor::Direct), 0);
    u.ambientColor = glm::vec4(light.color(LightColor::Ambient), 0);
    u.fogColor = glm::vec4(light.color(LightColor::Fog), 0);
    u.fogRange = glm::vec4(light.fogStart, light.fogEnd, 0, 0);
    for (int i = 0; i < 5; ++i)
        u.sky[i] = glm::vec4(light.colors[std::to_underlying(LightColor::SkyTop) + static_cast<std::size_t>(i)], 0);
    u.sunColor = glm::vec4(light.color(LightColor::Sun), 0);
    u.sunHaloColor = glm::vec4(light.color(LightColor::SunHalo), 0);
    // Terrain specular: the client's c27 is the Sun band with a hardcoded exponent (T-0106). Zeroed
    // when the specular CVar is off, like the client's non-specular path, which adds no term at all.
    u.specular = m_specular ? glm::vec4(light.color(LightColor::Sun), kTerrainSpecularExponent) : glm::vec4(0.0f);
    // Inside a WMO with no portal to the outside, the original draws no terrain, sky or outdoor
    // doodads; whatever the WMO doesn't cover shows the fog colour.
    // The client locates the player; a free camera stands in for the player's eye, so look up the
    // point where the feet would be (approximation, see docs/formats/wmo.md#indoor-culling).
    constexpr double kEyeHeight = 1.5;
    const auto location = m_wmos->locate(camera.position - glm::dvec3(0.0, 0.0, kEyeHeight));
    const bool outdoor = !location.interior || location.outdoorVisible;
    if (outdoor != m_outdoor) {
        log::debug("world: camera {} at ({:.1f}, {:.1f}, {:.1f})",
                   outdoor ? "sees outdoors" : "is indoors, outdoors hidden", camera.position.x, camera.position.y,
                   camera.position.z);
        m_outdoor = outdoor;
    }
    if (!outdoor) {
        for (auto& sky : u.sky) sky = u.fogColor;
        u.sunColor = u.fogColor;
        u.sunHaloColor = glm::vec4(0.0f);
    }
    m_uniforms->update(frame.frameSlot, u);

    if (m_skyVisible) m_sky->draw(frame, light);
    if (outdoor) m_terrain->draw(frame, camera);
    m_wmos->draw(frame, camera, false);
    m_m2s->prepare(frame, camera, outdoor);
    m_m2s->draw(frame, camera, false);
    if (m_details && outdoor) m_details->draw(frame, camera);
    if (m_liquids) m_liquids->draw(frame, camera, light, static_cast<std::uint64_t>(frame.time * 1000.0), outdoor);
    m_wmos->draw(frame, camera, true); // transparent geometry after everything opaque
    m_m2s->draw(frame, camera, true);
}

} // namespace ow::world
