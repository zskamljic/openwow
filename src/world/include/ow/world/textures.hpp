#pragma once

// Bindless texture table for the world renderers. Every texture is loaded once (BLP → GPU;
// DXT uploaded as BC blocks) and gets a slot in one big descriptor array, which shaders index
// with a slot number from push constants. Set layout: binding 0 = sampler2D textures[kSlots]
// (partially bound, update-after-bind, so new textures can be added while frames are in flight).

#include "ow/formats/image.hpp"
#include "ow/gx/resources.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

// Path of the specular sibling of a texture: "X.blp" -> "X_s.blp" (the extension is matched
// case-insensitively, as MPQ paths are too; a path without ".blp" gets "_s.blp" appended).
std::string specularPath(std::string_view path);

// The BLP at `path` as a GPU image with all its mip levels: DXT ones as BC blocks, the others decoded
// to RGBA8. The upload is recorded into `uploader`: flush it before the image is sampled. The error
// says what went wrong ("not found", the parser's reason, ...), without the path.
std::expected<gx::Image, std::string> loadBlpImage(const gx::Device& device, const vfs::FileSystem& fs,
                                                   std::string_view path, gx::Uploader& uploader);

enum class SamplerMode : std::uint8_t {
    Repeat = 0,
    ClampS = 1, // clamp U, repeat V
    ClampT = 2, // repeat U, clamp V
    Clamp = 3,  // clamp both
};

class TextureCache {
public:
    static constexpr std::uint32_t kSlots = 4096;
    static constexpr std::uint32_t kFallbackSlot = 0; // 1x1 magenta: missing or broken textures

    // The fallback image in slot 0 is allocated and uploaded here, so a cache either exists with a
    // usable slot 0 or does not exist at all. The constructor this replaces logged and returned,
    // leaving the fallback that every lookup relies on unwritten (docs/ARCHITECTURE.md, error policy).
    [[nodiscard]] static std::expected<std::unique_ptr<TextureCache>, std::string> create(const gx::Device& device,
                                                                                          const vfs::FileSystem& fs);
    ~TextureCache();

    // Slot of the texture at `path` with `mode` addressing, loading it on first use. Uploads are
    // recorded into `uploader`: flush it before the slot is sampled. Never fails: problems log a
    // warning and return kFallbackSlot.
    std::uint32_t slot(std::string_view path, gx::Uploader& uploader, SamplerMode mode = SamplerMode::Repeat);
    // Slot of the specular sibling of the texture at `path`: the client loads "<name>_s.blp" instead
    // when the `specular` CVar is on (CMapArea_LoadTileTexture 0x007D6980) - the same RGB with the
    // specular mask in the alpha channel (docs/re/lighting.md). Falls back to the plain texture when
    // there is no _s sibling, which never shows on a playable 12340 map (T-0116, see the definition).
    std::uint32_t specularSlot(std::string_view path, gx::Uploader& uploader, SamplerMode mode = SamplerMode::Repeat);
    // Slot of a generated RGBA image (e.g. a composited character skin) cached under `key`; `make`
    // runs only on the first request. Mipmaps are box-filtered on the CPU.
    std::uint32_t slot(std::string_view key, const std::function<formats::Image()>& make, gx::Uploader& uploader,
                       SamplerMode mode = SamplerMode::Repeat);

    vk::DescriptorSetLayout layout() const { return *m_layout; }
    vk::DescriptorSet set() const { return *m_set; }
    std::size_t textureCount() const { return m_images.size(); }

private:
    TextureCache(const gx::Device& device, const vfs::FileSystem& fs) : m_device(device), m_fs(fs) {}
    std::uint32_t addSlot(const gx::Image& image, SamplerMode mode);
    const gx::Image* load(const std::string& key, gx::Uploader& uploader);
    std::uint32_t slotFor(const std::string& key, const gx::Image* image, SamplerMode mode);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    std::array<vk::raii::Sampler, 4> m_samplers{nullptr, nullptr, nullptr, nullptr};
    vk::raii::DescriptorSetLayout m_layout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    vk::raii::DescriptorSet m_set{nullptr};
    std::unordered_map<std::string, std::unique_ptr<gx::Image>> m_images; // key: lower-case path
    std::unordered_map<std::string, std::uint32_t> m_slots;               // key: path + '|' + mode
    std::uint32_t m_nextSlot = 0;
};

} // namespace ow::world
