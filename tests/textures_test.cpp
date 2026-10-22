// Texture path rules (no GPU: TextureCache itself needs a device, its path helpers do not).
#include "ow/world/textures.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <cstring>
#include <vector>

using namespace ow;

TEST_CASE("textures: specular sibling path") {
    // The client replaces the extension: MTEX "Tileset\\X.blp" loads "Tileset\\X_s.blp" when the
    // specular CVar is on (CMapArea_LoadTileTexture 0x007D6980).
    CHECK(world::specularPath("Tileset\\Azeroth\\ElwynnDirt01.blp") == "Tileset\\Azeroth\\ElwynnDirt01_s.blp");
    // MPQ paths are case-insensitive, so the extension is too (the data mixes .blp / .BLP).
    CHECK(world::specularPath("Tileset\\X.BLP") == "Tileset\\X_s.blp");
    CHECK(world::specularPath("Tileset\\X.Blp") == "Tileset\\X_s.blp");
    // A path that is not a .blp still gets a sibling rather than losing its last characters.
    CHECK(world::specularPath("X.tga") == "X.tga_s.blp");
    CHECK(world::specularPath("") == "_s.blp");
    CHECK(world::specularPath(".blp") == "_s.blp");
    // Only the last extension is replaced, not the first "blp" in the name.
    CHECK(world::specularPath("blp\\X.blp") == "blp\\X_s.blp");
}

TEST_CASE("textures: a DXT-encoded BLP uploads as its BC format, the others are decoded") {
    using ow::formats::BlpEncoding;
    using ow::formats::BlpPixelFormat;
    using ow::world::detail::bcFormat;

    // A BLP2 header with the fields bcFormat reads, plus a mip level of whathever bits, so parse()
    // accepts it (docs/formats/blp.md: magic, version, encoding, pixel format, size, mip table).
    const auto blp = [](BlpEncoding encoding, BlpPixelFormat format) {
        std::vector<std::uint8_t> bytes(0x494 + 64, 0); // header (0x94) + palette (0x400) + mip data
        std::memcpy(bytes.data(), "BLP2", 4);
        bytes[4] = 1; // version 1
        bytes[8] = std::to_underlying(encoding);
        bytes[10] = std::to_underlying(format);
        bytes[12] = 4;      // width
        bytes[16] = 4;      // height
        bytes[0x14] = 0x94; // mip 0's offset, 0x494 little-endian
        bytes[0x15] = 0x04;
        bytes[0x54] = 64; // mip 0's size
        return ow::formats::BlpFile::parse(bytes);
    };

    CHECK(bcFormat(*blp(BlpEncoding::Dxt, BlpPixelFormat::Dxt1)) == vk::Format::eBc1RgbaUnormBlock);
    CHECK(bcFormat(*blp(BlpEncoding::Dxt, BlpPixelFormat::Dxt3)) == vk::Format::eBc2UnormBlock);
    CHECK(bcFormat(*blp(BlpEncoding::Dxt, BlpPixelFormat::Dxt5)) == vk::Format::eBc3UnormBlock);
    // Not a DXT encoding: the loader decodes it itself (palette, BGRA, the JPEG one).
    CHECK(bcFormat(*blp(BlpEncoding::Palette, BlpPixelFormat::Argb8888)) == vk::Format::eUndefined);
    CHECK(bcFormat(*blp(BlpEncoding::Bgra, BlpPixelFormat::Argb8888)) == vk::Format::eUndefined);
    CHECK(bcFormat(*blp(BlpEncoding::Jpeg, BlpPixelFormat::Dxt1)) == vk::Format::eUndefined);
    // DXT with a pixel format that names no BC variant: also decoded.
    CHECK(bcFormat(*blp(BlpEncoding::Dxt, BlpPixelFormat::Unspecified)) == vk::Format::eUndefined);
}
