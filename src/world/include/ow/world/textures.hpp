#pragma once

// BLP → GPU texture loading with a path cache. DXT textures are uploaded as BC blocks
// (no CPU decode); palettised/BGRA ones are decoded to RGBA8 per mip level.

#include "ow/gx/resources.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

class TextureCache {
public:
    TextureCache(const gx::Device& device, const vfs::FileSystem& fs) : m_device(device), m_fs(fs) {}

    // Returns the texture for an MPQ path, loading it on first use (uploads are recorded into
    // `uploader`; call uploader.flush() before sampling). Missing/broken files return a
    // shared 1x1 magenta texture so problems are visible but not fatal.
    const gx::Image& get(std::string_view path, gx::Uploader& uploader);

    std::size_t size() const { return m_textures.size(); }

private:
    const gx::Image& fallback(gx::Uploader& uploader);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    std::unordered_map<std::string, std::unique_ptr<gx::Image>> m_textures; // key: lower-case path
    std::unique_ptr<gx::Image> m_fallback;
};

} // namespace ow::world
