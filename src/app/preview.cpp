#include "ow/app/preview.hpp"
#include "ow/app/online.hpp"
#include "ow/core/log.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"
#include "ow/world/world.hpp"

#include <cmath>
#include <numbers>

namespace ow::app {
namespace {

// The camera looks south (-x) at the model, which stands at the origin facing north, i.e. at us,
// turned a little to its left like the original's character select.
constexpr float kCameraYaw = std::numbers::pi_v<float>;
constexpr float kRestingTurn = 0.35f;    // radians
constexpr float kFill = 0.62f;           // fraction of the frame height the model takes
constexpr float kFeetFromBottom = 0.16f; // where the feet stand, as a fraction of the frame height
constexpr float kTimeOfDay = 0.5f;       // noon: the Azeroth default light, front-lit

} // namespace

CharacterPreview::CharacterPreview(std::unique_ptr<world::World> world) : m_world(std::move(world)) {}

// The World waits for the GPU before it frees its resources.
CharacterPreview::~CharacterPreview() = default;

std::expected<std::unique_ptr<CharacterPreview>, std::string> CharacterPreview::create(const gx::Device& device,
                                                                                       vk::Format colorFormat,
                                                                                       const vfs::FileSystem& fs,
                                                                                       const db::Database& db) {
    auto world = world::World::create(device, fs, db, colorFormat, gx::Renderer::kDepthFormat);
    if (!world) return std::unexpected(world.error());
    if ((*world)->characters() == nullptr) return std::unexpected("the character DBCs are missing");
    (*world)->setSkyVisible(false);
    (*world)->timeOfDay = kTimeOfDay;
    return std::unique_ptr<CharacterPreview>(new CharacterPreview(std::move(*world)));
}

void CharacterPreview::show(const net::CharacterInfo* c) {
    const std::optional<std::uint64_t> wanted = (c != nullptr) ? std::optional(c->guid) : std::nullopt;
    if (wanted == m_shown) return;
    m_shown = wanted;
    if (m_unit != 0) m_world->removeUnit(m_unit);
    m_unit = 0;
    m_orientation = 0.0f;
    if (c == nullptr) {
        return;
    }
    auto look = m_world->characters()->character(appearanceOf(*c), equipmentOf(*c));
    if (!look) {
        log::warn("character preview: {}: {}", c->name, look.error());
        return;
    }
    m_unit = m_world->addUnit(*look);
    if (m_unit == 0) {
        log::warn("character preview: {}: model {} did not load", c->name, look->model);
        return;
    }
    m_height = look->collision.height > 0.1f ? look->collision.height : 2.0f;
    m_scale = look->scale;
    m_world->setUnitTransform(m_unit, glm::dvec3(0.0), kRestingTurn, look->scale);
    m_world->setUnitAnimation(m_unit, world::anim::kStand);
    log::debug("character preview: {} ({})", c->name, look->model);
}

void CharacterPreview::turn(float radians) {
    if (m_unit == 0) return;
    m_orientation += radians;
    m_world->setUnitTransform(m_unit, glm::dvec3(0.0), kRestingTurn + m_orientation, m_scale);
}

void CharacterPreview::draw(const gx::FrameContext& frame, float left, float right) {
    if (m_unit == 0 || frame.extent.height == 0) return;
    const float aspect = static_cast<float>(frame.extent.width) / static_cast<float>(frame.extent.height);
    world::Camera camera;
    camera.yaw = kCameraYaw;
    camera.farPlane = 100.0f;
    camera.nearPlane = 0.1f;
    // Distance at which the model's height fills kFill of the frame, then shift the camera so the
    // model's centre lands in the middle of the band and its feet at kFeetFromBottom.
    const float halfHeight = std::tan(camera.fovY * 0.5f); // per yard of distance
    const float distance = m_height / (kFill * 2.0f * halfHeight);
    const float bandCentre = (left + right) - 1.0f; // NDC x of the band's centre
    const glm::vec3 right3 = camera.right();
    const float sideways = -bandCentre * halfHeight * aspect * distance;
    const float up = (0.5f - kFeetFromBottom) * 2.0f * halfHeight * distance; // frame centre above the feet
    camera.position = glm::dvec3(-camera.forward() * distance + right3 * sideways) + glm::dvec3(0.0, 0.0, up);
    m_world->draw(frame, camera);
}

} // namespace ow::app
