/// @file client_cvars.cpp
/// Every CVar the client registers at start-up, with its default (orig: the 443 ConsoleVar_Register
/// @ 0x00767FC0 call sites in 43 init functions; docs/re/cvars.md).

#include "ow/core/cvar.hpp"
#include "ow/core/strings.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ow::core {

namespace {

struct ClientCVar {
    std::string_view name;
    std::string_view defaultValue;
    std::uint32_t flags; // the call's third argument: the save group (bits 4-5), 0x40 hidden from GetCVar
};

// The 413 call sites whose default is a literal (re/scripts/extract_cvar_defaults.py).
constexpr auto kLiteralCVars = std::to_array<ClientCVar>({
#include "client_cvars.inc"
});

// The call sites that compute their default; the comment says from what. Hardware probes are answered
// with what openwow runs at, and noted so.
constexpr auto kComputedCVars = std::to_array<ClientCVar>({
    {.name = "serviceTypeFilter", .defaultValue = "3", .flags = 0x10}, // 0x0051D9B0: "%d" of 3
    {.name = "cameraView", .defaultValue = "2", .flags = 0x10},        // 0x005FD910: *0x00AD1B90
    {.name = "cameraViewBlendStyle", .defaultValue = "1", .flags = 0x10},
    {.name = "cameraSmoothStyle", .defaultValue = "4", .flags = 0x10}, // *0x00AD1C2C
    {.name = "cameraSmoothTrackingStyle", .defaultValue = "4", .flags = 0x10},
    // The saved view's distance and pitch for the default view (the table at 0x00AD1BA8, row cameraView = 2).
    {.name = "cameraSavedDistance", .defaultValue = "5.55", .flags = 0x20},
    {.name = "cameraSavedPitch", .defaultValue = "10.0", .flags = 0x20},
    // 0x00401B60 formats the OS mouse speed ("%1.1f" of 0x00869630); openwow reads none: 1.0.
    {.name = "mouseSpeed", .defaultValue = "1.0", .flags = 0},
    // 0x004D1600: 1 when the sound device has two or more outputs (0x0086B240); there is no sound device yet.
    {.name = "Sound_EnableDSPEffects", .defaultValue = "1", .flags = 0},
    // The full-screen effects (0x007EA260, 0x007EA470, 0x007EA5F0, 0x008BFE80): 1 when the device supports them, as
    // ours does.
    {.name = "ffxDeath", .defaultValue = "1", .flags = 1},
    {.name = "ffxNetherWorld", .defaultValue = "1", .flags = 1},
    {.name = "ffxSpecial", .defaultValue = "1", .flags = 1},
    {.name = "ffxGlow", .defaultValue = "1", .flags = 1},
    {.name = "gxMaximize", .defaultValue = "0", .flags = 3}, // 0x0076A630, as gxWindow
    // 0x0076A630: "%d" of the device's caps (+0x50); the reference install's Config.wtf has 0.
    {.name = "gxFixLag", .defaultValue = "0", .flags = 3},
    // Registered from code Ghidra has no function for (0x00404820..0x004048A2), so the generator misses them.
    {.name = "textureFilteringMode", .defaultValue = "1", .flags = 1},
    {.name = "UIFaster", .defaultValue = "3", .flags = 0},
    {.name = "textureCacheSize", .defaultValue = "32", .flags = 1},
});

// The defaults that depend on the locale (the client's own, its database locale g_dbLocale).
void addLocaleCVars(CVarRegistry& cvars, std::string_view locale) {
    const auto set = [&](std::string_view name, std::string_view value, std::uint32_t flags) {
        CVar& var = cvars.add(std::string(name), {}, CVarType::String, flags);
        var.setRaw(value);
        var.setDefault(value);
    };
    // 0x0051D9B0: "1" only in the Korean client (g_dbLocale 1).
    set("autoInteract", iequals(locale, "koKR") ? "1" : "0", 0x10);
    // 0x0051D9B0 (0x00BD08F8): a sitting player stands up to loot; without it ERR_LOOT_NOTSTANDING (0x0071B090).
    set("autoStand", "1", 0x10);
    // 0x0051D9B0: "0" for the locales 0x00635D90 numbers 2, 5 and 10 (the table at 0x00AD3028: enUS, koKR,
    // esMX), "1" for the others.
    const bool twelveHour = iequals(locale, "enUS") || iequals(locale, "koKR") || iequals(locale, "esMX");
    set("timeMgrUseMilitaryTime", twelveHour ? "0" : "1", 0x10);
    // 0x007F3A10: "%d" of the table at 0x00AF4E14 by g_dbLocale (2, 1, 2, 2, ...): 1 only in koKR.
    set("violenceLevel", iequals(locale, "koKR") ? "1" : "2", 0x10);
    // 0x0076A630: windowed ("1") only where g_dbLocale is 4 (zhCN).
    set("gxWindow", iequals(locale, "zhCN") ? "1" : "0", 3);
}

} // namespace

void registerClientCVars(CVarRegistry& cvars, std::string_view locale) {
    for (const auto& list : {std::span<const ClientCVar>(kLiteralCVars), std::span<const ClientCVar>(kComputedCVars)}) {
        for (const auto& c : list) {
            // A name registered twice keeps the value it already has (CVarRegistry::add).
            const bool known = cvars.contains(c.name);
            CVar& var = cvars.add(std::string(c.name), {}, CVarType::String, c.flags);
            if (!known) {
                var.setRaw(c.defaultValue);
                var.setDefault(c.defaultValue);
            }
        }
    }
    addLocaleCVars(cvars, locale);
}

} // namespace ow::core
