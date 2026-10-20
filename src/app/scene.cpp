#include "scene.hpp"

#include "ow/core/log.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/world/character.hpp"
#include "ow/world/world.hpp"

#include <algorithm>
#include <filesystem>
#include <format>

namespace ow::app {

Scene::Scene(gx::Renderer& renderer, const vfs::FileSystem& fs, const db::Database& db, const Options& options)
    : m_renderer(renderer), m_fs(fs), m_db(db), m_options(options) {}

Scene::~Scene() = default;

std::expected<void, std::string> Scene::load(const std::string& map, glm::dvec3 position, float yaw,
                                             const world::Camera& camera) {
    m_world.reset(); // waits for the GPU and frees the old map before the new one is built
    m_player.reset();
    if (!m_randomTable) {
        // The clutter generator's random table comes from the player's own Wow.exe; never shipped.
        m_randomTable = core::loadRandomTable(std::filesystem::path(m_options.clientDir) / "Wow.exe");
        if (!m_randomTable) {
            log::warn("Wow.exe not usable: ground clutter won't match the original's placement");
            m_randomTable = core::fallbackRandomTable();
        }
    }
    auto world = world::World::create(m_renderer.device(), m_fs, m_db, m_renderer.colorFormat(),
                                      gx::Renderer::kDepthFormat, *m_randomTable);
    if (!world) return std::unexpected(world.error());
    m_world = std::move(*world);
    m_world->timeOfDay = m_options.timeOfDay;
    m_world->setGroundEffects(m_options.groundDensity == 0 ? 0 : std::clamp(m_options.groundDensity, 16u, 256u),
                              m_options.groundDistance);
    m_world->setSpecular(m_options.specular);
    m_world->setStreamDistance(m_options.radius * formats::kTileSize);
    auto loaded = m_world->loadAround(map, position.x, position.y);
    if (!loaded) return std::unexpected(std::format("map {}: {}", map, loaded.error()));
    if (*loaded == 0) log::warn("no terrain tiles around ({}, {})", position.x, position.y);

    const auto& character = m_options.character;
    const auto& creature = m_options.creatureDisplay;
    if ((!character && !creature) || !m_world->characters()) return {};
    auto look = character ? m_world->characters()->character(*character, m_options.equipment)
                          : m_world->characters()->creature(*creature);
    if (!look) return std::unexpected(look.error());
    const auto id = m_world->addUnit(*look);
    m_unitScale = look->scale;
    if (m_options.playerMode) {
        // Offline the player starts on the highest ground below --pos (or a little above it, when
        // --pos is under the surface); online the server's height is right but may sit a little
        // under our ground. Collision is one-sided: a start beneath the terrain would fall forever.
        glm::dvec3 start = position;
        if (const auto g = m_world->groundHeight(start, m_options.online() ? 1.0 : 0.0))
            start.z = *g;
        else if (const auto above = m_world->groundHeight(start, 10.0))
            start.z = *above;
        m_player.emplace(start, yaw);
        m_player->setShape(look->collision);
        m_playerUnit = id;
        m_swingAnimations = m_world->unitSwingAnimations(id);
    } else {
        const glm::dvec4 at =
            m_options.unitAt
                ? *m_options.unitAt
                : glm::dvec4(camera.position + glm::dvec3(camera.forward()) * 5.0 - glm::dvec3(0.0, 0.0, 1.7),
                             glm::degrees(camera.yaw) + 180.0);
        m_world->setUnitTransform(id, glm::dvec3(at), glm::radians(static_cast<float>(at.w)), look->scale);
    }
    log::info("unit {}: {}", id, look->model);
    return {};
}

void Scene::setGhostLook(bool ghost) {
    if (m_ghostLook == ghost) return;
    m_ghostLook = ghost;
    if (m_world) m_world->setUnitGhost(m_playerUnit, ghost);
}

void Scene::updatePlayer(float dt, const world::PlayerInput& input, world::Camera& camera) {
    if (!m_world || !m_player) return;
    const auto collide = [&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                             std::vector<world::CollisionTriangle>& out) {
        return m_world->collisionTriangles(origin, lo, hi, out);
    };
    // The water under the player (T-0125). Without a world - the offline preview, the front end - there
    // is no liquid at all, which the controller reads as "no water here".
    m_player->setLiquidFn(m_world ? [this](const glm::dvec2& xz) -> std::optional<float> {
                               const auto surface = m_world->liquidSurfaceAt(xz);
                               if (!surface.has) return std::nullopt;
                               return surface.height;
                           }
                                         : world::PlayerController::LiquidFn{});
    m_player->update(dt, input, collide);
    m_world->setUnitTransform(m_playerUnit, m_player->position(), m_player->orientation(), m_unitScale);
    m_world->setUnitAnimation(m_playerUnit, m_player->animation(), m_player->animationLoops());
    const float fovY = camera.fovY, farPlane = camera.farPlane;
    camera = m_player->camera(collide);
    camera.fovY = fovY;
    camera.farPlane = farPlane;
    m_world->update(m_player->position());
}

} // namespace ow::app
