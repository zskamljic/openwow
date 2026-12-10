#include "ow/world/world.hpp"

#include "ow/world/animation_map.hpp"

#include "ow/db/database.hpp"

#include "ow/core/log.hpp"
#include "ow/core/scope.hpp"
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
#include "ow/world/m2_lighting.hpp"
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
#include <span>
#include <stop_token>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>

namespace ow::world {

namespace {
// Test seam for the error policy: OW_FORCE_WORLD_FAILURE=<stage> (textures, uniforms or m2) makes
// World::create fail at that stage without allocating GPU memory, so the path from a failed factory
// through Scene::load's report to the app's clean exit can be exercised on any machine, including
// one with plenty of VRAM. Documented in docs/TESTING.md; unset in normal use.
std::optional<std::string> testForcedFailure(std::string_view stage) {
    const char* wanted =
        std::getenv("OW_FORCE_WORLD_FAILURE"); // NOLINT(concurrency-mt-unsafe) nothing in the process calls setenv
    if (wanted == nullptr || *wanted == '\0' || std::string_view(wanted) != stage) {
        return std::nullopt;
    }
    return std::format("forced failure at '{}' (OW_FORCE_WORLD_FAILURE)", stage);
}

// Reads an M2, its first skin and its textures into the file system's prefetch cache, so the main
// thread only parses and uploads them. `once(path)` is false for a path already read. Loader threads.
template <class Once> void prefetchM2(const vfs::FileSystem& fs, const std::string& modelPath, Once once) {
    const auto path = formats::m2Path(modelPath);
    if (!once(path)) {
        return;
    }
    auto bytes = fs.read(path);
    if (!bytes) {
        return;
    }
    if (auto model = formats::parseM2(*bytes)) {
        for (const auto& t : model->textures) {
            if (once(t.filename)) {
                fs.prefetch(t.filename);
            }
        }
    }
    fs.keep(path, std::move(*bytes));
    fs.prefetch(formats::m2SkinPath(path, 0));
}
} // namespace

// --- FrameUniforms ------------------------------------------------------------------

std::expected<std::unique_ptr<FrameUniforms>, std::string> FrameUniforms::create(const gx::Device& device) {
    auto uniforms = std::unique_ptr<FrameUniforms>(new FrameUniforms());
    const auto& dev = device.device();
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
    };
    uniforms->m_layout = vk::raii::DescriptorSetLayout(dev, {.bindingCount = 1, .pBindings = &binding});
    const vk::DescriptorPoolSize size{
        .type = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = gx::Renderer::kFramesInFlight,
    };
    uniforms->m_pool = vk::raii::DescriptorPool(dev, {
                                                         .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                         .maxSets = gx::Renderer::kFramesInFlight,
                                                         .poolSizeCount = 1,
                                                         .pPoolSizes = &size,
                                                     });
    for (std::uint32_t i = 0; i < gx::Renderer::kFramesInFlight; ++i) {
        Frame f;
        auto uniform =
            gx::Buffer::create(device, sizeof(SceneUniformData), vk::BufferUsageFlagBits::eUniformBuffer, true);
        if (!uniform) {
            return std::unexpected(std::format("frame {} uniform buffer: {}", i, uniform.error()));
        }
        f.buffer = std::move(*uniform);
        const vk::DescriptorSetLayout layout = *uniforms->m_layout;
        f.set = std::move(vk::raii::DescriptorSets(
            dev, {.descriptorPool = *uniforms->m_pool, .descriptorSetCount = 1, .pSetLayouts = &layout})[0]);
        const vk::DescriptorBufferInfo info{
            .buffer = f.buffer.handle(),
            .offset = 0,
            .range = sizeof(SceneUniformData),
        };
        dev.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = *f.set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eUniformBuffer,
                .pBufferInfo = &info,
            },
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
    if (auto forced = testForcedFailure("textures")) {
        return std::unexpected(std::format("texture cache: {}", *forced));
    }
    auto textures = TextureCache::create(device, fs);
    if (!textures) {
        return std::unexpected(std::format("texture cache: {}", textures.error()));
    }
    if (auto forced = testForcedFailure("uniforms")) {
        return std::unexpected(std::format("frame uniforms: {}", *forced));
    }
    auto uniforms = FrameUniforms::create(device);
    if (!uniforms) {
        return std::unexpected(std::format("frame uniforms: {}", uniforms.error()));
    }
    if (auto forced = testForcedFailure("m2")) {
        return std::unexpected(std::format("m2: {}", *forced));
    }
    auto m2s = M2Renderer::create(device, fs, **textures, **uniforms, colorFormat, depthFormat);
    if (!m2s) {
        return std::unexpected(std::format("m2: {}", m2s.error()));
    }
    return std::unique_ptr<World>(new World(device, fs, db, colorFormat, depthFormat, randomTable, std::move(*textures),
                                            std::move(*uniforms), std::move(*m2s)));
}

// --- Tile streaming ---------------------------------------------------------------------

// Reads and parses ADT files on a worker thread; World::update() integrates the results.
struct World::Streamer {
    struct Result {
        int tx = 0, ty = 0;
        std::expected<formats::AdtFile, std::string> adt = std::unexpected(std::string());
        TileAssets assets;                  // its models and textures, read and parsed
        std::optional<TerrainMesh> terrain; // its mesh and alpha layers
        std::vector<DetailChunk> details;   // its chunks as ground clutter reads them
    };
    // What the worker needs besides the file system, fixed while the map is loaded.
    struct Config {
        std::string mapDirectory;
        bool bigAlpha = false;
        bool specular = true;                   // terrain loads "<name>_s.blp" (World::setSpecular)
        const ResidentKeys* resident = nullptr; // what is loaded already: not prepared again
        const LiquidTypes* liquids = nullptr;   // for the water frames' names; null without LiquidType.dbc
        std::uint32_t mapId = 0;                // Map.dbc id (MCLQ magma is Green Lava in Outland)
    };

    Streamer(const vfs::FileSystem& fs, Config config)
        : m_fs(fs), m_config(std::move(config)), m_thread([this](const std::stop_token& stop) { run(stop); }) {}

    void request(int tx, int ty) {
        {
            std::scoped_lock const lock(m_mutex);
            m_requests.emplace_back(tx, ty);
        }
        m_wake.notify_one();
    }
    std::optional<Result> poll() {
        std::scoped_lock const lock(m_mutex);
        if (m_done.empty()) {
            return std::nullopt;
        }
        Result r = std::move(m_done.front());
        m_done.pop_front();
        return r;
    }

    // Parsing only touches the (thread-safe) file system and plain data, never the GPU.
    static Result load(const vfs::FileSystem& fs, const Config& config, int tx, int ty,
                       const std::stop_token& stop = {}) {
        Result r;
        r.tx = tx;
        r.ty = ty;
        const auto path = formats::adtPath(config.mapDirectory, tx, ty);
        auto bytes = fs.read(path);
        if (!bytes) {
            r.adt = std::unexpected(std::format("{} not found", path));
        } else if (auto adt = formats::parseAdt(*bytes, config.bigAlpha, config.mapId)) {
            r.adt = std::move(*adt);
        } else {
            r.adt = std::unexpected(std::format("{}: {}", path, adt.error()));
        }
        // A stop (the map unloads) refuses the work left: the result is never integrated.
        if (r.adt && !stop.stop_requested()) {
            r.terrain = buildTerrainMesh(*r.adt, tx, ty);
            for (const auto& c : r.adt->chunks) {
                r.details.push_back(DetailChunk::from(c, tx, ty));
            }
            if (stop.stop_requested()) {
                return r;
            }
            prepareAssets(fs, config, *r.adt, r.assets, stop);
        }
        return r;
    }

    void run(const std::stop_token& stop) {
        while (true) {
            std::pair<int, int> next;
            {
                std::unique_lock lock(m_mutex);
                if (!m_wake.wait(lock, stop, [&] { return !m_requests.empty(); })) {
                    return;
                }
                next = m_requests.front();
                m_requests.pop_front();
            }
            auto result = load(m_fs, m_config, next.first, next.second, stop);
            std::scoped_lock const lock(m_mutex);
            m_done.push_back(std::move(result));
        }
    }

    // Tile keys requested and not yet integrated (main thread only).
    [[nodiscard]] std::set<int>& pending() noexcept { return m_pending; }

private:
    std::set<int> m_pending;
    // Prepares the models the tile places (its doodads, its WMOs and their doodad sets) and decodes the
    // textures they and the terrain show, as the renderers would load them; what is loaded already is
    // left out. The main thread then only uploads (T-0202).
    static void prepareAssets(const vfs::FileSystem& fs, const Config& config, const formats::AdtFile& adt,
                              TileAssets& out, const std::stop_token& stop) {
        AssetPreparer prepare(fs, config.resident, out, stop);
        for (const auto& t : adt.textures) { // as TextureCache::acquireSpecular picks
            const auto specular = specularPath(t);
            prepare.texture(config.specular && specular != t && fs.exists(specular) ? std::string_view(specular)
                                                                                    : std::string_view(t));
        }
        if (!prepareWmos(fs, config, adt, out, prepare, stop)) {
            return;
        }
        for (const auto& p : adt.doodads) {
            prepare.m2(p.model);
        }
        prepareLiquids(fs, config, adt, prepare);
    }

    // Set 0 is always placed, plus the placement's own (WmoRenderer::addPlacements).
    static void prepareWmoDoodads(AssetPreparer& prepare, const formats::WmoRoot& root, std::uint32_t placementSet) {
        for (std::size_t set = 0; set < root.doodadSets.size(); ++set) {
            if (set != 0 && set != placementSet) {
                continue;
            }
            const auto& range = root.doodadSets[set];
            for (std::uint32_t i = range.first; i < range.first + range.count && i < root.doodads.size(); ++i) {
                if (const auto offset = root.doodads[i].nameOffset; offset < root.doodadNames.size()) {
                    prepare.m2(std::string_view(std::span(root.doodadNames).subspan(offset).data()));
                }
            }
        }
    }

    // The tile's WMOs, their textures and doodads. False: stopped.
    static bool prepareWmos(const vfs::FileSystem& fs, const Config& config, const formats::AdtFile& adt,
                            TileAssets& out, AssetPreparer& prepare, const std::stop_token& stop) {
        const auto failed = [&](const std::string& key) { return config.resident && config.resident->failed(key); };
        const auto loaded = [&](const std::string& key) { return config.resident && config.resident->contains(key); };
        for (const auto& p : adt.wmos) {
            if (stop.stop_requested()) {
                return false;
            }
            auto key = core::toLowerAscii(p.model);
            if (out.wmos.contains(key) || failed(key)) { // a failed WMO places no doodads either
                continue;
            }
            if (loaded(key)) { // its doodads may still be new (another set, or freed): the root names them
                if (const auto bytes = fs.read(p.model)) {
                    if (const auto root = formats::parseWmoRoot(*bytes)) {
                        prepareWmoDoodads(prepare, *root, p.doodadSet);
                    }
                }
                continue;
            }
            auto prepared = prepareWmo(fs, p.model);
            if (prepared) {
                for (const auto& m : prepared->root.materials) {
                    prepare.texture(m.texture1);
                }
                prepareWmoDoodads(prepare, prepared->root, p.doodadSet);
            }
            out.wmos.emplace(std::move(key), std::move(prepared));
        }
        return true;
    }

    // A liquid type's animation frames, the first time it shows (LiquidRenderer::animation).
    static void prepareLiquids(const vfs::FileSystem& fs, const Config& config, const formats::AdtFile& adt,
                               AssetPreparer& prepare) {
        if (config.liquids == nullptr) {
            return;
        }
        std::set<std::uint32_t> types;
        for (const auto& l : adt.liquids) {
            types.insert(l.type);
        }
        for (const auto type : types) {
            for (const auto& path : liquidFramePaths(fs, config.liquids->find(type))) {
                prepare.texture(path);
            }
        }
    }

    const vfs::FileSystem& m_fs;
    const Config m_config;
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
    explicit ModelLoader(const vfs::FileSystem& fs)
        : m_fs(fs), m_thread([this](const std::stop_token& stop) { run(stop); }) {}

    // True once the files of `key` (a lower-cased .m2 path) have been read; asks for them the first time.
    bool ready(const std::string& key) {
        {
            std::scoped_lock const lock(m_mutex);
            if (m_done.contains(key)) {
                return true;
            }
            if (!m_asked.insert(key).second) {
                return false;
            }
            m_requests.push_back(key);
        }
        m_wake.notify_one();
        return false;
    }

private:
    void run(const std::stop_token& stop) {
        const auto once = [&](const std::string& path) {
            return !path.empty() && m_seen.insert(core::toLowerAscii(path)).second;
        };
        while (true) {
            std::string key;
            {
                std::unique_lock lock(m_mutex);
                if (!m_wake.wait(lock, stop, [&] { return !m_requests.empty(); })) {
                    return;
                }
                key = std::move(m_requests.front());
                m_requests.pop_front();
            }
            prefetchM2(m_fs, key, once);
            std::scoped_lock const lock(m_mutex);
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

// Prepares the files of the units asked for (World::requestUnit) on a worker thread, in the order asked, as
// the Streamer does a tile's: what the renderers have loaded already is left out.
struct World::UnitLoader {
    struct Done {
        CharacterLook look;
        TileAssets assets;
    };

    UnitLoader(const vfs::FileSystem& fs, const ResidentKeys& resident)
        : m_fs(fs), m_resident(resident), m_thread([this](const std::stop_token& stop) { run(stop); }) {}

    std::uint32_t request(CharacterLook look) {
        std::uint32_t ticket = 0;
        {
            std::scoped_lock const lock(m_mutex);
            ticket = m_next++;
            if (m_next == 0) {
                m_next = 1;
            }
            m_requests.emplace_back(ticket, std::move(look));
        }
        m_wake.notify_one();
        return ticket;
    }
    std::optional<Done> take(std::uint32_t ticket) {
        std::scoped_lock const lock(m_mutex);
        const auto it = m_done.find(ticket);
        if (it == m_done.end()) {
            return std::nullopt;
        }
        std::optional<Done> out(std::move(it->second));
        m_done.erase(it);
        return out;
    }
    void cancel(std::uint32_t ticket) {
        std::scoped_lock const lock(m_mutex);
        std::erase_if(m_requests, [&](const auto& r) { return r.first == ticket; });
        m_done.erase(ticket);
        if (m_working == ticket) {
            m_cancelled = true;
        }
    }

private:
    void run(const std::stop_token& stop) {
        while (true) {
            std::pair<std::uint32_t, CharacterLook> next;
            {
                std::unique_lock lock(m_mutex);
                if (!m_wake.wait(lock, stop, [&] { return !m_requests.empty(); })) {
                    return;
                }
                next = std::move(m_requests.front());
                m_requests.pop_front();
                m_working = next.first;
                m_cancelled = false;
            }
            Done done{.look = std::move(next.second), .assets = {}};
            AssetPreparer prepare(m_fs, &m_resident, done.assets, stop);
            prepareLook(done.look, prepare, done.assets);
            std::scoped_lock const lock(m_mutex);
            if (!m_cancelled) {
                m_done.emplace(next.first, std::move(done));
            }
            m_working = 0;
        }
    }

    const vfs::FileSystem& m_fs;
    const ResidentKeys& m_resident;
    std::mutex m_mutex;
    std::condition_variable_any m_wake;
    std::deque<std::pair<std::uint32_t, CharacterLook>> m_requests;
    std::unordered_map<std::uint32_t, Done> m_done;
    std::uint32_t m_next = 1;
    std::uint32_t m_working = 0; // the ticket the worker is on (0: none)
    bool m_cancelled = false;    // ... and whether it was cancelled meanwhile
    std::jthread m_thread;       // last: started after everything it uses, stopped and joined first
};

// The constructor and the destructor live below, where the streamer and the model loader are
// complete: make_unique and the member unique_ptrs need their pointee at the point where the
// code is defined. They lived above before, and GCC happened to accept it; clang refuses an
// incomplete type there (found via clang-tidy, T-0206).
World::World(const gx::Device& device, const vfs::FileSystem& fs, const db::Database& db, vk::Format colorFormat,
             vk::Format depthFormat, const core::RandomTable& randomTable, std::unique_ptr<TextureCache> textures,
             std::unique_ptr<FrameUniforms> uniforms, std::unique_ptr<M2Renderer> m2s)
    : m_device(device), m_fs(fs), m_textures(std::move(textures)), m_uniforms(std::move(uniforms)),
      m_m2s(std::move(m2s)), m_modelLoader(std::make_unique<ModelLoader>(fs)),
      m_unitLoader(std::make_unique<UnitLoader>(fs, m_resident)) {
    if (auto lights = LightSystem::load(db)) {
        m_lights = std::make_unique<LightSystem>(std::move(*lights));
    } else {
        log::warn("world: {}; using fallback lighting", lights.error());
    }
    m_sky = std::make_unique<SkyRenderer>(device, *m_uniforms, *m_textures, colorFormat, depthFormat);
    m_terrain = std::make_unique<TerrainRenderer>(device, *m_textures, *m_uniforms, colorFormat, depthFormat);
    m_wmos = std::make_unique<WmoRenderer>(device, fs, *m_textures, *m_uniforms, colorFormat, depthFormat);
    m_textures->setResidentKeys(&m_resident);
    m_wmos->setResidentKeys(&m_resident);
    m_m2s->setResidentKeys(&m_resident);
    m_animationMap = std::make_unique<AnimationMap>(AnimationMap::load(db)); // T-0529: CGUnit_C_MapAnimation's table
    m_m2s->setAnimationMap(m_animationMap.get());
    if (auto effects = GroundEffects::load(db)) {
        m_details = std::make_unique<DetailDoodadRenderer>(device, fs, *m_textures, *m_uniforms, colorFormat,
                                                           depthFormat, std::move(*effects), randomTable);
    } else {
        log::warn("world: {}; no ground clutter", effects.error());
    }
    if (auto types = LiquidTypes::load(db)) {
        m_liquids = std::make_unique<LiquidRenderer>(device, fs, *m_textures, *m_uniforms, colorFormat, depthFormat,
                                                     std::move(*types));
    } else {
        log::warn("world: {}; no liquids", types.error());
    }
    if (auto shadow = SpellShadowRenderer::create(device, *m_textures, *m_uniforms, colorFormat, depthFormat)) {
        m_spellShadow = std::move(*shadow);
    } else {
        log::warn("world: {}; no ground circle", shadow.error());
    }
    if (auto chars = CharacterLibrary::load(db)) {
        m_characters = std::make_unique<CharacterLibrary>(*chars); // tables are references: move == copy
    } else {
        log::warn("world: {}; no characters", chars.error());
    }
}

World::~World() { // NOLINT(bugprone-exception-escape) Vulkan teardown: nothing left to do if a destruction call throws
    m_streamer.reset();
    m_modelLoader.reset();
    m_unitLoader.reset();
    m_device.device().waitIdle(); // lint: allow(wait-idle) teardown: one wait for every renderer below
    m_device.destroyRetired();    // retired tiles hold descriptor sets from the renderers' pools
    m_spellShadow.reset();
    m_liquids.reset();
    m_details.reset();
    m_m2s.reset();
    m_wmos.reset();
    m_terrain.reset();
    m_sky.reset();
}

bool World::wanted(formats::TileCoord tile, const glm::dvec3& p, double distance) const {
    return tile.inMap() && m_wdt && m_wdt->hasTile(tile.tx, tile.ty) && tile.distanceTo(p.x, p.y) <= distance;
}

std::expected<std::size_t, std::string> World::loadAround(std::string_view mapDirectory, double x, double y) {
    auto wdtBytes = m_fs.read(formats::wdtPath(mapDirectory));
    if (!wdtBytes) {
        return std::unexpected(std::format("{} not found", formats::wdtPath(mapDirectory)));
    }
    auto wdt = formats::parseWdt(*wdtBytes);
    if (!wdt) {
        return std::unexpected(wdt.error());
    }

    m_device.device().waitIdle(); // lint: allow(wait-idle) (re)loading a map, not per frame
    m_streamer.reset();
    for (auto it = m_tiles.begin(); it != m_tiles.end();) {
        removeTile((it++)->first);
    }
    m_device.destroyRetired(); // idle already: no need to keep the old tiles for frames in flight
    m_mapDirectory = mapDirectory;
    m_wdt = std::make_unique<formats::WdtFile>(std::move(*wdt));
    if (m_lights) {
        m_mapId = m_lights->mapId(mapDirectory).value_or(0);
    }
    const Streamer::Config config{
        .mapDirectory = m_mapDirectory,
        .bigAlpha = m_wdt->bigAlpha(),
        .specular = m_specular,
        .resident = &m_resident,
        .liquids = m_liquids ? &m_liquids->types() : nullptr,
        .mapId = m_mapId,
    };
    m_streamer = std::make_unique<Streamer>(m_fs, config);

    // Everything in range now, so the first frame (and every screenshot) is complete.
    const glm::dvec3 position(x, y, 0.0);
    const auto centre = formats::TileCoord::at(static_cast<float>(x), static_cast<float>(y));
    const int reach = static_cast<int>(m_streamDistance / formats::kTileSize) + 1;
    for (int ty = centre.ty - reach; ty <= centre.ty + reach; ++ty) {
        for (int tx = centre.tx - reach; tx <= centre.tx + reach; ++tx) {
            if (!wanted({.tx = tx, .ty = ty}, position, m_streamDistance)) {
                continue;
            }
            auto r = Streamer::load(m_fs, config, tx, ty);
            if (!r.adt) {
                log::warn("world: {}", r.adt.error());
                continue;
            }
            addTile(tx, ty, *r.adt, r.assets, r.terrain ? &*r.terrain : nullptr, &r.details);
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
    const auto id = m_m2s->addUnit(look.model, std::move(appearance), uploader, look.mapEntity);
    if (id != 0) {
        m_m2s->setUnitTransform(id, glm::dvec3(0.0), 0.0f, look.scale);
        m_unitShapes[id] = look.collision;
        attachLookItems(id, look.attachments, uploader);
    }
    uploader.flush();
    return id;
}

void World::attachLookItems(std::uint32_t id, std::span<const ItemModel> items, gx::Uploader& uploader) {
    auto& attached = m_lookAttachments[id];
    for (const auto& item : items) { // helm, shoulders, weapons: texture type 2
        auto skin = std::make_shared<ModelAppearance>();
        if (!item.texture.empty()) {
            skin->held.push_back(m_textures->acquire(item.texture, uploader));
            skin->textures[std::to_underlying(TextureType::ObjectSkin)] = skin->held.back().slot();
        }
        const auto point = std::to_underlying(item.attachment);
        if (const auto child = m_m2s->attachUnit(id, point, item.model, std::move(skin), uploader); child != 0) {
            attached.push_back(child);
        } else {
            log::debug("world: {} not attached (point {})", item.model, point);
        }
    }
}

void World::setUnitAttachments(std::uint32_t id, std::span<const ItemModel> items) {
    if (const auto it = m_lookAttachments.find(id); it != m_lookAttachments.end()) {
        for (const auto child : it->second) {
            m_m2s->removeUnit(child);
        }
        it->second.clear();
    }
    gx::Uploader uploader(m_device);
    attachLookItems(id, items, uploader);
    uploader.flush();
}

std::uint32_t World::requestUnit(CharacterLook look) { return m_unitLoader->request(std::move(look)); }

std::optional<std::uint32_t> World::takeUnit(std::uint32_t ticket) {
    auto done = m_unitLoader->take(ticket);
    if (!done) {
        return std::nullopt;
    }
    // What the worker prepared is taken while the unit is added; the rest (loaded meanwhile) is dropped.
    m_textures->setAssets(&done->assets);
    m_m2s->setAssets(&done->assets);
    const core::ScopeExit lent([this] {
        m_textures->setAssets(nullptr);
        m_m2s->setAssets(nullptr);
    });
    return addUnit(done->look);
}

void World::cancelUnit(std::uint32_t ticket) { m_unitLoader->cancel(ticket); }

bool World::modelReady(const std::string& model) {
    return m_m2s->hasModel(model) || m_modelLoader->ready(core::toLowerAscii(formats::m2Path(model)));
}

std::uint32_t World::addModel(const std::string& model) { return addModel(model, {}); }

std::uint32_t World::addModel(const std::string& model, std::span<const ReplacedTexture> textures) {
    gx::Uploader uploader(m_device);
    auto appearance = std::make_shared<ModelAppearance>();
    for (const auto& texture : textures) {
        appearance->held.push_back(m_textures->acquire(texture.path, uploader));
        appearance->textures.at(std::to_underlying(texture.type)) = appearance->held.back().slot();
    }
    const auto id = m_m2s->addUnit(model, std::move(appearance), uploader);
    uploader.flush();
    return id;
}

std::uint32_t World::attachModel(std::uint32_t parent, std::uint32_t attachmentId, const std::string& model) {
    gx::Uploader uploader(m_device);
    const auto id = m_m2s->attachUnit(parent, attachmentId, model, std::make_shared<ModelAppearance>(), uploader);
    uploader.flush();
    return id;
}

std::uint32_t World::addMovableWmo(std::string_view path, const glm::dvec3& position, const glm::quat& rotation) {
    if (!m_wmos || !m_m2s) {
        return 0;
    }
    gx::Uploader uploader(m_device);
    const Placement placement{.position = position, .rotation = glm::mat3_cast(rotation)};
    // Ids from the top half, skipping any an ADT placement (MODF uniqueId) already holds.
    std::optional<WmoRenderer::Placed> placed;
    std::uint32_t id = 0;
    for (int tries = 0; tries < 16 && !placed; ++tries) {
        id = m_nextMovableWmoId++;
        if (m_nextMovableWmoId == 0) {
            m_nextMovableWmoId = kFirstMovableWmoId;
        }
        placed = m_wmos->addMovable(id, std::string(path), placement, uploader);
        if (!placed && !m_wmos->isPlaced(id)) {
            break; // the model failed to load
        }
    }
    if (!placed) {
        log::warn("transport WMO {}: not loaded", path);
        return 0;
    }
    if (placed->skippedLiquids != 0) {
        log::warn("transport WMO {}: {} liquids not drawn", path, placed->skippedLiquids);
    }
    if (!placed->doodads.empty()) {
        for (auto& d : placed->doodads) {
            d.mapLight = entityLightAt(doodadLinkStart(d.position), 1760.0);
        }
        m_m2s->addInstances(placed->doodads, uploader);
    }
    uploader.flush();
    return id;
}

void World::setMovableWmoTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation) {
    if (!m_wmos) {
        return;
    }
    const Placement placement{.position = position, .rotation = glm::mat3_cast(rotation)};
    m_wmos->setPlacement(id, placement);
    m_m2s->setOwnerPlacement(wmoDoodadOwner(id), placement);
}

std::optional<bool> World::insideMovableWmo(std::uint32_t id, const glm::vec3& local) {
    return m_wmos->insideConvexVolume(id, local);
}

void World::removeMovableWmo(std::uint32_t id) {
    if (m_wmos) {
        m_wmos->remove(id);
    }
    if (m_m2s) {
        m_m2s->remove(wmoDoodadOwner(id));
    }
    if (m_liquids) {
        m_liquids->removeWmo(id);
    }
}

void World::setUnitTransform(std::uint32_t id, const glm::dvec3& position, float orientation, float scale) {
    m_m2s->setUnitTransform(id, position, orientation, scale);
}

void World::setUnitTransform(std::uint32_t id, const glm::dvec3& position, const glm::quat& rotation, float scale) {
    m_m2s->setUnitTransform(id, position, rotation, scale);
}

void World::removeUnit(std::uint32_t id) {
    m_m2s->removeUnit(id);
    m_entityLinks.erase(id);
    m_unitShapes.erase(id);
    m_lookAttachments.erase(id);
}
bool World::setUnitVehicleSeat(std::uint32_t vehicle, std::uint32_t passenger, const VehicleSeatPose& seat) {
    return m_m2s->attachExistingUnit(vehicle, passenger, seat);
}
void World::clearUnitVehicleSeat(std::uint32_t passenger) { m_m2s->detachUnit(passenger); }
bool World::setUnitRider(std::uint32_t mount, std::uint32_t rider, float scale) {
    return m_m2s->attachRider(mount, rider, scale);
}

void World::linkMapEntity(std::uint32_t id) {
    const auto bounds = m_m2s->unitBounds(id);
    if (!bounds) {
        return;
    }
    // orig: 0x007C2E70: the ray starts at kSkyShapeB (4) above the entity, or 0.1 (kParticleSubstepSeconds) above
    // its box (+0x5C), whichever is lower, and ends 1000 yards (0x009EA080) below it.
    double top = bounds->position.z;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 local((corner & 1) != 0 ? bounds->max.x : bounds->min.x,
                              (corner & 2) != 0 ? bounds->max.y : bounds->min.y,
                              (corner & 4) != 0 ? bounds->max.z : bounds->min.z);
        top = std::max(top, bounds->position.z + static_cast<double>((bounds->axes * local).z));
    }
    constexpr double kAbove = 4.0;
    constexpr double kAboveBox = 0.1;
    constexpr double kDepth = 1000.0;
    const glm::dvec3 start(bounds->position.x, bounds->position.y,
                           std::min(bounds->position.z + kAbove, top + kAboveBox));
    const auto terrain = terrainHeight(start.x, start.y);
    const std::uint64_t revision = m_wmos->revision();
    const auto wmo = m_wmos->entityLink(start);
    const std::optional<MapEntityLink> link =
        wmo ? std::optional<MapEntityLink>{MapEntityLink{.wmo = wmo->wmo, .group = wmo->group}} : std::nullopt;
    m_m2s->setUnitMapEntityLink(id, link);
    if (const auto it = m_entityLinks.find(id);
        it != m_entityLinks.end() && it->second.revision == revision && it->second.start == start) {
        it->second.link = link;
        return;
    }
    m_entityLinks[id] = EntityLink{.start = start, .revision = revision, .link = link};
    const std::optional<ModelLight> light = entityLightAt(start, kDepth);
    const double linkZ = wmo ? wmo->z : 0.0;
    const std::uint32_t linkColor = wmo ? wmo->color.bgra : 0;
    log::debug("world: unit {} at ({:.1f}, {:.1f}, {:.1f}) links to {}", id, start.x, start.y, start.z,
               light
                   ? std::format("an interior WMO group at z {:.2f}: colour {:08X}, ambient ({:.3f}, {:.3f}, {:.3f}), "
                                 "direct ({:.3f}, {:.3f}, {:.3f})",
                                 linkZ, linkColor, light->ambient.r, light->ambient.g, light->ambient.b,
                                 light->direct.r, light->direct.g, light->direct.b)
                   : std::format("the outside (WMO {}, terrain {})",
                                 wmo ? std::format("z {:.2f}{}", wmo->z, wmo->indoors ? " indoors" : "") : "none",
                                 terrain ? std::format("{:.2f}", *terrain) : "none"));
    m_m2s->setUnitMapLight(id, light);
}

std::optional<ModelLight> World::entityLightAt(const glm::dvec3& start, double depth) const {
    const auto wmo = m_wmos->entityLink(start);
    // orig: 0x007C28F0: the terrain wins when it is met first (higher) along the ray.
    const auto terrain = terrainHeight(start.x, start.y);
    if (!wmo || !wmo->indoors || wmo->z < start.z - depth || (terrain && *terrain <= start.z && wmo->z < *terrain)) {
        return std::nullopt;
    }
    const ModelLight outdoor{
        .towards = m_drawnLight.lightDirection,
        .direct = m_drawnLight.color(LightColor::Direct),
        .ambient = m_drawnLight.color(LightColor::Ambient),
    };
    // orig: CMapEntity_LinkColor 0x007C1C40 (doodads) / 0x007A0D60 (objects): split the group's colour,
    // then CMapEntity_Light 0x007C1150 / CMapObjectEntity_Light 0x007C1730 lights the model with it.
    return interiorEntityLight(wmo->color, outdoor);
}

bool World::setUnitAnimation(std::uint32_t id, std::uint16_t animationId, bool loop, float rate) {
    return m_m2s->setUnitAnimation(id, animationId, loop, rate);
}

void World::setUnitSplit(std::uint32_t id, const SplitUnit& split, std::optional<std::uint16_t> kitAnimation) {
    m_m2s->setUnitSplit(id, split, kitAnimation);
}
void World::playUnitMountedUpper(std::uint32_t id, std::uint16_t animationId, bool loop) {
    m_m2s->playUnitMountedUpper(id, animationId, loop);
}
void World::stopUnitLayer(std::uint32_t id, std::uint32_t keyBone, std::uint16_t animation) {
    m_m2s->stopUnitLayer(id, keyBone, animation);
}
std::uint32_t World::unitAnimationDuration(std::uint32_t id) const { return m_m2s->unitAnimationDuration(id); }
std::uint32_t World::unitAnimationDurationOf(std::uint32_t id, std::uint16_t animationId) const {
    return m_m2s->unitAnimationDurationOf(id, animationId);
}

bool World::playUnitAnimation(std::uint32_t id, std::uint16_t animationId, bool loop) {
    return m_m2s->playUnitAnimation(id, animationId, loop);
}

void World::setUnitAnimationTier(std::uint32_t id, std::uint8_t tier) { m_m2s->setUnitAnimationTier(id, tier); }

std::optional<std::uint32_t> World::playUnitUpperAnimation(std::uint32_t id, std::uint16_t animationId) {
    return m_m2s->playUnitUpperAnimation(id, animationId);
}

bool World::indoorMinimap(const glm::dvec3& player, float radius, bool wholeWmo,
                          std::vector<WmoMinimapTile>& out) const {
    return m_wmos->indoorMinimap(player, radius, wholeWmo, out);
}

std::optional<WmoAreaLink> World::wmoAreaLink(const glm::dvec3& player) const { return m_wmos->areaLink(player); }

std::optional<std::pair<std::uint32_t, std::uint32_t>> World::zoneKey(const glm::dvec3& player) const {
    return m_wmos->zoneKey(player);
}

bool World::unitAnimationFinished(std::uint32_t id) const { return m_m2s->unitAnimationFinished(id); }
std::uint32_t World::unitAnimationBehavior(std::uint32_t id) const { return m_m2s->unitAnimationBehavior(id); }
World::UnitAnimationStart World::unitAnimationStart(std::uint32_t id) const { return m_m2s->unitAnimationStart(id); }

bool World::unitHasAnimation(std::uint32_t id, std::uint16_t animationId) const {
    return m_m2s->unitHasAnimation(id, animationId);
}

void World::setUnitGhost(std::uint32_t id, bool ghost) { m_m2s->setUnitGhost(id, ghost); }
bool World::unitHasKeyBone(std::uint32_t id, std::uint32_t keyBone) const { return m_m2s->unitHasKeyBone(id, keyBone); }
std::optional<float> World::unitSequenceTop(std::uint32_t id, std::uint16_t animationId) const {
    return m_m2s->unitSequenceTop(id, animationId);
}
std::optional<glm::vec3> World::unitAttachmentBind(std::uint32_t id, std::uint32_t attachmentId) const {
    return m_m2s->unitAttachmentBind(id, attachmentId);
}
void World::setUnitKeyBoneTwist(std::uint32_t id, float spine, float head, float spinePitch) {
    m_m2s->setUnitKeyBoneTwist(id, spine, head, spinePitch);
}

std::optional<std::uint16_t> World::unitReadyAnimation(std::uint32_t id, const Equipment* equipment) const {
    return m_m2s->unitReadyAnimation(id, equipment);
}
std::pair<std::uint16_t, std::uint16_t> World::unitSwingAnimations(std::uint32_t id, const Equipment* equipment) const {
    return m_m2s->unitSwingAnimations(id, equipment);
}

std::optional<UnitBounds> World::unitBounds(std::uint32_t id) const { return m_m2s->unitBounds(id); }

void World::setUnitOwnLight(std::uint32_t id, std::optional<std::size_t> slot) { m_m2s->setUnitOwnLight(id, slot); }
void World::setUnitTint(std::uint32_t id, const glm::vec4& tint) { m_m2s->setUnitTint(id, tint); }
void World::setScenePointLights(std::span<const GxPointLight> lights) {
    m_scenePointLights.assign(lights.begin(), lights.end());
}
std::optional<LightState> World::lightParams(std::uint32_t paramsId, float dayTime) const {
    return m_lights ? m_lights->params(paramsId, dayTime) : std::nullopt;
}

std::optional<glm::dvec3> World::unitNamePoint(std::uint32_t id) const { return m_m2s->unitNamePoint(id); }
void World::setUnitNameAttachment(std::uint32_t id, std::uint32_t attachmentId) {
    m_m2s->setUnitNameAttachment(id, attachmentId);
}
std::optional<glm::dvec3> World::unitAttachmentPoint(std::uint32_t id, std::uint32_t attachmentId) const {
    return m_m2s->unitAttachmentPoint(id, attachmentId);
}
std::optional<glm::dvec3> World::unitPoint(std::uint32_t id, const UnitPoint& point) const {
    return m_m2s->unitPoint(id, point);
}
std::span<const FiredUnitEvent> World::firedUnitEvents() const { return m_m2s->firedUnitEvents(); }
std::span<const UnitLayerEnd> World::endedUnitLayers() const { return m_m2s->endedUnitLayers(); }
std::optional<std::uint32_t> World::playUnitLayerAnimation(std::uint32_t id, std::uint32_t keyBone,
                                                           std::uint16_t animationId) {
    return m_m2s->playUnitLayerAnimation(id, keyBone, animationId);
}
std::optional<std::uint16_t> World::unitKeyBoneAnimation(std::uint32_t id, std::uint32_t keyBone) const {
    return m_m2s->unitKeyBoneAnimation(id, keyBone);
}
void World::freezeUnitAnimation(std::uint32_t id, bool on, std::optional<double> atMs) {
    m_m2s->freezeUnitAnimation(id, on, atMs);
}
std::optional<glm::mat4> World::unitAimMatrix(std::uint32_t id, float facing, glm::vec3 up) const {
    return m_m2s->unitAimMatrix(id, facing, up);
}
std::optional<glm::dvec3> World::unitAimEventPoint(std::uint32_t id, float facing, glm::vec3 up) const {
    return m_m2s->unitAimEventPoint(id, facing, up);
}
void World::setTrackedUnit(std::uint32_t id) {
    m_trackedUnit = id;
    m_m2s->setTrackedUnit(id);
}
std::optional<glm::dvec3> World::unitCollisionCentre(std::uint32_t id) const { return m_m2s->unitCollisionCentre(id); }
std::optional<std::pair<float, float>> World::unitCollisionExtents(std::uint32_t id) const {
    const auto it = m_unitShapes.find(id);
    if (it == m_unitShapes.end()) {
        return std::nullopt;
    }
    return std::pair{it->second.radius, it->second.height};
}

std::optional<double> World::terrainHeight(double x, double y) const { return m_ground.height(x, y); }

std::optional<glm::vec3> World::groundUpNormal(const glm::dvec3& feet, float radius, float height) const {
    std::vector<CollisionTriangle> triangles;
    if (!collisionTriangles(feet, {-radius, -radius, 0.0f}, {radius, radius, height}, triangles)) {
        return std::nullopt;
    }
    return clippedGroundNormal(triangles, radius, height);
}

std::optional<double> World::groundHeight(const glm::dvec3& position, double stepUp) const {
    const double top = position.z + stepUp;
    std::optional<double> best;
    if (const auto h = terrainHeight(position.x, position.y); h && *h <= top) {
        best = h;
    }
    for (const auto floor :
         {m_wmos->floorBelow({position.x, position.y, top}), m_m2s->floorBelow({position.x, position.y, top})}) {
        if (floor && (!best || *floor > *best)) {
            best = floor;
        }
    }
    return best;
}

std::optional<glm::dvec3> World::rayHit(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance) const {
    const glm::vec3 end = direction * maxDistance;
    std::vector<CollisionTriangle> triangles;
    collisionTriangles(origin, glm::min(end, glm::vec3(0.0f)) - 1.0f, glm::max(end, glm::vec3(0.0f)) + 1.0f, triangles);
    const auto hit = sweep(ConvexShape::ray(), glm::vec3(0.0f), direction, maxDistance, triangles);
    log::debug("world: ray from ({:.1f}, {:.1f}, {:.1f}) dir ({:.2f}, {:.2f}, {:.2f}): {} triangles, {}", origin.x,
               origin.y, origin.z, direction.x, direction.y, direction.z, triangles.size(),
               hit ? std::format("hit at {:.1f}", hit->distance) : std::string("no hit"));
    if (!hit.has_value()) {
        return std::nullopt;
    }
    return origin + glm::dvec3(direction * hit->distance);
}

bool World::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                               std::vector<CollisionTriangle>& out, CollisionUse use) const {
    m_ground.collisionTriangles(origin, lo, hi, out);
    m_wmos->collisionTriangles(origin, lo, hi, out, use);
    m_m2s->collisionTriangles(origin, lo, hi, out);
    return m_ground.hasTileAt(origin.x, origin.y);
}

void World::update(const glm::dvec3& position) {
    if (!m_streamer) {
        return;
    }
    // Drop tiles well out of range (the margin keeps a tile on a boundary from flickering in and out).
    constexpr double kUnloadMargin = 200.0;
    std::vector<int> drop;
    for (const auto& [key, tileState] : m_tiles) {
        const auto tile = formats::TileCoord::fromKey(key);
        if (!wanted(tile, position, m_streamDistance + kUnloadMargin)) {
            drop.push_back(key);
        }
    }
    for (const int key : drop) {
        removeTile(key); // GPU data is retired, not freed: frames in flight may use it
    }

    // Request what's missing, nearest first.
    const auto centre = formats::TileCoord::at(static_cast<float>(position.x), static_cast<float>(position.y));
    const int reach = static_cast<int>(m_streamDistance / formats::kTileSize) + 1;
    std::vector<formats::TileCoord> missing;
    for (int ty = centre.ty - reach; ty <= centre.ty + reach; ++ty) {
        for (int tx = centre.tx - reach; tx <= centre.tx + reach; ++tx) {
            if (!m_tiles.contains(tileKey(tx, ty)) && !m_streamer->pending().contains(tileKey(tx, ty)) &&
                wanted({.tx = tx, .ty = ty}, position, m_streamDistance)) {
                missing.emplace_back(tx, ty);
            }
        }
    }
    // Nearest to the centre first, so the tile under the camera arrives before its neighbours.
    std::ranges::sort(missing, {}, [&](const formats::TileCoord& t) {
        return std::abs(t.tx - centre.tx) + std::abs(t.ty - centre.ty);
    });
    for (const auto& [tx, ty] : missing) {
        m_streamer->pending().insert(tileKey(tx, ty));
        m_streamer->request(tx, ty);
    }

    // Integrate at most one parsed tile per frame; it uploads its GPU data synchronously.
    if (auto r = m_streamer->poll()) {
        const int key = tileKey(r->tx, r->ty);
        m_streamer->pending().erase(key);
        if (!r->adt) {
            log::warn("world: {}", r->adt.error());
        } else if (!m_tiles.contains(key) &&
                   wanted({.tx = r->tx, .ty = r->ty}, position, m_streamDistance + kUnloadMargin)) {
            const auto t0 = std::chrono::steady_clock::now();
            addTile(r->tx, r->ty, *r->adt, r->assets, r->terrain ? &*r->terrain : nullptr, &r->details);
            log::debug("world: streamed in tile {}_{} in {:.1f} ms ({} tiles)", r->tx, r->ty,
                       std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                       m_tiles.size());
        }
    }
}

void World::addTile(int tx, int ty, formats::AdtFile& adt, TileAssets& assets, TerrainMesh* terrain,
                    std::vector<DetailChunk>* details) {
    // What the streaming thread prepared is taken while the tile is added; what is left over (a model a
    // neighbouring tile placed first) is dropped with the tile's Result.
    m_textures->setAssets(&assets);
    m_wmos->setAssets(&assets);
    m_m2s->setAssets(&assets);
    const core::ScopeExit lent([this] {
        m_textures->setAssets(nullptr);
        m_wmos->setAssets(nullptr);
        m_m2s->setAssets(nullptr);
    });
    // Where a tile add's main-thread time goes: terrain, WMOs, M2s, ground clutter, liquids, the upload wait.
    std::array<double, 6> ms{};
    auto t0 = std::chrono::steady_clock::now();
    const auto lap = [&](std::size_t i) {
        const auto now = std::chrono::steady_clock::now();
        ms[i] += std::chrono::duration<double, std::milli>(now - t0).count();
        t0 = now;
    };
    gx::Uploader uploader(m_device);
    if (auto r = m_terrain->addTile(adt, tx, ty, uploader, terrain); !r) {
        log::warn("world: tile {}_{}: {}", tx, ty, r.error());
        return;
    }
    TileState tile;
    m_ground.addTile(tx, ty, adt);
    for (const auto& p : adt.wmos) {
        if (std::ranges::find(tile.wmoIds, p.uniqueId) == tile.wmoIds.end()) {
            tile.wmoIds.push_back(p.uniqueId);
        }
    }
    for (const auto& p : adt.doodads) {
        if (std::ranges::find(tile.m2Ids, p.uniqueId) == tile.m2Ids.end()) {
            tile.m2Ids.push_back(p.uniqueId);
        }
    }
    for (const auto id : tile.wmoIds) {
        ++m_wmoRefs[id];
    }
    for (const auto id : tile.m2Ids) {
        ++m_m2Refs[id];
    }

    lap(0);
    // The renderers skip placements that are already there (listed by a neighbouring tile).
    auto wmos = m_wmos->addPlacements(adt.wmos, uploader);
    lap(1);
    // WMO doodads are map entities too (vtable 0x00A40318): each links its own ray from its position +1.5 and
    // takes the interior group's light below it (0x007C1C40/0x007C1150), not the tile's zone light. ADT doodads
    // stay with the scene light.
    std::size_t linked = 0;
    for (auto& d : wmos.doodads) {
        d.mapLight = entityLightAt(doodadLinkStart(d.position), 1760.0);
        linked += d.mapLight.has_value() ? 1U : 0U;
    }
    log::debug("world: tile {}_{}: {} of {} WMO doodads linked to an interior group", tx, ty, linked,
               wmos.doodads.size());
    m_m2s->addInstances(wmos.doodads, uploader);
    m_m2s->addPlacements(adt.doodads, uploader);
    lap(2);
    if (m_details) {
        m_details->addTile(adt, tx, ty, uploader, details);
    }
    lap(3);
    // The liquid grid answers "how deep is it here" every frame for swimming, so it is filled with the
    // same values the renderer draws from (the renderer's own copy lives on the GPU).
    // LiquidType.dbc tells the water-walking query (0x10000) which instances are solid ground; the other
    // liquid queries do not need the flag, but keeping the same table here avoids a second lookup later.
    const auto* liquidTypes = m_liquids ? &m_liquids->types() : nullptr;
    m_liquidGrid.addTile(tx, ty, adt, liquidTypes);
    for (const auto& l : wmos.liquids) {
        m_liquidGrid.addWmoLiquid(*l.liquid, l.type, l.placement.position, l.placement.rotation, l.uniqueId,
                                  liquidTypes);
    }
    if (m_liquids) {
        m_liquids->addTile(adt, tx, ty, uploader);
        for (const auto& l : wmos.liquids) {
            m_liquids->addWmoLiquid(*l.liquid, l.type,
                                    {
                                        .position = l.placement.position,
                                        .rotation = l.placement.rotation,
                                        .owner = l.uniqueId,
                                        .group = l.group,
                                        .clips = l.clips,
                                        .groupFlags = l.groupFlags,
                                        .materialColor = l.materialColor,
                                    },
                                    uploader);
        }
    }
    lap(4);
    uploader.flush();
    lap(5);
    log::debug("world: tile {}_{} ms: terrain {:.1f} wmo {:.1f} m2 {:.1f} detail {:.1f} liquid {:.1f} upload {:.1f}",
               tx, ty, ms[0], ms[1], ms[2], ms[3], ms[4], ms[5]);
    m_tiles.emplace(tileKey(tx, ty), std::move(tile));
}

// The caller makes sure the GPU is no longer using the tile's resources.
void World::removeTile(int key) {
    const auto it = m_tiles.find(key);
    if (it == m_tiles.end()) {
        return;
    }
    const auto tile = formats::TileCoord::fromKey(key);
    m_terrain->removeTile(tile.tx, tile.ty);
    if (m_details) {
        m_details->removeTile(tile.tx, tile.ty);
    }
    m_liquidGrid.removeTile(tile.tx, tile.ty);
    m_ground.removeTile(tile.tx, tile.ty);
    if (m_liquids) {
        m_liquids->removeTile(tile.tx, tile.ty);
    }
    // A placement goes when the last tile listing it does.
    for (const auto id : it->second.wmoIds) {
        if (--m_wmoRefs[id] > 0) {
            continue;
        }
        m_wmoRefs.erase(id);
        m_wmos->remove(id);
        m_m2s->remove(wmoDoodadOwner(id));
        m_liquidGrid.removeWmo(id);
        if (m_liquids) {
            m_liquids->removeWmo(id);
        }
    }
    for (const auto id : it->second.m2Ids) {
        if (--m_m2Refs[id] > 0) {
            continue;
        }
        m_m2Refs.erase(id);
        m_m2s->remove(id);
    }
    m_tiles.erase(it);
}

void World::setGroundEffects(std::uint32_t density, float distance) {
    if (!m_details) {
        return;
    }
    m_details->setDensity(density);
    m_details->setDistance(distance);
}

void World::setSpecular(bool enabled) {
    m_specular = enabled;
    m_terrain->setSpecular(enabled);
}

namespace {

// An overriding fog replaces the outdoor one: its colour, its end (clipped to the far plane) and its start scalar
// (orig: DayNight_UpdateFog @ 0x007F16F0 with *0x00D38AD0 set). Its fourth value (*0x00D38B98, 0x007ECD00) has no
// counterpart in our fog.
void applyFogOverride(LightState& light, const std::optional<FogOverride>& fog, float farPlane) {
    if (!fog) {
        return;
    }
    light.colors[std::to_underlying(LightColor::Fog)] = fog->color;
    light.fogEnd = std::min(fog->end, farPlane);
    light.fogStart = light.fogEnd * fog->startScalar;
}

} // namespace

LightState World::frameLight(const Camera& camera) const {
    if (m_sceneLight) {
        return *m_sceneLight;
    }
    if (m_lights) {
        auto light = m_lights->evaluate(m_mapId, camera.position, m_timeOfDay, m_lightParamsSlot, m_weatherIntensity,
                                        m_dayCount);
        if (m_lightOverride && m_lightOverride->second != 0) {
            // CImVector_Fade: each channel += (to - it) * weight >> 8, on bytes.
            const auto fade = [&](LightColor c) {
                auto& v = light.colors.at(static_cast<std::size_t>(c));
                const glm::vec3 from = glm::round(glm::clamp(v, 0.0f, 1.0f) * 255.0f);
                const glm::vec3 to = glm::round(glm::clamp(m_lightOverride->first, 0.0f, 1.0f) * 255.0f);
                v = (from + glm::floor((to - from) * static_cast<float>(m_lightOverride->second) / 256.0f)) / 255.0f;
            };
            for (const auto c : {LightColor::Fog, LightColor::Ambient, LightColor::Direct, LightColor::Sun}) {
                fade(c);
            }
        }
        return light;
    }
    LightState light;
    light.colors.fill(glm::vec3(0.6f)); // fallback: neutral daylight
    const auto bodies = skyBodies(m_timeOfDay, m_dayCount);
    light.sunDirection = bodies.sun;
    light.moonDirection = bodies.moon;
    light.moon2Direction = bodies.moon2;
    light.sunSize = bodies.sunSize;
    light.moonSize = bodies.moonSize;
    light.moon2Size = bodies.moon2Size;
    light.lightDirection = lightDirection(m_timeOfDay);
    return light;
}

void World::draw(const gx::FrameContext& frame, const Camera& viewCamera) {
    // What nobody has used for the grace period goes: models first, so their textures go idle too.
    m_wmos->collect();
    m_m2s->collect();
    m_textures->collect();
    Camera camera = viewCamera;
    LightState light = frameLight(camera);
    // Which WMO groups the camera is in and sees through their portals; outdoors only when a way out is in view
    // (docs/formats/wmo.md#portals). The ray down from the eye stops at the terrain (0x00795D40: 1760 yards).
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);
    const glm::mat4 viewProj = camera.viewProjection(aspect);
    camera.frustum = Frustum::fromViewProjection(viewProj);
    constexpr float kCameraRay = 1760.0f; // 0x00A3E6E8
    const auto ground = terrainHeight(camera.position.x, camera.position.y);
    const float maxDrop = ground && *ground <= camera.position.z
                              ? std::min(kCameraRay, static_cast<float>(camera.position.z - *ground))
                              : kCameraRay;
    const auto location = m_wmos->cull(camera, viewProj, maxDrop);
    // Inside a WMO with no way out in view the original draws no terrain, sky or outdoor doodads.
    const bool outdoor = !location.interior || location.outdoorVisible;
    if (outdoor != m_outdoor) {
        log::debug("world: camera {} at ({:.1f}, {:.1f}, {:.1f})",
                   outdoor ? "sees outdoors" : "is indoors, outdoors hidden", camera.position.x, camera.position.y,
                   camera.position.z);
        m_outdoor = outdoor;
    }
    updateSkybox(camera, light, outdoor);
    // Prepare before the light uniforms: an M2's own lights reach the scene's light manager when it is prepared
    // (CM2Scene_Prepare 0x00821A20 -> FUN_00828A00/FUN_00831AF0), at this frame's animation time and pose.
    const WmoDoodadFilter wmoDoodads = [this](std::uint64_t owner, std::uint32_t modd) {
        return m_wmos->doodadVisible(static_cast<std::uint32_t>(owner), modd);
    };
    // orig: CWorldScene_CullMapObjGroups -> CWorldScene_CullGroupEntities @ 0x00799B70: a loaded game object is
    // drawn only when its sphere reaches a portal rectangle of its linked group.
    const MapEntityFilter mapEntities = [this, &viewProj, &camera](const MapEntityLink& link, const glm::dvec3& centre,
                                                                   double radius) {
        return m_wmos->mapEntityVisible(link, viewProj, camera.position, centre, radius);
    };
    m_m2s->prepare(frame, camera, outdoor, &wmoDoodads, &mapEntities);
    m_worldPointLights.clear();
    m_m2s->collectPointLights(m_worldPointLights);
    m_lightCandidates.clear();
    m_lightCandidates.insert(m_lightCandidates.end(), m_scenePointLights.begin(), m_scenePointLights.end());
    m_lightCandidates.insert(m_lightCandidates.end(), m_worldPointLights.begin(), m_worldPointLights.end());
    applyFogOverride(light, m_fogOverride, camera.farPlane);
    // Inside a WMO with fogs of its own, they take over from the outdoor fog by how far in we are
    // (orig: 0x007F16F0 lerps the day/night fog toward 0x007A1150's; docs/formats/wmo.md#fog).
    if (const auto wmoFog = m_wmos->fogAt(camera.position)) {
        const float w = wmoFog->weight;
        auto& fog = light.colors[std::to_underlying(LightColor::Fog)];
        fog = glm::mix(fog, wmoFog->color, w);
        light.fogStart = std::lerp(light.fogStart, wmoFog->end * wmoFog->startScalar, w);
        light.fogEnd = std::lerp(light.fogEnd, wmoFog->end, w);
        if (w != m_lastWmoFogWeight) {
            log::debug("world: WMO fog ({:.2f}, {:.2f}, {:.2f}) end {:.0f}, weight {:.2f}", wmoFog->color.r,
                       wmoFog->color.g, wmoFog->color.b, wmoFog->end, w);
            m_lastWmoFogWeight = w;
        }
    }
    SceneUniformData u{};
    u.viewProj = viewProj;
    u.invViewProj = glm::inverse(u.viewProj);
    m_drawnLight = light;
    u.sunDirection = glm::vec4(light.sunDirection, 0);
    u.lightDirection = glm::vec4(light.lightDirection, 0);
    if (frame.glow != nullptr) {
        frame.glow->glow.glow = light.glow;
    }
    u.directColor = glm::vec4(light.color(LightColor::Direct), 0);
    u.ambientColor = glm::vec4(light.color(LightColor::Ambient), 0);
    u.fogColor = glm::vec4(light.color(LightColor::Fog), 0);
    u.fogRange = glm::vec4(light.fogStart, light.fogEnd, 0, 0);
    for (int i = 0; i < 5; ++i) {
        u.sky[i] = glm::vec4(light.colors[std::to_underlying(LightColor::SkyTop) + static_cast<std::size_t>(i)], 0);
    }
    u.sunColor = glm::vec4(light.color(LightColor::Sun), 0);
    u.sunHaloColor = glm::vec4(light.color(LightColor::SunHalo), 0);
    // Terrain specular: the client's c27 is the Sun band with a hardcoded exponent (T-0106). Zeroed
    // when the specular CVar is off, like the client's non-specular path, which adds no term at all.
    u.specular = m_specular ? glm::vec4(light.color(LightColor::Sun), kTerrainSpecularExponent) : glm::vec4(0.0f);
    for (std::size_t slot = 0; slot < kUnitLightSlots; ++slot) {
        const ModelLight unitLight = m_unitLights.at(slot).value_or(ModelLight{
            .towards = light.lightDirection,
            .direct = light.color(LightColor::Direct),
            .ambient = light.color(LightColor::Ambient),
        });
        u.unitLightDirection.at(slot) = glm::vec4(unitLight.towards, 0);
        u.unitDirectColor.at(slot) = glm::vec4(unitLight.direct, 0);
        u.unitAmbientColor.at(slot) = glm::vec4(unitLight.ambient, 0);
    }
    const NearestPointLights nearest = nearestPointLights(m_lightCandidates, glm::vec3(camera.position));
    u.pointLightCount.x = static_cast<int>(nearest.count);
    for (std::size_t i = 0; i < nearest.count; ++i) {
        const GxPointLight& point = nearest.lights[i];
        u.pointLightPosition.at(i) = glm::vec4(point.position - glm::vec3(camera.position), 0);
        u.pointLightColor.at(i) = glm::vec4(point.color, 0);
    }
    // Whatever an interior WMO doesn't cover shows the fog colour, not the sky.
    if (!outdoor) {
        for (auto& sky : u.sky) {
            sky = u.fogColor;
        }
        u.sunColor = u.fogColor;
        u.sunHaloColor = glm::vec4(0.0f);
    }
    m_uniforms->update(frame.frameSlot, u);

    drawScene(frame, camera, light, outdoor);
}

// orig: DayNight_UpdateLight 0x007F3230 loads the main skybox model with FUN_007F30C0 @ 0x007F30C0 and
// Sky_DrawSkyboxes 0x007F09B0 draws it at the camera. The other three slots, the flags and the 0.99 threshold
// are not rendered by this case (T-0110). An uploader is only used on the frame the row changes.
void World::updateSkybox(const Camera& camera, const LightState& light, bool outdoor) {
    gx::Uploader uploader(m_device);
    const auto def =
        outdoor && m_lights && light.skyboxes[0].id != 0 ? m_lights->skybox(light.skyboxes[0].id) : std::nullopt;
    const std::string path = def ? formats::m2Path(def->model) : std::string{};
    m_m2s->setSkybox(path, uploader);
    uploader.flush();
    m_m2s->setSkyboxFrame(def ? light.skyboxes[0].opacity : 0.0f, camera.position);
}

// draw's passes once the frame's uniforms are up: sky, terrain, opaque WMOs and models, the ground circle, details,
// liquids, then the transparent WMO and model geometry and the circle on the liquids.
void World::drawScene(const gx::FrameContext& frame, const Camera& camera, const LightState& light, bool outdoor) {
    if (m_skyVisible) {
        m_sky->draw(frame, light);
    }
    // The M2 skybox is a background around the camera: after the gradient sky, before all world geometry
    // (orig: Sky_DrawSkyboxes 0x007F09B0, T-0110).
    m_m2s->drawSkybox(frame, camera);
    if (outdoor) {
        m_terrain->draw(frame, camera);
    }
    m_wmos->draw(frame, camera, false);
    m_m2s->draw(frame, camera, false);
    // The ground circle: on the terrain and the WMOs right after the opaque models, on the water after the
    // transparent ones (orig: 0x004F8A40 after CM2Scene_Draw passes 0 and 2, both while 0x004F66C0's state is below 2).
    if (m_spellShadow) {
        prepareGroundCircle(frame, camera.position);
        m_spellShadow->draw(frame, ShadowPass::Solid);
    }
    if (m_details && outdoor) {
        m_details->draw(frame, camera);
    }
    const LiquidRenderer::WmoGroupFilter wmoGroups = [this](std::uint32_t owner, std::uint32_t group) {
        return m_wmos->groupVisible(owner, group);
    };
    if (m_liquids) {
        m_liquids->draw(frame, camera, light, static_cast<std::uint64_t>(frame.time * 1000.0), outdoor, &wmoGroups);
    }
    m_wmos->draw(frame, camera, true); // transparent geometry after everything opaque
    m_m2s->draw(frame, camera, true);
    if (m_spellShadow) {
        m_spellShadow->draw(frame, ShadowPass::Liquid);
    }
}

void World::prepareGroundCircle(const gx::FrameContext& frame, const glm::dvec3& cameraPosition) {
    m_circleSolid.clear();
    m_circleLiquid.clear();
    if (m_groundCircle) {
        // orig: 0x007E35F0 asks the world for the box's triangles with the caller's query flags: 0x200122 is the
        // terrain (0x100) and the WMO faces (0x20), 0x20000 the liquids (0x007A6830 for the chunks' MH2O, 0x007C94B0
        // for the WMO groups' MLIQ). Its mode & 1 also asks for up to 10 M2s (0x007A2AA0): map entities linked to WMO
        // groups whose model was loaded when placed (def flag 0x80), not WMO doodads; the original took none in every
        // live check (docs/re/spell-rules.md "M2s under the circle"), so no models are drawn here.
        const auto& centre = m_groundCircle->centre;
        const auto [lo, hi] = SpellShadowRenderer::box(m_groundCircle->radius);
        m_ground.collisionTriangles(centre, lo, hi, m_circleSolid);
        m_wmos->collisionTriangles(centre, lo, hi, m_circleSolid, CollisionUse::Projector);
        m_liquidGrid.triangles(centre, lo, hi, m_circleLiquid);
        m_liquidGrid.wmoTriangles(centre, lo, hi, m_circleLiquid);
    }
    m_spellShadow->prepare(frame, cameraPosition, m_groundCircle, m_circleSolid, m_circleLiquid);
}

} // namespace ow::world
