#include "ow/app/options.hpp"

#include "ow/app/frame_clock.hpp"
#include "ow/core/args.hpp"
#include "ow/core/log.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <format>
#include <print>
#include <ranges>
#include <tuple>

namespace ow::app {

int usage() {
    std::println(
        stderr,
        "usage: openwow [--validate|--no-validate] [--novsync] [--max-fps N] [--max-fps-bk N] [--no-glow] [--frames N] "
        "[--no-input|--input] "
        "[--screenshot out.ppm] "
        "[--stats] [--fly "
        "SPEED]\n"
        "               [--frame-ms N] [--size WxH] [-v] [--client DIR] [--glue-type TEXT]\n"
        "               [--interim-hud]\n"
        "               [--map NAME --pos X Y Z [--yaw DEG] [--pitch DEG] [--fov DEG] [--radius N] [--time HH:MM]\n"
        "                [--ground-density 0|16..256] [--ground-dist YARDS] [--no-specular]\n"
        "                [--character RACE,GENDER,SKIN,FACE,HAIR,HAIRCOLOR,FACIAL [--equip SLOT,DISPLAYID ...]\n"
        "                 | --creature DISPLAYID]\n"
        "                [--unit-at X Y Z ORIENTATION_DEG] [--unit-anim ANIMATIONDATA_ID] [--player [--autorun] "
        "[--autojump] [--autosink] "
        "[--autorun-delay S] [--keys \"T+KEY T-KEY ...\"]]]\n"
        "               [--login USER:PASS [--server HOST[:PORT]] [--realm NAME] [--char NAME] [--capture FILE.owpk]\n"
        "                [--tab-after S]] [--attack-after S] [--release-after S] [--sit-after S] [--face DEG]\n"
        "               [--cast-spell-after S SPELL] [--pet-action-after S SLOT] [--click-after S X Y]\n"
        "               [--right-click-after S X Y] [--hover-after S X Y]\n"
        "               [--press-key-after S KEY] [--type-after S TEXT] [--lua-after S CODE] [--interact-after S "
        "NAME]\n"
        "               [--cast-every S [--cast-slot 1..12]] [--shot-every N]\n"
        "               [--say TEXT] [--yell TEXT] [--whisper NAME TEXT]\n"
        "               [--camera-pitch DEG] [--camera-distance N] [--eye-height N]\n"
        "               [--bootstrap]\n"
        "with none of --map, --login or --bootstrap, openwow shows the GlueXML login and character screens and\n"
        "plays the character you pick (--server, --realm and --char say where; --glue-type types into the login\n"
        "screen for captures). --bootstrap draws the gx test triangle and needs no client data.");
    return 2;
}

namespace {

// Each group returns whether it knew the option `a`.

bool windowOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a == "--validate") {
        o.renderer.device.validation = true;
    } else if (a == "--no-validate") {
        o.renderer.device.validation = false;
    } else if (a == "--novsync") {
        o.renderer.vsync = false;
    } else if (a == "--no-glow") { // the original's ffxGlow 0
        o.renderer.glow = false;
    } else if (a == "--max-fps") {
        o.maxFps = static_cast<unsigned>(args.asUInt());
    } else if (a == "--max-fps-bk") { // in the background (no keyboard focus, covered or minimised)
        o.maxFpsBk = static_cast<unsigned>(args.asUInt());
    } else if (a == "--no-input") {
        o.noInput = true;
    } else if (a == "--input") {
        o.noInput = false;
    } else if (a == "--frames") {
        o.maxFrames = args.asUInt();
    } else if (a == "--frame-ms") { // a synthetic clock: exactly N ms per frame, for reproducible captures
        o.frameMs = args.asFloat();
    } else if (a == "--shot-every") { // with --screenshot: a numbered one every N frames as well
        o.shotEvery = args.asUInt();
    } else if (a == "--screenshot") {
        o.screenshot = args.text();
    } else if (a == "--size") {
        if (const auto size = args.asSize()) {
            o.width = size->first;
            o.height = size->second;
        }
    } else if (a == "--stats") {
        o.stats = true;
    } else if (a == "--bootstrap") { // the gx test triangle, no map
        o.bootstrap = true;
    } else if (a == "--glue") { // the GlueXML screens even with --login (the default without, T-0361)
        o.glue = true;
    } else if (a == "--glue-type") { // typed into the glue login screen once it shows: text, {TAB}, {ENTER}, ...
        o.glueType = args.text();
    } else if (a == "--interim-hud") { // the interim HUD drawn in the world instead of FrameXML (T-0326)
        o.interimHud = true;
    } else if (a == "-v") {
        log::setLevel(log::Level::Debug);
    } else {
        return false;
    }
    return true;
}

// The player camera's view, for comparing ours with the original's at one spot (T-0214).
bool cameraOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a == "--camera-pitch") {
        o.cameraPitch = args.asFloat();
    } else if (a == "--camera-distance") {
        o.cameraDistance = args.asFloat();
    } else if (a == "--eye-height") {
        o.eyeHeight = args.asFloat();
    } else {
        return false;
    }
    return true;
}

bool worldOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a == "--client") {
        o.clientDir = args.text();
    } else if (a == "--map") {
        o.mapName = args.text();
    } else if (a == "--pos") {
        o.camera.position.x = args.asDouble();
        o.camera.position.y = args.asDouble();
        o.camera.position.z = args.asDouble();
    } else if (a == "--yaw") {
        o.camera.yaw = glm::radians(args.asFloat());
    } else if (a == "--pitch") {
        o.camera.pitch = glm::radians(args.asFloat());
    } else if (a == "--fov") { // vertical; the original's default is about 54° (measured at 1920x1200)
        o.camera.fovY = glm::radians(args.asFloat());
    } else if (a == "--radius") {
        o.radius = args.asInt32();
    } else if (a == "--time") { // HH:MM
        if (const auto clock = args.asClock()) {
            o.timeOfDay = static_cast<float>(clock->first * 60 + clock->second) / 1440.0f;
        }
    } else if (a == "--ground-density") {
        o.groundDensity = static_cast<std::uint32_t>(args.asUInt(o.groundDensity));
    } else if (a == "--ground-dist") {
        o.groundDistance = args.asFloat(o.groundDistance);
    } else if (a == "--no-specular") { // the original's `specular 0`
        o.specular = false;
    } else if (a == "--fly") {
        o.flySpeed = args.asFloat();
    } else {
        return false;
    }
    return true;
}

bool unitOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a == "--character") { // race,gender,skin,face,hairStyle,hairColor,facialHair
        if (const auto v = args.asUIntList(7)) {
            const auto b = [&](std::size_t i) { return static_cast<std::uint8_t>((*v)[i]); };
            o.character = world::CharacterAppearance{
                .race = b(0),
                .gender = b(1),
                .skin = b(2),
                .face = b(3),
                .hairStyle = b(4),
                .hairColor = b(5),
                .facialHair = b(6),
            };
        }
    } else if (a == "--equip") { // equipment slot (0 head .. 18 tabard), ItemDisplayInfo id
        if (const auto v = args.asUIntList(2)) {
            if ((*v)[0] < o.equipment.displayIds.size()) {
                o.equipment.displayIds[(*v)[0]] = (*v)[1];
            } else {
                args.fail("equipment slot must be 0..18");
            }
        }
    } else if (a == "--creature") {
        o.creatureDisplay = static_cast<std::uint32_t>(args.asUInt());
    } else if (a == "--player") {
        o.playerMode = true;
    } else if (a == "--face") { // point the character somewhere once, degrees
        o.face = args.asFloat();
    } else if (a == "--unit-at") { // x y z orientation(deg)
        glm::dvec4 at;
        for (int k = 0; k < 4; ++k) {
            at[k] = args.asDouble();
        }
        o.unitAt = at;
    } else if (a == "--unit-anim") {
        o.unitAnimation = static_cast<std::uint16_t>(args.asUInt());
    } else {
        return false;
    }
    return true;
}

// The unattended-run script: what the character does on its own, and when.
bool scriptOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a == "--autorun") {
        o.autorun = true;
    } else if (a == "--autojump") {
        o.autojump = true;
    } else if (a == "--autosink") {
        o.autosink = true;
    } else if (a == "--autorun-delay") {
        o.autoDelay = args.asFloat();
    } else if (a == "--keys") {
        if (auto script = parseKeyScript(args.text())) {
            o.keyScript = std::move(*script);
        } else {
            args.fail(script.error());
        }
    } else if (a == "--tab-after") {
        o.tabs.push_back(args.asFloat());
    } else if (a == "--attack-after") {
        o.attacks.push_back(args.asFloat());
    } else if (a == "--interact-after") { // right-click the nearest unit with that name once (talk to an NPC, T-0334)
        const float at = args.asFloat();
        o.interacts.push_back(Timed<std::string>{.after = at, .what = args.text()});
    } else if (a == "--loot-after") { // right-click the nearest corpse to loot or skin (unattended)
        o.loots.push_back(args.asFloat());
    } else if (a == "--cast-every") { // press an action key every S seconds, facing the target (unattended)
        o.castEvery = args.asFloat();
    } else if (a == "--cast-slot") {
        o.castSlot = std::clamp(args.asInt32(), 1, 12);
    } else if (a == "--sit-after") { // sit down after S seconds (the X key, unattended)
        o.sitAfter = args.asFloat();
    } else if (a == "--release-after") { // release the spirit after S seconds (the R key, unattended)
        o.releaseAfter = args.asFloat();
    } else {
        return false;
    }
    return true;
}

// The one-shot scripted actions, each with the time it happens at.
bool actionOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a == "--command-after") { // say a line once after S seconds (a GM command in a scripted test)
        const float at = args.asFloat();
        o.commandAfter = Timed<std::string>{.after = at, .what = args.text()};
    } else if (a == "--cast-spell-after") { // cast a spell once that is not on the bar (the spellbook, unattended)
        const float at = args.asFloat();
        o.castSpell = Timed<std::uint32_t>{.after = at, .what = static_cast<std::uint32_t>(args.asUInt())};
    } else if (a == "--right-click-after") { // a right click once at fractions of the window (unattended)
        const float at = args.asFloat();
        const float x = args.asFloat();
        o.rightClicks.push_back(Timed<glm::vec2>{.after = at, .what = glm::vec2(x, args.asFloat())});
    } else if (a == "--hover-after") { // the mouse moved once to fractions of the window, no click (unattended)
        const float at = args.asFloat();
        const float x = args.asFloat();
        o.hovers.push_back(Timed<glm::vec2>{.after = at, .what = glm::vec2(x, args.asFloat())});
    } else if (a == "--click-after") { // a left click once at fractions of the window (unattended)
        const float at = args.asFloat();
        const float x = args.asFloat();
        o.clicks.push_back(Timed<glm::vec2>{.after = at, .what = glm::vec2(x, args.asFloat())});
    } else if (a == "--press-key-after") { // a key pressed and released once (unattended; through the bindings)
        const float at = args.asFloat();
        o.keyPresses.push_back(Timed<std::string>{.after = at, .what = args.text()});
    } else if (a == "--lua-after") { // Lua run once in the game UI (unattended checks; print goes to stdout, T-0333)
        const float at = args.asFloat();
        o.luaRuns.push_back(Timed<std::string>{.after = at, .what = args.text()});
    } else if (a == "--type-after") { // text typed once into the edit box with the focus (unattended chat, T-0329)
        const float at = args.asFloat();
        o.typed.push_back(Timed<std::string>{.after = at, .what = args.text()});
    } else if (a == "--pet-action-after") { // press a pet bar slot once (Ctrl+1..0, unattended)
        const float at = args.asFloat();
        o.petAction = Timed<int>{.after = at, .what = std::clamp(args.asInt32(), 1, 10)};
    } else if (a == "--set-action") {
        const auto slot = static_cast<std::uint8_t>(std::min<std::uint64_t>(args.asUInt(), 143));
        const auto type = static_cast<std::uint32_t>(args.asUInt() & 0xFFu);
        const auto id = static_cast<std::uint32_t>(args.asUInt() & 0xFFFFFFu);
        o.setAction = std::pair{slot, (type << 24) | id};
    } else if (a == "--say") { // the chat box without a keyboard, for unattended runs
        o.sayText = args.text();
    } else if (a == "--yell") {
        o.yellText = args.text();
    } else if (a == "--whisper") {
        o.whisperTo.first = args.text();
        o.whisperTo.second = args.text();
    } else {
        return false;
    }
    return true;
}

bool loginOption(std::string_view a, core::ArgParser& args, Options& o) {
    if (a != "--login" && a != "--server" && a != "--realm" && a != "--char" && a != "--capture") {
        return false;
    }
    auto& login = o.login ? *o.login : o.login.emplace();
    if (a == "--login") {
        const auto credentials = args.text();
        const auto colon = credentials.find(':');
        if (colon == std::string::npos) {
            args.fail("expected USER:PASSWORD");
            return true;
        }
        login.user = credentials.substr(0, colon);
        login.password = credentials.substr(colon + 1);
    } else if (a == "--server") {
        if (const auto server = args.asHostPort(login.port)) {
            std::tie(login.host, login.port) = *server;
        }
    } else if (a == "--realm") {
        login.realm = args.text();
    } else if (a == "--char") {
        login.character = args.text();
    } else {
        login.capturePath = args.text();
    }
    return true;
}

} // namespace

// A bad number used to reach std::stoi, which threw std::invalid_argument straight out of main;
// now the first problem is reported once, after the loop.
std::expected<std::vector<KeyEvent>, std::string> parseKeyScript(std::string_view text) {
    static constexpr std::array kKeys{
        "forward", "backward", "turnleft", "turnright", "strafeleft", "straferight", "jump", "sink", "walk",
    };
    std::vector<KeyEvent> out;
    for (const auto word : text | std::views::split(' ')) {
        const std::string_view w(word.begin(), word.end());
        if (w.empty()) {
            continue;
        }
        const auto sign = w.find_first_of("+-");
        if (sign == std::string_view::npos || sign == 0) {
            return std::unexpected(std::format("--keys: '{}' is not T+KEY or T-KEY", w));
        }
        KeyEvent e;
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage) from_chars takes the end, no terminator needed
        const std::string_view time = w.substr(0, sign);
        const auto [end, ec] = std::from_chars(time.begin(), time.end(), e.time);
        if (ec != std::errc{} || end != time.end() || e.time < 0.0f) {
            return std::unexpected(std::format("--keys: bad time in '{}'", w));
        }
        e.down = w[sign] == '+';
        e.key = std::string(w.substr(sign + 1));
        if (std::ranges::find(kKeys, e.key) == kKeys.end()) {
            return std::unexpected(std::format("--keys: unknown key '{}'", e.key));
        }
        out.push_back(std::move(e));
    }
    std::ranges::stable_sort(out, {}, &KeyEvent::time);
    return out;
}

std::expected<Options, std::string> parseOptions(int argc, char* const* argv) {
    Options o;
    // NOLINTNEXTLINE(concurrency-mt-unsafe) read once at startup, before any thread
    const char* clientDir = std::getenv("OPENWOW_CLIENT_DIR");
    o.clientDir = clientDir != nullptr ? clientDir : "";
#ifndef NDEBUG
    o.renderer.device.validation = true;
#endif

    core::ArgParser args(argc, argv);
    while (args.next() && !args.failed()) {
        const auto a = args.flag();
        if (!windowOption(a, args, o) && !worldOption(a, args, o) && !cameraOption(a, args, o) &&
            !unitOption(a, args, o) && !scriptOption(a, args, o) && !actionOption(a, args, o) &&
            !loginOption(a, args, o)) {
            args.fail("unknown option");
        }
    }

    // Report once, after the loop, so the message names the first thing the user got wrong.
    if (args.failed()) {
        return std::unexpected(args.what());
    }
    if (!o.screenshot.empty() && !o.maxFrames) {
        o.maxFrames = 60;
    }
    if (!o.noInput) {
        o.noInput = o.maxFrames.has_value();
    }
    if (!o.maxFps) {
        o.maxFps = o.renderer.vsync ? FrameLimiter::kMaxFps : 0;
    }
    if (!o.maxFpsBk) {
        o.maxFpsBk = o.renderer.vsync ? FrameLimiter::kMaxFpsBk : 0;
    }
    // The glue screens log in from their own login screen: --server, --realm and --char say where, no --login.
    if (o.login && o.login->user.empty() && !o.glueScreens()) {
        return std::unexpected("--login needs USER:PASSWORD");
    }
    return o;
}

} // namespace ow::app
