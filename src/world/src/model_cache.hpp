#pragma once

// The collect step the two model renderers share (M2Renderer::collect, WmoRenderer::collect; T-0249): the models
// their Residency lets go at the device's frame leave the cache - no frame in flight draws them any more - and the
// keys streaming sees as loaded. Both renderers befriend it; it reads their m_residency, m_models, m_resident and
// m_device.

#include "ow/core/log.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/world/model_prep.hpp"
#include "ow/world/residency.hpp"

#include <string_view>

namespace ow::world {

template <class Model> Model* failModelLoad(ResidentKeys* resident, const std::string& key) {
    if (resident != nullptr) {
        resident->fail(key);
    }
    return nullptr;
}

template <class Renderer> void collectIdleModels(Renderer& r, std::string_view what) {
    const auto keys = r.m_residency.collect(r.m_device.frame(), gx::Renderer::kFramesInFlight, kIdleGraceFrames);
    for (const auto& key : keys) {
        r.m_models.erase(key);
        if (r.m_resident != nullptr) {
            r.m_resident->remove(key);
        }
    }
    if (!keys.empty()) {
        log::debug("{}: freed {} models, {} cached", what, keys.size(), r.m_models.size());
    }
}

} // namespace ow::world
