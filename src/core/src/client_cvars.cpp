/// @file client_cvars.cpp
/// Every CVar the client registers, with its default (orig: the 443 ConsoleVar_Register @ 0x00767FC0 call sites
/// in 43 init functions; docs/re/cvars.md): at start-up, or when the world is entered (docs/re/cvars.md
/// "When each is registered").

#include "ow/core/cvar.hpp"
#include "ow/core/strings.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace ow::core {

namespace {

struct ClientCVar {
    std::string_view name;
    std::string_view defaultValue;
    std::uint32_t flags;    // the call's third argument: the save group (bits 4-5), 0x40 hidden from GetCVar
    std::uint32_t function; // the function with the call site
};

// The functions that register their CVars only once the world is entered: at the original's glue screen every
// one of their CVars is unknown to GetCVar ("Couldn't find CVar named", probed T-0416), and every start-up
// function's CVars are known. Glue_EnterWorld (0x004D9BD0) registers gameTip and showGameTips when Enter World
// is pressed; the others run as the game UI and the world are made.
constexpr auto kWorldFunctions = std::to_array<std::uint32_t>({
    0x004D9BD0,
    0x0051D9B0,
    0x005238A0,
    0x0052A980,
    0x005E71A0,
    0x005FD910,
    0x006EC2C0,
    0x00715330,
    0x007460C0,
    0x00747860,
    0x007E2250,
    0x007E6150,
    0x007EA470,
    0x007EA5F0,
    0x007F2790,
});

// Call sites behind a test this install fails, so the client never registers them (unknown at the glue screen
// and in the world): converted (0x00401B60, only when 0x00422140 says so) and Sound_ChaosMode (0x004D1600, only
// when 0x0047B6F0(0x1B)).
constexpr auto kNeverRegistered = std::to_array<std::string_view>({"converted", "Sound_ChaosMode"});

// The 413 call sites whose default is a literal (re/scripts/extract_cvar_defaults.py).
constexpr auto kLiteralCVars = std::to_array<ClientCVar>({
#include "client_cvars.inc"
});

// The call sites that compute their default; the comment says from what. Hardware probes are answered
// with what openwow runs at, and noted so.
constexpr auto kComputedCVars = std::to_array<ClientCVar>({
    {.name = "serviceTypeFilter", .defaultValue = "3", .flags = 0x10, .function = 0x0051D9B0}, // "%d" of 3
    {.name = "cameraView", .defaultValue = "2", .flags = 0x10, .function = 0x005FD910},        // *0x00AD1B90
    {.name = "cameraViewBlendStyle", .defaultValue = "1", .flags = 0x10, .function = 0x005FD910},
    {.name = "cameraSmoothStyle", .defaultValue = "4", .flags = 0x10, .function = 0x005FD910}, // *0x00AD1C2C
    {.name = "cameraSmoothTrackingStyle", .defaultValue = "4", .flags = 0x10, .function = 0x005FD910},
    // The saved view's distance and pitch for the default view (the table at 0x00AD1BA8, row cameraView = 2).
    {.name = "cameraSavedDistance", .defaultValue = "5.55", .flags = 0x20, .function = 0x005FD910},
    {.name = "cameraSavedPitch", .defaultValue = "10.0", .flags = 0x20, .function = 0x005FD910},
    // 0x00401B60 formats the OS mouse speed ("%1.1f" of 0x00869630); openwow reads none: 1.0.
    {.name = "mouseSpeed", .defaultValue = "1.0", .flags = 0, .function = 0x00401B60},
    // 0x004D1600: 1 when the sound device has two or more outputs (0x0086B240); there is no sound device yet.
    {.name = "Sound_EnableDSPEffects", .defaultValue = "1", .flags = 0, .function = 0x004D1600},
    // The full-screen effects (0x007EA260, 0x007EA470, 0x007EA5F0, 0x008BFE80): 1 when the device supports them, as
    // ours does.
    {.name = "ffxDeath", .defaultValue = "1", .flags = 1, .function = 0x007EA260},
    {.name = "ffxNetherWorld", .defaultValue = "1", .flags = 1, .function = 0x007EA470},
    {.name = "ffxSpecial", .defaultValue = "1", .flags = 1, .function = 0x007EA5F0},
    {.name = "ffxGlow", .defaultValue = "1", .flags = 1, .function = 0x008BFE80},
    {.name = "gxMaximize", .defaultValue = "0", .flags = 3, .function = 0x0076A630}, // as gxWindow
    // 0x0076A630: "%d" of the device's caps (+0x50); the reference install's Config.wtf has 0.
    {.name = "gxFixLag", .defaultValue = "0", .flags = 3, .function = 0x0076A630},
    // Registered from code Ghidra has no function for (0x00404820..0x004048A2), so the generator misses them.
    {.name = "textureFilteringMode", .defaultValue = "1", .flags = 1, .function = 0x00404820},
    {.name = "UIFaster", .defaultValue = "3", .flags = 0, .function = 0x00404820},
    {.name = "textureCacheSize", .defaultValue = "32", .flags = 1, .function = 0x00404820},
});

// Registers one CVar as ConsoleVar_Register does: a new one takes the default as its value; one known only from
// Config.wtf keeps the file's value and gets the default, which its line did not set (0x007667B0 sets +0x40 only
// when it is empty); one registered already keeps both.
void registerOne(CVarRegistry& cvars, std::string_view name, std::string_view defaultValue, std::uint32_t flags) {
    const CVar* known = cvars.find(name);
    const bool fresh = known == nullptr;
    const bool fromConfig = known != nullptr && !known->findable();
    CVar& var = cvars.add(std::string(name), {}, CVarType::String, flags);
    if (fresh) {
        var.setRaw(defaultValue);
    }
    if (fresh || fromConfig) {
        var.setDefault(defaultValue);
    }
}

bool registeredWithWorld(const ClientCVar& c) { return std::ranges::contains(kWorldFunctions, c.function); }

void registerListed(CVarRegistry& cvars, bool world) {
    for (const auto& list : {std::span<const ClientCVar>(kLiteralCVars), std::span<const ClientCVar>(kComputedCVars)}) {
        for (const auto& c : list) {
            if (registeredWithWorld(c) == world && !std::ranges::contains(kNeverRegistered, c.name)) {
                registerOne(cvars, c.name, c.defaultValue, c.flags);
            }
        }
    }
}

// The defaults that depend on the locale (the client's own, its database locale g_dbLocale), registered with the
// world (0x0051D9B0).
void addLocaleCVars(CVarRegistry& cvars, std::string_view locale) {
    const auto set = [&](std::string_view name, std::string_view value, std::uint32_t flags) {
        registerOne(cvars, name, value, flags);
    };
    // 0x0051D9B0: "1" only in the Korean client (g_dbLocale 1).
    set("autoInteract", iequals(locale, "koKR") ? "1" : "0", 0x10);
    // 0x0051D9B0 (0x00BD08F8): a sitting player stands up to loot; without it ERR_LOOT_NOTSTANDING (0x0071B090).
    set("autoStand", "1", 0x10);
    // 0x0051D9B0: "0" for the locales 0x00635D90 numbers 2, 5 and 10 (the table at 0x00AD3028: enUS, koKR,
    // esMX), "1" for the others.
    const bool twelveHour = iequals(locale, "enUS") || iequals(locale, "koKR") || iequals(locale, "esMX");
    set("timeMgrUseMilitaryTime", twelveHour ? "0" : "1", 0x10);
    // 0x007F3A10: "%d" of the table at 0x00AF4E14 by g_dbLocale (2, 1, 2, 2, 1, 2, 2, 2, 2): 1 in koKR (1) and zhCN
    // (4). The callback 0x007F39B0 also uses the entry as the highest level.
    set("violenceLevel", iequals(locale, "koKR") || iequals(locale, "zhCN") ? "1" : "2", 0x10);
}

} // namespace

void registerClientCVars(CVarRegistry& cvars, std::string_view locale) {
    registerListed(cvars, false);
    // 0x0076A630: windowed ("1") only where g_dbLocale is 4 (zhCN).
    registerOne(cvars, "gxWindow", iequals(locale, "zhCN") ? "1" : "0", 3);
}

namespace {

// The camera's eight views (0x005FD910): "camera" + Distance/Pitch/Yaw + the view's suffix, hidden, saved per account
// (flags 0x50), with the defaults of the table at 0x00AD1BA8 (one row of three per view; the suffixes at 0x00AD1B54).
void addCameraViewCVars(CVarRegistry& cvars) {
    struct View {
        std::string_view suffix;
        std::array<std::string_view, 3> defaults; // distance, pitch, yaw
    };
    static constexpr std::array<View, 8> kViews{
        {
            {.suffix = "", .defaults = {"0.0", "0.0", "0.0"}},
            {.suffix = "A", .defaults = {"0.0", "0.0", "0.0"}},
            {.suffix = "B", .defaults = {"5.55", "10.0", "0.0"}},
            {.suffix = "C", .defaults = {"5.55", "20.0", "0.0"}},
            {.suffix = "D", .defaults = {"13.88", "30.0", "0.0"}},
            {.suffix = "E", .defaults = {"13.88", "10.0", "0.0"}},
            {.suffix = "Com", .defaults = {"0.0", "0.0", "0.0"}},
            {.suffix = "Barber Shop", .defaults = {"5.0", "10.0", "0.0"}},
        },
    };
    static constexpr std::array<std::string_view, 3> kKeys{"Distance", "Pitch", "Yaw"};
    for (const auto& view : kViews) {
        for (std::size_t k = 0; k < kKeys.size(); ++k) {
            registerOne(cvars, std::format("camera{}{}", kKeys.at(k), view.suffix), view.defaults.at(k), 0x50);
        }
    }
}

} // namespace

void registerWorldCVars(CVarRegistry& cvars, std::string_view locale) {
    addCameraViewCVars(cvars);
    registerListed(cvars, true);
    addLocaleCVars(cvars, locale);
}

} // namespace ow::core
