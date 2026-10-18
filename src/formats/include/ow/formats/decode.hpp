#pragma once

#include "ow/formats/blp.hpp"
#include "ow/formats/image.hpp"

#include <cstddef>
#include <expected>

namespace ow::formats {

// Decodes one mip level of a BLP into RGBA8.
//
//  * Palette: indices through the 256-entry palette, plus 0/1/4/8-bit alpha.
//  * Dxt: BC1/BC2/BC3 (and BC4 as a single-channel variant) block expansion.
//  * Bgra/BgraDup: straight copy of 32-bit BGRA pixels.
//  * Jpeg: not supported (BlpError::UnsupportedEncoding).
//
// level 0 is the full-resolution image. Returns BadMipSize when the stored data does
// not match what the header claims.
std::expected<Image, BlpError> decodeMip(const BlpFile& blp, std::size_t level);

// Decodes level 0.
std::expected<Image, BlpError> decodeImage(const BlpFile& blp);

} // namespace ow::formats
