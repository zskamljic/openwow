#include "ow/world/model_prep.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <format>

namespace ow::world {
namespace {

// Doodads play Stand (animation 0), or their first sequence if they have none. Returns its data
// sequence and whether its keys are loaded (an external sequence needs its .anim file).
std::pair<std::size_t, bool> loadStandSequence(formats::M2Model& m2, std::span<const std::uint8_t> bytes,
                                               const std::string& key, const vfs::FileSystem& fs) {
    const std::size_t sequence = m2.dataSequence(m2.findSequence(0).value_or(0));
    if (!m2.isExternal(sequence)) {
        return {sequence, true};
    }
    const auto& seq = m2.sequences[sequence];
    const auto animPath = formats::m2AnimPath(key, seq.id, seq.variation);
    auto anim = fs.read(animPath);
    if (!anim) {
        log::warn("m2: {} not found", animPath);
        return {sequence, false};
    }
    if (auto r = formats::loadM2Anim(m2, bytes, sequence, *anim); !r) {
        log::warn("m2: {}: {}", animPath, r.error());
        return {sequence, false};
    }
    return {sequence, true};
}

std::vector<WmoVertex> groupVertices(const formats::WmoGroup& group) {
    std::vector<WmoVertex> vertices(group.positions.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto& v = vertices[i];
        std::copy_n(group.positions[i].data(), 3, std::span{v.pos}.begin());
        if (i < group.normals.size()) {
            std::copy_n(group.normals[i].data(), 3, std::span{v.normal}.begin());
        }
        if (i < group.uvs.size()) {
            std::copy_n(group.uvs[i].data(), 2, std::span{v.uv}.begin());
        }
        v.color = i < group.colors.size() ? group.colors[i] : 0xFFFFFFFFu;
    }
    return vertices;
}

} // namespace

std::string m2Key(std::string_view path) { return core::toLowerAscii(formats::m2Path(path)); }

// Vertices in skin order, so skin indices can be used directly. Bone references past the
// skeleton are dropped. nullopt when the skin points past the model's vertices.
std::optional<std::vector<M2Vertex>> skinVertices(const formats::M2Model& m2, const formats::M2Skin& skin) {
    std::vector<M2Vertex> vertices;
    vertices.reserve(skin.vertices.size());
    const std::size_t boneCount = m2.bones.size();
    for (auto const vi : skin.vertices) {
        if (vi >= m2.vertices.size()) {
            return std::nullopt;
        }
        const auto& v = m2.vertices[vi];
        M2Vertex out{
            .pos = {v.position[0], v.position[1], v.position[2]},
            .normal = {v.normal[0], v.normal[1], v.normal[2]},
            .uv = {v.uv0[0], v.uv0[1]},
            .uv1 = {v.uv1[0], v.uv1[1]},
            .bones = {},
            .weights = {},
        };
        for (std::size_t k = 0; k < 4; ++k) {
            const bool valid = v.boneIndices[k] < boneCount;
            out.bones[k] = valid ? v.boneIndices[k] : 0;
            out.weights[k] = valid ? v.boneWeights[k] : 0;
        }
        vertices.push_back(out);
    }
    return vertices;
}

std::expected<PreparedM2, std::string> prepareM2(const vfs::FileSystem& fs, std::string_view path) {
    PreparedM2 out;
    out.key = m2Key(path);
    const auto bytes = fs.read(out.key);
    if (!bytes) {
        return std::unexpected(std::format("{} not found", out.key));
    }
    auto m2 = formats::parseM2(*bytes);
    if (!m2) {
        return std::unexpected(std::format("{}: {}", out.key, m2.error()));
    }
    const auto skinPath = formats::m2SkinPath(out.key, 0);
    const auto skinBytes = fs.read(skinPath);
    if (!skinBytes) {
        return std::unexpected(std::format("{} not found", skinPath));
    }
    auto skin = formats::parseM2Skin(*skinBytes);
    if (!skin) {
        return std::unexpected(std::format("{}: {}", skinPath, skin.error()));
    }
    std::tie(out.sequence, out.standLoaded) = loadStandSequence(*m2, *bytes, out.key, fs);
    auto vertices = skinVertices(*m2, *skin);
    if (!vertices) {
        return std::unexpected(std::format("{}: skin vertex past the model's vertices", skinPath));
    }
    out.m2 = std::move(*m2);
    out.skin = std::move(*skin);
    out.vertices = std::move(*vertices);
    return out;
}

void AssetPreparer::texture(std::string_view path) {
    auto key = core::toLowerAscii(path);
    if (skip(m_out->textures, key)) {
        return;
    }
    auto decoded = decodeBlp(*m_fs, key);
    m_out->textures.emplace(std::move(key), std::move(decoded));
}

void AssetPreparer::m2(std::string_view path) {
    auto key = m2Key(path);
    if (skip(m_out->m2s, key)) {
        return;
    }
    auto prepared = prepareM2(*m_fs, key);
    if (prepared) {
        for (const auto& t : prepared->m2.textures) {
            if (t.type == 0) {
                texture(t.filename);
            }
        }
    }
    m_out->m2s.emplace(std::move(key), std::move(prepared));
}

std::expected<PreparedWmo, std::string> prepareWmo(const vfs::FileSystem& fs, std::string_view path) {
    PreparedWmo out;
    out.key = core::toLowerAscii(path);
    const auto rootBytes = fs.read(path);
    if (!rootBytes) {
        return std::unexpected(std::format("{} not found", path));
    }
    auto root = formats::parseWmoRoot(*rootBytes);
    if (!root) {
        return std::unexpected(std::format("{}: {}", path, root.error()));
    }
    out.root = std::move(*root);
    for (std::uint32_t gi = 0; gi < out.root.groupCount; ++gi) {
        const auto groupPath = formats::wmoGroupPath(path, gi);
        const auto bytes = fs.read(groupPath);
        if (!bytes) {
            log::warn("wmo: {} not found", groupPath);
            continue;
        }
        auto group = formats::parseWmoGroup(*bytes);
        if (!group) {
            log::warn("wmo: {}: {}", groupPath, group.error());
            continue;
        }
        auto vertices = groupVertices(*group);
        out.groups.push_back({.index = gi, .group = std::move(*group), .vertices = std::move(vertices)});
    }
    return out;
}

} // namespace ow::world
