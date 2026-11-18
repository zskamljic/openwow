// With OW_TRACE_ENTITY_LIGHT set, logs the lighting method of map entities (game objects' M2s), 0x007C1150, called
// through each model's lighting callback 0x00780CD0 (docs/re/lighting.md "Game objects indoors"): the entity, its
// position (+0x6C), its link flags (+0x0C: 0x2 linked to an interior WMO group, 0x4 outside), +0x7C, the colours
// the link left (+0x84 ambient, +0x88 diffuse, BGRA) and the diffuse scale (+0x8C). One line per entity whenever any
// of them changes (T-0471).

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace owhook {
namespace {

// void __thiscall CMapEntity_Light(CMapEntity* this, CM2Model* model) (0x007C1150)
using LightFn = void(__fastcall*)(void* self, void* edx, void* model);
LightFn s_light = nullptr;

struct Seen {
    std::uint32_t flags = 0, flags7c = 0, ambient = 0, diffuse = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f, scale = 0.0f;
    bool operator==(const Seen&) const = default;
};
std::unordered_map<const void*, Seen> s_seen; // main thread only (the render loop)

template <typename T>
T at(const void* p, std::size_t offset) {
    T v{};
    std::memcpy(&v, static_cast<const std::uint8_t*>(p) + offset, sizeof v);
    return v;
}

void __fastcall light(void* self, void* edx, void* model) {
    s_light(self, edx, model);
    const Seen now{.flags = at<std::uint32_t>(self, 0x0C),
                   .flags7c = at<std::uint32_t>(self, 0x7C),
                   .ambient = at<std::uint32_t>(self, 0x84),
                   .diffuse = at<std::uint32_t>(self, 0x88),
                   .x = at<float>(self, 0x60),
                   .y = at<float>(self, 0x64),
                   .z = at<float>(self, 0x68),
                   .scale = at<float>(self, 0x8C)};
    auto [it, inserted] = s_seen.try_emplace(self, now);
    if (!inserted && it->second == now) {
        return;
    }
    it->second = now;
    // The light set the method added to (0x00834D90 sums the ambient at +0x54): what the model is lit with so far.
    std::array<float, 32> set{};
    std::memcpy(set.data(), model, sizeof set);
    log::print("elight {} at ({:.2f} {:.2f} {:.2f}) flags={:#x} f7c={:#x} ambient={:08X} diffuse={:08X} scale={:.3f} "
               "set+0x54=({:.3f} {:.3f} {:.3f}) set[0..20]={:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} "
               "{:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f}",
               self, now.x, now.y, now.z, now.flags, now.flags7c, now.ambient, now.diffuse, now.scale, set[21],
               set[22], set[23], set[0], set[1], set[2], set[3], set[4], set[5], set[6], set[7], set[8], set[9],
               set[10], set[11], set[12], set[13], set[14], set[15], set[16], set[17], set[18], set[19], set[20]);
}

// The object entities' lighting (vtable 0x00A3FD90 slot 1, 0x007C1730): every CGObject_C's model goes through it
// (CGObject_C_SetModel -> 0x00782350). Ambient +0x84 (its target +0xC0), diffuse +0x88, scale +0x8C, +0x30.
LightFn s_objectLight = nullptr;
std::unordered_map<const void*, std::array<std::uint32_t, 8>> s_objectSeen;

void __fastcall objectLight(void* self, void* edx, void* set) {
    s_objectLight(self, edx, set);
    const std::array<std::uint32_t, 8> now{at<std::uint32_t>(self, 0x0C), at<std::uint32_t>(self, 0x7C),
                                           at<std::uint32_t>(self, 0x84), at<std::uint32_t>(self, 0xC0),
                                           at<std::uint32_t>(self, 0x88), at<std::uint32_t>(self, 0x8C),
                                           at<std::uint32_t>(self, 0x30), 0};
    auto [it, inserted] = s_objectSeen.try_emplace(self, now);
    if (!inserted && it->second == now) {
        return;
    }
    it->second = now;
    std::array<float, 3> ambient{};
    std::memcpy(ambient.data(), static_cast<const std::uint8_t*>(set) + 0x54, sizeof ambient);
    log::print("olight {} at ({:.2f} {:.2f} {:.2f}) flags={:#x} f7c={:#x} ambient={:08X} target={:08X} diffuse={:08X} "
               "scale={:.3f} t30={:#x} set+0x54=({:.3f} {:.3f} {:.3f})",
               self, at<float>(self, 0x6C), at<float>(self, 0x70), at<float>(self, 0x74), now[0], now[1], now[2],
               now[3], now[4], at<float>(self, 0x8C), now[6], ambient[0], ambient[1], ambient[2]);
}

} // namespace

bool installLightingHooks() {
    if (std::getenv("OW_TRACE_ENTITY_LIGHT") == nullptr) return true;
    return hooks::attach("CMapEntity_Light", 0x007C1150, &light, &s_light) &&
           hooks::attach("CMapObjectEntity_Light", 0x007C1730, &objectLight, &s_objectLight);
}

} // namespace owhook
