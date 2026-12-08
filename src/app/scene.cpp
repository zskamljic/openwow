#include "ow/app/scene.hpp"
#include "ow/app/vehicle_seats.hpp"
#include "ow/core/cvar.hpp"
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
    m_passenger.reset();
    m_controlledUnit = 0;
    m_playerVehicleSeat.reset();
    m_playerSeatAnimation = 0xFFFF;
    m_previewUnit = 0;
    m_settleUnit = false;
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
    if (!world) {
        return std::unexpected(world.error());
    }
    m_world = std::move(*world);
    m_world->setTimeOfDay(m_options.timeOfDay);
    m_world->setGroundEffects(m_options.groundDensity == 0 ? 0 : std::clamp(m_options.groundDensity, 16u, 256u),
                              m_options.groundDistance);
    m_world->setSpecular(m_options.specular);
    m_world->setLightParamsSlot(m_screenEffect.lightParamsSlot);
    m_world->setFogOverride(m_screenEffect.fog);
    m_world->setStreamDistance(static_cast<float>(m_options.radius) * formats::kTileSize);
    auto loaded = m_world->loadAround(map, position.x, position.y);
    if (!loaded) {
        return std::unexpected(std::format("map {}: {}", map, loaded.error()));
    }
    if (*loaded == 0) {
        log::warn("no terrain tiles around ({}, {})", position.x, position.y);
    }

    const auto& character = m_options.character;
    const auto& creature = m_options.creatureDisplay;
    if ((!character && !creature) || (m_world->characters() == nullptr)) {
        return {};
    }
    m_builtLook = {};
    if (character) {
        m_builtLook.kind = Look::Kind::Character;
        m_builtLook.character = *character;
        m_builtLook.equipment = m_options.equipment;
        m_builtLook.equipment.player = true; // our own unit is TYPEMASK_PLAYER, as LookResolver::unitLook sets it
    } else {
        m_builtLook.kind = Look::Kind::Creature;
        m_builtLook.displayId = *creature;
    }
    auto look = character ? m_world->characters()->character(*character, m_builtLook.equipment)
                          : m_world->characters()->creature(*creature);
    if (!look) {
        return std::unexpected(look.error());
    }
    const auto id = m_world->addUnit(*look);
    setupUnit(*look, id, position, yaw, camera);
    log::info("unit {}: {}", id, look->model);
    return {};
}

void Scene::setupUnit(const world::CharacterLook& look, std::uint32_t id, glm::dvec3 position, float yaw,
                      const world::Camera& camera) {
    m_unitScale = look.scale;
    if (m_options.playerMode) {
        // Offline the player starts on the highest ground below --pos (or a little above it, when
        // --pos is under the surface); online the server's height is right but may sit a little
        // under our ground. Collision is one-sided: a start beneath the terrain would fall forever.
        glm::dvec3 start = position;
        if (const auto g = m_world->groundHeight(start, m_options.online() ? 1.0 : 0.0)) {
            start.z = *g;
        } else if (const auto above = m_world->groundHeight(start, 10.0)) {
            start.z = *above;
        }
        m_player.emplace(start, yaw);
        m_player->setShape(look.collision);
        if (m_options.cameraPitch.has_value()) {
            m_player->setCameraPitch(glm::radians(*m_options.cameraPitch));
        }
        if (m_options.cameraDistance.has_value()) {
            m_player->setCameraDistance(*m_options.cameraDistance);
        }
        if (m_options.eyeHeight.has_value()) {
            m_player->setEyeHeight(*m_options.eyeHeight);
        }
        m_playerUnit = id;
        m_swingAnimations = m_world->unitSwingAnimations(id);
    } else {
        const glm::dvec4 at =
            m_options.unitAt
                ? *m_options.unitAt
                : glm::dvec4(camera.position + glm::dvec3(camera.forward()) * 5.0 - glm::dvec3(0.0, 0.0, 1.7),
                             glm::degrees(camera.yaw) + 180.0);
        m_world->setUnitTransform(id, glm::dvec3(at), glm::radians(static_cast<float>(at.w)), look.scale);
        // The tile under the unit may not have streamed in yet, so a z given here (today, the
        // default's camera.z - 1.7) can be waist-deep in the ground. The default placement settles
        // onto the terrain on the first frame that has its tile; an explicit --unit-at is the
        // user's say and is left where it was put.
        m_previewUnit = id;
        m_previewAt = at;
        m_previewOrientation = static_cast<float>(at.w);
        m_settleUnit = !m_options.unitAt;
        settlePreviewUnit();
        if (m_options.unitAnimation && !m_world->setUnitAnimation(id, *m_options.unitAnimation)) {
            log::warn("unit {}: no animation {}", id, *m_options.unitAnimation);
        }
    }
}

void Scene::settlePreviewUnit() {
    if (m_previewUnit == 0 || !m_world || !m_settleUnit) {
        return;
    }
    // As the player's start: the highest ground no higher than we were put. A z under the surface
    // has its floor above it, so then the highest ground within 10 yards up.
    auto ground =
        m_world->groundHeight(m_previewAt, 0.0).or_else([&] { return m_world->groundHeight(m_previewAt, 10.0); });
    if (ground) {
        m_world->setUnitTransform(m_previewUnit, {m_previewAt.x, m_previewAt.y, *ground},
                                  glm::radians(m_previewOrientation), m_unitScale);
        m_settleUnit = false;
    }
}

void Scene::updatePreview(const glm::dvec3& cameraPosition) {
    if (!m_world) {
        return;
    }
    m_world->update(cameraPosition);
    settlePreviewUnit();
}

void Scene::setGhostLook(bool ghost) {
    if (m_ghostLook == ghost) {
        return;
    }
    m_ghostLook = ghost;
    if (m_world) {
        m_world->setUnitGhost(m_playerUnit, ghost);
    }
}

void Scene::setScreenEffect(std::uint32_t id) {
    if (id == m_screenEffectId) {
        return;
    }
    m_screenEffectId = id;
    const auto row = screenEffectRow(m_db, id);
    const auto previous = m_screenEffect.effect;
    m_screenEffect = worldScreenEffect(row, m_renderer.fullScreenEffects());
    // FFX_SetActiveEffect (0x008C02E0) tells the previous effect it is no longer active; the nether world's fades in
    // again next time (0x007E8E20). The client re-runs 0x004F7020 on aura and field updates even when the row stays
    // the same, which restarts the fade; we run it on a change of row only.
    if (previous == gx::ScreenEffect::NetherWorld) {
        m_nether.deactivate();
    }
    if (m_screenEffect.effect == gx::ScreenEffect::Special) {
        m_special.activate(m_screenEffect.special);
    }
    if (row) {
        log::debug("scene: screen effect {} (type {}, light params slot {})", id, row->type, row->lightParamsSlot);
    } else {
        log::debug("scene: screen effect {} (none)", id);
    }
    if (m_world) {
        m_world->setLightParamsSlot(m_screenEffect.lightParamsSlot);
        m_world->setFogOverride(m_screenEffect.fog);
    }
}

void Scene::updateScreenEffect(float dt, const world::Camera& camera, const core::CVarRegistry& cvars) {
    m_frameEffect.effect = m_screenEffect.effect;
    const char* cvar = screenEffectCVar(m_frameEffect.effect);
    // An effect is enabled only while its CVar is non-zero (0x008C1270); disabled, it does not run its passes.
    m_frameEffect.disabled = cvar != nullptr && cvars.getInt(cvar).value_or(1) == 0;
    if (m_frameEffect.effect == gx::ScreenEffect::NetherWorld && !m_frameEffect.disabled) {
        const glm::vec3 forward = camera.forward();
        const glm::vec3 right = camera.right();
        m_frameEffect.nether = m_nether.update(dt, netherCameraAngle(right, glm::cross(right, forward), forward));
    }
    if (m_frameEffect.effect == gx::ScreenEffect::Special && !m_frameEffect.disabled) {
        m_frameEffect.special = m_special.update(dt);
    }
}

void Scene::FrameEffect::apply(gx::FfxParams& params) const {
    if (disabled) {
        // FFX_BeginScene/EndScene (0x008C1770/0x008C1010) apply nothing; the glow with nothing to add is the scene.
        params.effect = gx::ScreenEffect::Glow;
        params.glow = {};
        return;
    }
    params.effect = effect;
    params.nether = nether;
    params.special = special;
}

void Scene::replacePlayerUnit(std::uint32_t unit, float scale, const world::UnitShape& collision) {
    if (!m_world) {
        return;
    }
    if (m_playerUnit == 0 || !m_player) {
        m_world->removeUnit(unit); // no player to draw (preview mode)
        return;
    }
    m_world->removeUnit(m_playerUnit);
    m_playerUnit = unit;
    m_playerMount.riderChanged();
    m_unitScale = scale;
    m_player->setShape(collision);
    m_swingAnimations = m_world->unitSwingAnimations(unit);
    m_world->setUnitGhost(unit, m_ghostLook);
    placePlayerUnit();
}

std::optional<VehicleSeatVisual> Scene::vehicleSeatVisual(std::uint32_t vehicleId, std::uint8_t seatIndex) const {
    return app::vehicleSeatVisual(m_db, vehicleId, seatIndex);
}

void Scene::setPlayerMount(std::uint32_t display) {
    if (!m_world) {
        return;
    }
    m_playerMount.setDisplay(*m_world, display, m_playerUnit);
    m_playerMount.update(*m_world);
}

void Scene::placePlayerUnit() {
    if (!m_world || !m_player) {
        return;
    }
    const auto& model = m_player->modelPose(); // the yaw lags the facing, the spine and head keep to it
    // On a mount (T-0517): the mount stands where we are and plays our animation; we ride it. Not done: a mount on a
    // vehicle seat (0x0073D5D0 hangs the mount where the rider hung).
    m_playerMounted =
        !m_playerVehicleSeat && m_playerMount.place(*m_world, m_playerUnit, m_unitScale, m_player->position(),
                                                    glm::angleAxis(model.yaw, glm::vec3(0.0f, 0.0f, 1.0f)), 1.0f,
                                                    m_player->animation(), m_player->animationLoops());
    m_player->setCameraLift(m_playerMounted ? m_playerMount.cameraLift(*m_world, m_playerUnit, m_unitScale) : 0.0f);
    if (m_playerMounted) {
        m_world->linkMapEntity(m_playerUnit);
        return;
    }
    m_world->setUnitTransform(m_playerUnit, m_player->position(), model.yaw, m_unitScale);
    // orig: the player's model gets the same interior colour as a linked map entity (the original's olight trace
    // at the Workshop Door shows the player lit blue just like the door) (T-0471).
    m_world->linkMapEntity(m_playerUnit);
    m_world->setUnitKeyBoneTwist(m_playerUnit, model.spineTwist, model.headTwist);
    if (m_playerVehicleSeat && m_playerVehicleSeat->vehicleUnit != 0) {
        m_world->setUnitVehicleSeat(m_playerVehicleSeat->vehicleUnit, m_playerUnit, m_playerVehicleSeat->pose);
        const auto animation = m_playerVehicleSeat->animation;
        if (animation && *animation != m_playerSeatAnimation) {
            m_world->setUnitAnimation(m_playerUnit, *animation, true);
            m_playerSeatAnimation = *animation;
        }
    } else {
        m_world->clearUnitVehicleSeat(m_playerUnit);
        m_playerSeatAnimation = 0xFFFF;
    }
}

void Scene::updatePlayer(float dt, const world::PlayerInput& input, world::Camera& camera, float aspect) {
    if (!m_world || !m_player) {
        return;
    }
    auto& player = *m_player;
    const auto collide = [&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                             std::vector<world::CollisionTriangle>& out) {
        return m_world->collisionTriangles(origin, lo, hi, out);
    };
    // The water under the player (T-0125). Without a world (the offline preview, the front end) this is not
    // reached, and the controller's unset LiquidFn reads as "no water here".
    player.setLiquidFn([this](const glm::dvec2& xz) -> std::optional<float> {
        const auto surface = m_world->liquidSurfaceAt(xz);
        if (!surface.has) {
            return std::nullopt;
        }
        return surface.height;
    });
    player.setLiquidTrianglesFn(
        [this](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
               std::vector<world::CollisionTriangle>& out) { m_world->liquidTriangles(origin, lo, hi, out); });
    player.setLiquidCollisionFn(
        [this](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
               std::vector<world::CollisionTriangle>& out) { m_world->liquidCollisionTriangles(origin, lo, hi, out); });
    player.setWaterWalkCollisionFn([this](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                          std::vector<world::CollisionTriangle>& out) {
        m_world->waterWalkCollisionTriangles(origin, lo, hi, out);
    });
    player.setFlightBoundsFn(
        [this](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
               std::vector<world::CollisionTriangle>& out) { m_world->flightBoundTriangles(origin, lo, hi, out); });
    player.update(dt, input, collide);
    placePlayerUnit();
    if (!m_playerMounted) {
        m_world->setUnitAnimation(m_playerUnit, player.animation(), player.animationLoops(), player.animationRate());
    }
    const float fovY = camera.fovY;
    const float farPlane = camera.farPlane;
    player.setCameraAspect(aspect);
    // The camera's probes take more of a WMO than movement does (render-only and detail faces; T-0235).
    const auto collideCamera = [&](const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                   std::vector<world::CollisionTriangle>& out) {
        return m_world->collisionTriangles(origin, lo, hi, out, world::CollisionUse::Camera);
    };
    camera = player.camera(collideCamera);
    camera.fovY = fovY;
    camera.farPlane = farPlane;
    if (glm::distance(camera.position, m_loggedCamera) > 0.01) { // for comparing with the original's (T-0214)
        log::debug("scene: camera at ({:.3f}, {:.3f}, {:.3f}), {:.3f} from the player, pitch {:.4f}, player at "
                   "({:.3f}, {:.3f}, {:.3f})",
                   camera.position.x, camera.position.y, camera.position.z,
                   glm::distance(camera.position, player.position()), camera.pitch, player.position().x,
                   player.position().y, player.position().z);
        m_loggedCamera = camera.position;
    }
    m_world->update(player.position());
}

} // namespace ow::app
