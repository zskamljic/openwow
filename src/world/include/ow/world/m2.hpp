#pragma once

// M2 doodad rendering (trees, bushes, props) in bind pose; animation comes later.
// Original counterpart: CM2Model / CM2Shared. Instances come from ADT MDDF entries
// (deduplicated by uniqueId) and from WMO doodad sets.

#include "ow/formats/adt.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/world.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

// A doodad to place: model path plus world transform (world = rotationScale * p + position).
struct DoodadInstance {
    std::string model;
    glm::dvec3 position{0.0};
    glm::mat3 rotationScale{1.0f};
    std::uint64_t owner = 0; // M2Renderer::remove() key; see wmoDoodadOwner()
};

// Owner key of the doodads placed by a WMO (MODF uniqueId); ADT doodads use their MDDF uniqueId.
constexpr std::uint64_t wmoDoodadOwner(std::uint32_t wmoUniqueId) { return (std::uint64_t{1} << 32) | wmoUniqueId; }

class M2Renderer {
public:
    M2Renderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
               const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat);
    ~M2Renderer();

    void addPlacements(std::span<const formats::AdtDoodadPlacement> placements, gx::Uploader& uploader);
    void addInstances(std::span<const DoodadInstance> instances, gx::Uploader& uploader);
    // Removes the instances with this owner: an MDDF uniqueId or wmoDoodadOwner(). Models stay cached.
    void remove(std::uint64_t owner);
    // Opaque pass (opaque + alpha-keyed batches) or transparent pass (alpha, then additive).
    // `outdoor` = false skips the ADT doodads (camera inside a WMO with no view outside).
    void draw(const gx::FrameContext& frame, const Camera& camera, bool transparent, bool outdoor = true) const;

    std::size_t instanceCount() const { return m_instances.size(); }
    std::size_t modelCount() const { return m_models.size(); }

private:
    struct Model;
    struct Instance {
        const Model* model;
        glm::dvec3 position;
        glm::mat3 rotationScale;
        glm::dvec3 centre;
        double radius;
        bool outdoor; // placed from an ADT (MDDF), not a WMO doodad set
        std::uint64_t owner;
    };
    const Model* model(const std::string& path, gx::Uploader& uploader);
    void add(const DoodadInstance& d, bool outdoor, gx::Uploader& uploader);
    void drawPass(const gx::FrameContext& frame, const Camera& camera, int pass, bool outdoor) const;

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    vk::raii::PipelineLayout m_layout{nullptr};
    std::array<vk::raii::Pipeline, 3> m_pipelines{nullptr, nullptr, nullptr}; // opaque, alpha, additive
    std::unordered_map<std::string, std::unique_ptr<Model>> m_models; // nullptr = failed to load
    std::unordered_set<std::uint32_t> m_placedIds;
    std::vector<Instance> m_instances;
};

} // namespace ow::world
