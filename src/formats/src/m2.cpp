#include "ow/formats/m2.hpp"

#include "chunks.hpp"

#include <format>

namespace ow::formats {
namespace {

// M2Array<T>: u32 count, u32 offset (from the start of the file).
struct Array {
    std::uint32_t count = 0, offset = 0;
};

Array arrayAt(std::span<const std::uint8_t> d, std::size_t headerOffset) {
    return {read<std::uint32_t>(d, headerOffset), read<std::uint32_t>(d, headerOffset + 4)};
}

bool fits(std::span<const std::uint8_t> d, Array a, std::size_t elementSize) {
    return static_cast<std::uint64_t>(a.offset) + static_cast<std::uint64_t>(a.count) * elementSize <= d.size();
}

} // namespace

std::expected<M2Model, std::string> parseM2(std::span<const std::uint8_t> d) {
    if (d.size() < 0x130 || read<std::uint32_t>(d, 0) != 0x3032444D) // "MD20"
        return std::unexpected("not an M2 (MD20) file");
    M2Model m;
    m.version = read<std::uint32_t>(d, 0x04);
    if (m.version != 264) return std::unexpected(std::format("unsupported M2 version {}", m.version));

    const auto name = arrayAt(d, 0x08);
    if (fits(d, name, 1) && name.count > 0)
        m.name = stringAt(d.subspan(name.offset, name.count), 0);
    m.globalFlags = read<std::uint32_t>(d, 0x10);

    const auto vertices = arrayAt(d, 0x3C);
    if (!fits(d, vertices, 48)) return std::unexpected("M2 vertex array out of range");
    m.vertices.resize(vertices.count);
    for (std::uint32_t i = 0; i < vertices.count; ++i) {
        const std::size_t o = vertices.offset + std::size_t(i) * 48;
        auto& v = m.vertices[i];
        for (std::size_t k = 0; k < 3; ++k) v.position[k] = read<float>(d, o + k * 4);
        for (std::size_t k = 0; k < 4; ++k) v.boneWeights[k] = read<std::uint8_t>(d, o + 12 + k);
        for (std::size_t k = 0; k < 4; ++k) v.boneIndices[k] = read<std::uint8_t>(d, o + 16 + k);
        for (std::size_t k = 0; k < 3; ++k) v.normal[k] = read<float>(d, o + 20 + k * 4);
        for (std::size_t k = 0; k < 2; ++k) v.uv0[k] = read<float>(d, o + 32 + k * 4);
        for (std::size_t k = 0; k < 2; ++k) v.uv1[k] = read<float>(d, o + 40 + k * 4);
    }
    m.skinCount = read<std::uint32_t>(d, 0x44);

    const auto textures = arrayAt(d, 0x50);
    if (!fits(d, textures, 16)) return std::unexpected("M2 texture array out of range");
    for (std::uint32_t i = 0; i < textures.count; ++i) {
        const std::size_t o = textures.offset + std::size_t(i) * 16;
        M2Texture t;
        t.type = read<std::uint32_t>(d, o);
        t.flags = read<std::uint32_t>(d, o + 4);
        const Array fn{read<std::uint32_t>(d, o + 8), read<std::uint32_t>(d, o + 12)};
        if (fn.count > 0 && fits(d, fn, 1)) t.filename = stringAt(d.subspan(fn.offset, fn.count), 0);
        m.textures.push_back(std::move(t));
    }

    const auto materials = arrayAt(d, 0x70);
    if (!fits(d, materials, 4)) return std::unexpected("M2 material array out of range");
    for (std::uint32_t i = 0; i < materials.count; ++i) {
        const std::size_t o = materials.offset + std::size_t(i) * 4;
        m.materials.push_back({read<std::uint16_t>(d, o), read<std::uint16_t>(d, o + 2)});
    }

    const auto texLookup = arrayAt(d, 0x80);
    if (!fits(d, texLookup, 2)) return std::unexpected("M2 texture lookup out of range");
    for (std::uint32_t i = 0; i < texLookup.count; ++i)
        m.textureLookup.push_back(read<std::int16_t>(d, texLookup.offset + std::size_t(i) * 2));

    for (std::size_t k = 0; k < 6; ++k) m.bounds[k] = read<float>(d, 0xA0 + k * 4);
    m.boundsRadius = read<float>(d, 0xB8);
    return m;
}

std::expected<M2Skin, std::string> parseM2Skin(std::span<const std::uint8_t> d) {
    if (d.size() < 48 || read<std::uint32_t>(d, 0) != 0x4E494B53) // "SKIN"
        return std::unexpected("not an M2 skin (SKIN) file");
    M2Skin s;
    const auto vertices = arrayAt(d, 0x04);
    const auto indices = arrayAt(d, 0x0C);
    const auto sections = arrayAt(d, 0x1C);
    const auto batches = arrayAt(d, 0x24);
    if (!fits(d, vertices, 2) || !fits(d, indices, 2) || !fits(d, sections, 48) || !fits(d, batches, 24))
        return std::unexpected("M2 skin array out of range");

    s.vertices.resize(vertices.count);
    std::memcpy(s.vertices.data(), d.data() + vertices.offset, s.vertices.size() * 2);
    s.indices.resize(indices.count);
    std::memcpy(s.indices.data(), d.data() + indices.offset, s.indices.size() * 2);
    for (std::uint32_t i = 0; i < sections.count; ++i) {
        const std::size_t o = sections.offset + std::size_t(i) * 48;
        M2SkinSection sec;
        sec.id = read<std::uint16_t>(d, o);
        const std::uint32_t level = read<std::uint16_t>(d, o + 2); // high bits of the 16-bit starts
        sec.vertexStart = read<std::uint16_t>(d, o + 4) + (level << 16);
        sec.vertexCount = read<std::uint16_t>(d, o + 6);
        sec.indexStart = read<std::uint16_t>(d, o + 8) + (level << 16);
        sec.indexCount = read<std::uint16_t>(d, o + 10);
        if (static_cast<std::uint64_t>(sec.indexStart) + sec.indexCount > s.indices.size())
            return std::unexpected("M2 skin section indexes past the index list");
        s.sections.push_back(sec);
    }
    for (std::uint32_t i = 0; i < batches.count; ++i) {
        const std::size_t o = batches.offset + std::size_t(i) * 24;
        M2Batch b;
        b.flags = read<std::uint8_t>(d, o);
        b.priorityPlane = read<std::int8_t>(d, o + 1);
        b.shaderId = read<std::uint16_t>(d, o + 2);
        b.skinSectionIndex = read<std::uint16_t>(d, o + 4);
        b.geosetIndex = read<std::uint16_t>(d, o + 6);
        b.colorIndex = read<std::int16_t>(d, o + 8);
        b.materialIndex = read<std::uint16_t>(d, o + 10);
        b.materialLayer = read<std::uint16_t>(d, o + 12);
        b.textureCount = read<std::uint16_t>(d, o + 14);
        b.textureComboIndex = read<std::uint16_t>(d, o + 16);
        b.textureCoordComboIndex = read<std::uint16_t>(d, o + 18);
        b.transparencyComboIndex = read<std::uint16_t>(d, o + 20);
        b.textureTransformComboIndex = read<std::uint16_t>(d, o + 22);
        s.batches.push_back(b);
    }
    return s;
}

std::string m2Path(std::string_view path) {
    std::string out(path);
    const auto dot = out.rfind('.');
    if (dot != std::string::npos) out.resize(dot);
    return out + ".m2";
}

std::string m2SkinPath(std::string_view modelPath, std::uint32_t index) {
    std::string base = m2Path(modelPath);
    base.resize(base.size() - 3);
    return std::format("{}{:02}.skin", base, index);
}

} // namespace ow::formats
