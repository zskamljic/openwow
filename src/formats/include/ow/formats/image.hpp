#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ow::formats {

// A decoded 8-bit image: RGBA, row-major, top-down, 4 bytes per pixel.
struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;

    [[nodiscard]] static Image create(std::uint32_t width, std::uint32_t height);
    [[nodiscard]] bool empty() const { return pixels.empty(); }
    [[nodiscard]] std::size_t pixelCount() const { return static_cast<std::size_t>(width) * height; }

    [[nodiscard]] std::span<std::uint8_t> row(std::size_t y) {
        const auto w = static_cast<std::size_t>(width) * 4;
        return std::span(pixels).subspan(y * w, w);
    }
    [[nodiscard]] std::span<const std::uint8_t> row(std::size_t y) const {
        const auto w = static_cast<std::size_t>(width) * 4;
        return std::span(pixels).subspan(y * w, w);
    }
    [[nodiscard]] std::span<std::uint8_t, 4> pixel(std::size_t x, std::size_t y) {
        return std::span<std::uint8_t, 4>(std::span(pixels).subspan((y * width + x) * 4, 4));
    }
    [[nodiscard]] std::span<const std::uint8_t, 4> pixel(std::size_t x, std::size_t y) const {
        return std::span<const std::uint8_t, 4>(std::span(pixels).subspan((y * width + x) * 4, 4));
    }
    void fill(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a);
};

} // namespace ow::formats
