#include "ow/formats/image.hpp"

#include <algorithm>

namespace ow::formats {

Image Image::create(std::uint32_t width, std::uint32_t height) {
    Image img;
    img.width = width;
    img.height = height;
    img.pixels.resize(static_cast<std::size_t>(width) * height * 4);
    return img;
}

void Image::fill(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i + 0] = r;
        pixels[i + 1] = g;
        pixels[i + 2] = b;
        pixels[i + 3] = a;
    }
}

} // namespace ow::formats
