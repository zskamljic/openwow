#include "ow/app/icons.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/textures.hpp"

namespace ow::app {

ui::ImageId IconCache::get(std::string_view path) {
    if (path.empty()) {
        return 0;
    }
    // The client loads the BLP for a ".tga" too (FrameXML's QuestPOI and WatchFrame name "....tga" files).
    if (core::iendsWith(path, ".blp") || core::iendsWith(path, ".tga")) {
        path.remove_suffix(4);
    }
    if (const auto it = m_ids.find(path); it != m_ids.end()) {
        return it->second;
    }
    std::string key = core::toLowerAscii(path) + ".blp";
    ui::ImageId id = 0;
    gx::Uploader uploader(m_device);
    if (auto image = world::loadBlpImage(m_device, m_fs, key, uploader); !image) {
        log::warn("icons: {}: {}", key, image.error());
    } else {
        uploader.flush(); // before the end() that draws it
        if (auto added = m_draw.addImage(std::move(*image))) {
            id = *added;
        } else {
            log::warn("icons: {}: {}", key, added.error());
        }
    }
    m_ids.emplace(std::string(path), id);
    return id;
}

} // namespace ow::app
