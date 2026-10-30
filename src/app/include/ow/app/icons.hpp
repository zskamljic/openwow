#pragma once

// The interim HUD's icons (T-0148): an `Interface\Icons\*.blp` (SpellIcon.dbc's path, which has no
// extension) loaded the first time it is asked for and kept in the 2D layer as an image. A path
// that cannot be loaded is remembered as 0, so it is tried once and the caller draws its fallback.

#include "ow/core/strings.hpp"
#include "ow/ui/draw2d.hpp"

#include <string>
#include <string_view>
#include <unordered_map>

namespace ow::gx {
class Device;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::app {

class IconCache {
public:
    // All three are non-owning and must outlive the cache.
    IconCache(const gx::Device& device, const vfs::FileSystem& fs, ui::Draw2d& draw)
        : m_device(device), m_fs(fs), m_draw(draw) {}

    // The image for `path` ("Interface\\Icons\\Spell_Fire_FlameBolt"), or 0 when there is none. The
    // first request reads, uploads and waits for the upload, so it may be made between begin() and end().
    ui::ImageId get(std::string_view path);

private:
    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    ui::Draw2d& m_draw;
    // By path without ".blp", any case, so that a lookup builds no key.
    std::unordered_map<std::string, ui::ImageId, core::CaseInsensitiveHash, core::CaseInsensitiveEqual> m_ids;
};

} // namespace ow::app
