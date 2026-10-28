#include "ow/app/icons.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/textures.hpp"

namespace ow::app {

ui::ImageId IconCache::get(std::string_view path) {
    if (path.empty()) return 0;
    std::string key = core::toLowerAscii(path);
    if (!key.ends_with(".blp")) key += ".blp";
    if (const auto it = m_ids.find(key); it != m_ids.end()) return it->second;
    ui::ImageId id = 0;
    gx::Uploader uploader(m_device);
    if (auto image = world::loadBlpImage(m_device, m_fs, key, uploader); !image) {
        log::warn("icons: {}: {}", key, image.error());
    } else {
        uploader.flush(); // before the end() that draws it
        if (auto added = m_draw.addImage(std::move(*image)))
            id = *added;
        else
            log::warn("icons: {}: {}", key, added.error());
    }
    m_ids.emplace(std::move(key), id);
    return id;
}

} // namespace ow::app
