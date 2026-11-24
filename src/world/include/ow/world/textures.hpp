#pragma once

// Bindless texture table for the world renderers. Every texture is loaded once (BLP → GPU;
// DXT uploaded as BC blocks) and gets a slot in one big descriptor array, which shaders index
// with a slot number from push constants. Set layout: binding 0 = sampler2D textures[kSlots]
// (partially bound, update-after-bind, so new textures can be added while frames are in flight).

#include "ow/core/function_ref.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/image.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/residency.hpp"
#include "ow/world/texture_ref.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

struct TileAssets;
class ResidentKeys;

// Path of the specular sibling of a texture: "X.blp" -> "X_s.blp" (the extension is matched
// case-insensitively, as MPQ paths are too; a path without ".blp" gets "_s.blp" appended).
std::string specularPath(std::string_view path);

// Pure helpers of the texture loader, which the tests call without a GPU (T-0175).
namespace detail {

// BC format for a DXT-encoded BLP, or Undefined if it must be decoded on the CPU.
vk::Format bcFormat(const formats::BlpFile& blp);

} // namespace detail

// A BLP's mip levels as the GPU takes them: DXT ones as BC blocks, the others decoded to RGBA8. CPU only,
// so the streaming thread can decode a tile's textures (T-0202).
struct DecodedTexture {
    vk::Format format = vk::Format::eUndefined;
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> data;
    std::vector<gx::Uploader::Region> regions; // one per mip level, into `data`
};
// The error says what went wrong ("not found", the parser's reason, ...), without the path.
std::expected<DecodedTexture, std::string> decodeBlp(const vfs::FileSystem& fs, std::string_view path);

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
    // With fewer free slots than this, idle slots go as soon as no frame in flight can use them.
    static constexpr std::uint32_t kLowWater = 256;

    // The fallback image in slot 0 is allocated and uploaded here, so a cache either exists with a
    // usable slot 0 or does not exist at all. The constructor this replaces logged and returned,
    // leaving the fallback that every lookup relies on unwritten (docs/ARCHITECTURE.md, error policy).
    [[nodiscard]] static std::expected<std::unique_ptr<TextureCache>, std::string> create(const gx::Device& device,
                                                                                          const vfs::FileSystem& fs);
    // Every TextureRef must be gone by now: World destroys its renderers first.
    ~TextureCache();
    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;
    TextureCache(TextureCache&&) = delete;
    TextureCache& operator=(TextureCache&&) = delete;

    // The texture at `path` with `mode` addressing, loading it on first use. Uploads are recorded into
    // `uploader`: flush it before the slot is sampled. Never fails: problems log a warning and give
    // kFallbackSlot.
    TextureRef acquire(std::string_view path, gx::Uploader& uploader, SamplerMode mode = SamplerMode::Repeat);
    // The specular sibling of the texture at `path`: the client loads "<name>_s.blp" instead
    // when the `specular` CVar is on (CMapArea_LoadTileTexture 0x007D6980) - the same RGB with the
    // specular mask in the alpha channel (docs/re/lighting.md). Falls back to the plain texture when
    // there is no _s sibling, which never shows on a playable 12340 map (T-0116, see the definition).
    TextureRef acquireSpecular(std::string_view path, gx::Uploader& uploader, SamplerMode mode = SamplerMode::Repeat);
    // A generated RGBA image (e.g. a composited character skin) cached under `key`; `make` runs only
    // when it is not loaded. Mipmaps are box-filtered on the CPU.
    TextureRef acquire(std::string_view key, core::FunctionRef<formats::Image()> make, gx::Uploader& uploader,
                       SamplerMode mode = SamplerMode::Repeat);

    // Once per frame: frees the slots idle past their grace period (or, low on slots, the oldest idle
    // ones the GPU is done with) and their images.
    void collect();

    // While a tile is added: textures its streaming thread decoded, taken instead of decoding them again.
    void setAssets(TileAssets* assets) { m_assets = assets; }
    // Told which images are loaded, so the streaming thread skips them.
    void setResidentKeys(ResidentKeys* keys) { m_resident = keys; }

    vk::DescriptorSetLayout layout() const { return *m_layout; }
    vk::DescriptorSet set() const { return *m_set; }
    std::size_t textureCount() const { return m_images.size(); }
    // Slots held or idle, the fallback included.
    std::size_t slotCount() const { return m_nextSlot - m_free.size(); }

private:
    friend class TextureRef;
    struct Image {
        std::unique_ptr<gx::Image> image;
        std::uint32_t slots = 0; // slots showing it (one per sampler mode)
    };
    struct Slot {
        std::string key, imageKey; // m_slots' and m_images' keys
    };
    TextureCache(const gx::Device& device, const vfs::FileSystem& fs) : m_device(device), m_fs(fs) {}
    void writeSlot(std::uint32_t slot, const gx::Image& image, SamplerMode mode);
    const gx::Image* load(const std::string& key, gx::Uploader& uploader);
    TextureRef find(const std::string& slotKey);
    TextureRef slotFor(const std::string& slotKey, const std::string& imageKey, SamplerMode mode);
    void release(std::uint32_t slot);
    void freeSlot(std::uint32_t slot);
    void collect(std::size_t pressure);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    std::array<vk::raii::Sampler, 4> m_samplers{nullptr, nullptr, nullptr, nullptr};
    vk::raii::DescriptorSetLayout m_layout{nullptr};
    vk::raii::DescriptorPool m_pool{nullptr};
    vk::raii::DescriptorSet m_set{nullptr};
    std::unordered_map<std::string, Image> m_images;        // key: lower-case path, or "generated:" + key
    std::unordered_map<std::string, std::uint32_t> m_slots; // key: image key + '|' + mode; failures map to 0
    std::vector<Slot> m_slotKeys;                           // by slot
    std::vector<std::uint32_t> m_free;                      // freed slots, reused before new ones
    Residency<std::uint32_t> m_residency;                   // which slots are held
    std::uint32_t m_nextSlot = 0;
    TileAssets* m_assets = nullptr;
    ResidentKeys* m_resident = nullptr;
};

} // namespace ow::world
