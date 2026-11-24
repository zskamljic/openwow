#include "ow/app/ui_model.hpp"

#include "ow/app/look.hpp"
#include "ow/core/log.hpp"
#include "ow/formats/m2.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/game_world.hpp"
#include "ow/ui/widget.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/m2_animation.hpp"
#include "ow/world/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace ow::app {
namespace {

// CGCharacterModelBase's own camera (orig: 0x005974A0; 0x00A145B8, 0x00A145B4, 0.5, 0x00A3F854) and the far plane
// a new camera has (0x004BF770: 0x009F1660).
constexpr glm::vec3 kEye{5.5555553f, 0.0f, 2.4166667f};
constexpr float kDiagonalFov = 0.5f;
constexpr float kNear = 0.027777778f;
constexpr float kFar = 5000.0f;
// Its light (orig: 0x00597370 on the CGxLight at +0x2B0: ambient +0x30 from 0x009E2EC0, diffuse +0x3C from
// 0x00A34C18 twice and 0x009FF0AC, direction +0x24 set twice, (0, -0.7071, -0.7071) and then (0, 1, 0)).
constexpr world::GxDirectionalLight kLight{
    .direction = {0.0f, 1.0f, 0.0f},
    .ambient = {0.7f, 0.7f, 0.7f},
    .diffuse = {0.8f, 0.8f, 0.64f},
};
constexpr float kNoFog = 1.0e6f;

// The default camera of a frame `aspect` wide, looking from kEye at `target`, as CM2Camera_SetupView (0x004BECF0)
// builds it: the diagonal field of view over the frame's diagonal.
world::Camera defaultCamera(const glm::vec3& target, float aspect) {
    world::Camera camera;
    camera.position = glm::dvec3(kEye);
    const glm::vec3 dir = glm::normalize(target - kEye);
    camera.yaw = std::atan2(dir.y, dir.x);
    camera.pitch = std::asin(std::clamp(dir.z, -1.0f, 1.0f));
    camera.fovY = kDiagonalFov / std::sqrt(1.0f + (aspect * aspect));
    camera.nearPlane = kNear;
    camera.farPlane = kFar;
    return camera;
}

world::LightState frameLight() {
    const world::ModelLight merged = world::mergeDirectionalLights(std::span(&kLight, 1));
    world::LightState light;
    light.colors[std::to_underlying(world::LightColor::Ambient)] = merged.ambient;
    light.colors[std::to_underlying(world::LightColor::Direct)] = merged.direct;
    light.lightDirection = merged.towards;
    light.fogStart = kNoFog;
    light.fogEnd = kNoFog + 1.0f;
    return light;
}

} // namespace

UiModelScenes::UiModelScenes(const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs)
    : m_device(&device), m_colorFormat(colorFormat), m_fs(&fs) {}

// Each World waits for the GPU before it frees its resources.
UiModelScenes::~UiModelScenes() = default;

void UiModelScenes::copyUnit(Scene& scene, const SceneSpec& spec, const ui::GameWorld& world, std::uint64_t guid) {
    const auto* object = world.objects().find(guid);
    const world::CharacterLibrary* library = scene.world->characters();
    if (object == nullptr || library == nullptr) {
        return;
    }
    const auto item = [&world](std::uint32_t entry) { return world.item(entry); };
    Look look = m_looks->of(*object, item);
    applyDressItems(look, spec.dressItems, *m_looks, item);
    if (look.kind == Look::Kind::None) {
        return;
    }
    auto resolved = LookResolver::resolve(look, *library);
    if (!resolved) {
        log::warn("ui model: {}", resolved.error());
        return;
    }
    // The box the camera looks at the centre of: the model's M2 header box (CM2Shared +0x150 -> +0xA0, 0x004F5E80).
    const auto bytes = m_fs->read(formats::m2Path(resolved->model));
    const auto m2 = bytes ? formats::parseM2(*bytes) : std::unexpected(std::string("not in the archives"));
    if (!m2) {
        log::warn("ui model: {}: {}", resolved->model, m2.error());
        return;
    }
    // A portrait looks through the model's type-0 camera (CM2Camera: portrait, m2.hpp:137; SetPortraitTexture
    // 0x00619580), a PlayerModel through its type-1 camera (0x005974A0 -> 0x0095F540(1) -> 0x00827960). Both
    // fall back to the default camera looking at the centre of the model's M2 header box (+0xA0, 0x004F5E80).
    const formats::M2Camera* own = spec.portraitCamera ? m2->findCamera(0) : nullptr;
    if (own == nullptr) {
        own = m2->findCamera(1);
    }
    if (own != nullptr) {
        scene.camera = *own;
        scene.globalLoops = m2->globalLoops;
    } else {
        scene.camera.reset();
    }
    const auto& box = m2->bounds;
    scene.target = 0.5f * (glm::vec3(box[0], box[1], box[2]) + glm::vec3(box[3], box[4], box[5]));
    if (scene.ticket != 0) {
        scene.world->cancelUnit(scene.ticket);
    }
    scene.scale = resolved->scale;
    scene.ticket = scene.world->requestUnit(std::move(*resolved));
}

void UiModelScenes::paint(const ui::Frame& frame, const ui::Rect& pixels, ui::Draw2d& draw,
                          const ui::GameWorld* world) {
    const auto& model = frame.model;
    paintScene(&frame,
               SceneSpec{
                   .unit = model.unit,
                   .serial = model.unitSerial,
                   .dressSerial = model.dressSerial,
                   .dressItems = model.dressItems,
                   .facing = model.facing,
               },
               pixels, draw, world);
}

void UiModelScenes::paintPortrait(const ui::Region& region, const ui::Rect& pixels, ui::Draw2d& draw,
                                  const ui::GameWorld* world) {
    if (!region.portrait) {
        return;
    }
    paintScene(&region,
               SceneSpec{
                   .unit = region.portrait->unit,
                   .serial = region.portrait->serial,
                   .facing = region.portrait->facing,
                   .portraitCamera = true,
               },
               pixels, draw, world);
}

void UiModelScenes::paintScene(const void* key, const SceneSpec& spec, const ui::Rect& pixels, ui::Draw2d& draw,
                               const ui::GameWorld* world) {
    const db::Database* db = world != nullptr ? world->database() : nullptr;
    if (db == nullptr) {
        return;
    }
    if (db != m_db) {
        m_db = db;
        m_looks = std::make_unique<LookResolver>(*db);
        m_scenes.clear();
    }
    Scene& scene = m_scenes[key];
    if (scene.failed) {
        return;
    }
    if (!scene.world) {
        auto made = world::World::create(*m_device, *m_fs, *db, m_colorFormat, gx::Renderer::kDepthFormat);
        if (!made) {
            log::warn("ui model: {}", made.error());
            scene.failed = true;
            return;
        }
        scene.world = std::move(*made);
        scene.world->setSkyVisible(false);
        scene.world->setSceneLight(frameLight());
    }
    if (spec.serial != scene.serial || spec.dressSerial != scene.dressSerial) {
        scene.serial = spec.serial;
        scene.dressSerial = spec.dressSerial;
        copyUnit(scene, spec, *world, spec.unit);
    }
    if (scene.ticket != 0) {
        if (const auto unit = scene.world->takeUnit(scene.ticket)) {
            scene.ticket = 0;
            if (*unit != 0) {
                if (scene.unit != 0) {
                    scene.world->removeUnit(scene.unit);
                }
                scene.unit = *unit;
            }
        }
    }
    if (scene.unit == 0) {
        return;
    }
    // The model at the origin, turned by SetRotation about z (orig: 0x00597A10).
    scene.world->setUnitTransform(scene.unit, glm::dvec3(0.0), spec.facing, scene.scale);
    // The frame's rectangle, clamped to the screen as the client clamps its viewport (0x00681F60).
    const float left = std::max(pixels.x, 0.0f);
    const float top = std::max(pixels.y, 0.0f);
    const float right = pixels.x + pixels.w;
    const float bottom = pixels.y + pixels.h;
    if (right <= left || bottom <= top) {
        return;
    }
    scene.area = vk::Rect2D{
        .offset = vk::Offset2D{.x = static_cast<std::int32_t>(left), .y = static_cast<std::int32_t>(top)},
        .extent =
            vk::Extent2D{
                .width = static_cast<std::uint32_t>(right - left),
                .height = static_cast<std::uint32_t>(bottom - top),
            },
    };
    draw.record([&scene](const gx::FrameContext& f) { drawScene(f, scene); });
}

void UiModelScenes::drawScene(const gx::FrameContext& frame, Scene& scene) {
    vk::Rect2D area = scene.area;
    // Inside the frame being drawn.
    area.extent.width =
        std::min(area.extent.width,
                 frame.extent.width - std::min(frame.extent.width, static_cast<std::uint32_t>(area.offset.x)));
    area.extent.height =
        std::min(area.extent.height,
                 frame.extent.height - std::min(frame.extent.height, static_cast<std::uint32_t>(area.offset.y)));
    if (area.extent.width == 0 || area.extent.height == 0) {
        return;
    }
    const float aspect = static_cast<float>(area.extent.width) / static_cast<float>(area.extent.height);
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
    // The depth cleared in the frame's rectangle (orig: 0x006813B0(2, ...) in CSimpleModel_Render).
    cmd.clearAttachments(
        vk::ClearAttachment{
            .aspectMask = vk::ImageAspectFlagBits::eDepth,
            .clearValue = vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = 1.0f, .stencil = 0}},
        },
        vk::ClearRect{.rect = area, .baseArrayLayer = 0, .layerCount = 1});
    const gx::FrameContext scene3d{
        .cmd = frame.cmd,
        .extent = area.extent,
        .frameSlot = frame.frameSlot,
        .time = frame.time,
        .glow = frame.glow,
    };
    const world::Camera camera = scene.camera
                                     ? world::m2CameraView(*scene.camera, world::AnimTime(), scene.globalLoops, aspect)
                                     : defaultCamera(scene.target, aspect);
    scene.world->draw(scene3d, camera);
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
