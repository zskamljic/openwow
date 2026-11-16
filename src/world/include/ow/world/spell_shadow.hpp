#pragma once
// The circle under a ground spell's targeting cursor (Blizzard, Flare), projected onto the world below it.
// orig: 0x004F8A40, called twice from CGWorldFrame_RenderWorld (0x004F8EA0), draws it through the client's texture
// projector (0x007E4370, the one its unit shadows use): docs/re/spell-rules.md "The ground circle".

#include "ow/gx/resources.hpp"
#include "ow/gx/vk.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/texture_ref.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ow::gx {
class Device;
class Uploader;
struct FrameContext;
} // namespace ow::gx

namespace ow::world {

class FrameUniforms;
class TextureCache;

// What the targeting cursor asks for (World::setGroundCircle): a circle `radius` yards wide around `centre`, the
// Acceptable texture or the Unacceptable one.
struct GroundCircle {
    glm::dvec3 centre{0.0};
    float radius = 0.0f;
    bool acceptable = true;
};

// The geometry the circle lands on, gathered as the client's projector queries it (0x007E35F0).
enum class ShadowPass : std::uint8_t {
    Solid,  // terrain and WMO faces (query flags 0x200122), after the opaque models
    Liquid, // liquid surfaces (0x20000), after the transparent ones
};

class SpellShadowRenderer {
public:
    // Half the box's height around the centre: g_defaultStepHeight (0x00A4040C), as 0x004F8A40 builds it.
    static constexpr float kHalfHeight = 2.0f;

    [[nodiscard]] static std::expected<std::unique_ptr<SpellShadowRenderer>, std::string>
    create(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms, vk::Format colorFormat,
           vk::Format depthFormat);
    ~SpellShadowRenderer();
    SpellShadowRenderer(const SpellShadowRenderer&) = delete;
    SpellShadowRenderer& operator=(const SpellShadowRenderer&) = delete;
    SpellShadowRenderer(SpellShadowRenderer&&) = delete;
    SpellShadowRenderer& operator=(SpellShadowRenderer&&) = delete;

    // The circle's box: [centre - (radius, radius, kHalfHeight), centre + (...)], relative to the centre.
    static std::pair<glm::vec3, glm::vec3> box(float radius) {
        return {glm::vec3(-radius, -radius, -kHalfHeight), glm::vec3(radius, radius, kHalfHeight)};
    }
    // This frame's circle and the triangles of each pass (relative to circle.centre, as the collision queries give
    // them; duplicates are dropped here); nothing to draw with `circle` empty.
    void prepare(const gx::FrameContext& frame, const glm::dvec3& cameraPosition,
                 const std::optional<GroundCircle>& circle, std::vector<CollisionTriangle>& solid,
                 std::vector<CollisionTriangle>& liquid);
    void draw(const gx::FrameContext& frame, ShadowPass pass) const;

    // Projected texture coordinates of `offset` from the centre (exposed for the tests): the circle texture's
    // (u, v), and the ShadowAdd ramp's u. orig: 0x007E2D60 builds the two texture matrices.
    static glm::vec3 textureCoords(const glm::vec3& offset, float radius);
    // The alpha of ShadowAdd's texel `i` of 64 (0x007E36E0): up over the box's lowest sixth, 1, down over its top
    // sixth; out of 255.
    static std::uint8_t shadowAddAlpha(std::uint32_t i);

private:
    struct Vertex;
    SpellShadowRenderer(const gx::Device& device, TextureCache& textures, const FrameUniforms& uniforms);
    std::expected<void, std::string> init(vk::Format colorFormat, vk::Format depthFormat);
    void loadTextures();

    const gx::Device& m_device;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::vector<gx::Buffer> m_vertices; // per frame in flight, host-visible
    TextureRef m_acceptable, m_unacceptable, m_shadowAdd;
    bool m_texturesLoaded = false;
    std::uint32_t m_circleTexture = 0;
    std::array<std::uint32_t, 2> m_first{}, m_count{}; // vertices of each pass this frame
};

} // namespace ow::world
