#include "options.hpp"

#include "ow/core/args.hpp"
#include "ow/core/log.hpp"

#include <cstdlib>
#include <print>

namespace ow::app {

int usage() {
    std::println(
        stderr,
        "usage: openwow [--validate|--no-validate] [--novsync] [--frames N] [--screenshot out.ppm] [--stats] [--fly "
        "SPEED]\n"
        "               [--size WxH] [-v] [--client DIR]\n"
        "               [--map NAME --pos X Y Z [--yaw DEG] [--pitch DEG] [--radius N] [--time HH:MM]\n"
        "                [--ground-density 0|16..256] [--ground-dist YARDS]\n"
        "                [--character RACE,GENDER,SKIN,FACE,HAIR,HAIRCOLOR,FACIAL [--equip SLOT,DISPLAYID ...]\n"
        "                 | --creature DISPLAYID]\n"
        "                [--unit-at X Y Z ORIENTATION_DEG] [--player [--autorun] [--autojump] [--autorun-delay S]]]\n"
        "               [--login USER:PASS [--server HOST[:PORT]] [--realm NAME] [--char NAME] [--capture FILE.owpk]]");
    return 2;
}

// A bad number used to reach std::stoi, which threw std::invalid_argument straight out of main;
// now the first problem is reported once, after the loop.
std::expected<Options, std::string> parseOptions(int argc, char** argv) {
    Options o;
    o.clientDir = std::getenv("OPENWOW_CLIENT_DIR") ? std::getenv("OPENWOW_CLIENT_DIR") : "";
#ifndef NDEBUG
    o.renderer.device.validation = true;
#endif

    core::ArgParser args(argc, argv);
    while (args.next()) {
        const auto a = args.flag();
        if (a == "--validate")
            o.renderer.device.validation = true;
        else if (a == "--no-validate")
            o.renderer.device.validation = false;
        else if (a == "--novsync")
            o.renderer.vsync = false;
        else if (a == "--frames")
            o.maxFrames = args.asUInt();
        else if (a == "--screenshot")
            o.screenshot = args.text();
        else if (a == "--size") {
            if (const auto size = args.asSize()) {
                o.width = size->first;
                o.height = size->second;
            }
        } else if (a == "--client")
            o.clientDir = args.text();
        else if (a == "--map")
            o.mapName = args.text();
        else if (a == "--pos") {
            o.camera.position.x = args.asDouble();
            o.camera.position.y = args.asDouble();
            o.camera.position.z = args.asDouble();
        } else if (a == "--yaw")
            o.camera.yaw = glm::radians(args.asFloat());
        else if (a == "--pitch")
            o.camera.pitch = glm::radians(args.asFloat());
        else if (a == "--radius")
            o.radius = args.asInt32();
        else if (a == "--time") { // HH:MM
            if (const auto clock = args.asClock())
                o.timeOfDay = static_cast<float>(clock->first * 60 + clock->second) / 1440.0f;
        } else if (a == "--ground-density")
            o.groundDensity = static_cast<std::uint32_t>(args.asUInt(o.groundDensity));
        else if (a == "--ground-dist")
            o.groundDistance = args.asFloat(o.groundDistance);
        else if (a == "--stats")
            o.stats = true;
        else if (a == "--fly")
            o.flySpeed = args.asFloat();
        else if (a == "--character") { // race,gender,skin,face,hairStyle,hairColor,facialHair
            if (const auto v = args.asUIntList(7))
                o.character =
                    world::CharacterAppearance{static_cast<std::uint8_t>((*v)[0]), static_cast<std::uint8_t>((*v)[1]),
                                               static_cast<std::uint8_t>((*v)[2]), static_cast<std::uint8_t>((*v)[3]),
                                               static_cast<std::uint8_t>((*v)[4]), static_cast<std::uint8_t>((*v)[5]),
                                               static_cast<std::uint8_t>((*v)[6])};
        } else if (a == "--equip") { // equipment slot (0 head .. 18 tabard), ItemDisplayInfo id
            if (const auto v = args.asUIntList(2)) {
                if ((*v)[0] < o.equipment.displayIds.size())
                    o.equipment.displayIds[(*v)[0]] = (*v)[1];
                else
                    args.fail("equipment slot must be 0..18");
            }
        } else if (a == "--creature")
            o.creatureDisplay = static_cast<std::uint32_t>(args.asUInt());
        else if (a == "--player")
            o.playerMode = true;
        else if (a == "--autorun")
            o.autorun = true;
        else if (a == "--autojump")
            o.autojump = true;
        else if (a == "--autorun-delay")
            o.autoDelay = args.asFloat();
        else if (a == "--unit-at") { // x y z orientation(deg)
            glm::dvec4 at;
            for (int k = 0; k < 4; ++k) at[k] = args.asDouble();
            o.unitAt = at;
        } else if (a == "--login") {
            const auto credentials = args.text();
            const auto colon = credentials.find(':');
            if (colon == std::string::npos) {
                args.fail("expected USER:PASSWORD");
                break;
            }
            if (!o.login) o.login.emplace();
            o.login->user = credentials.substr(0, colon);
            o.login->password = credentials.substr(colon + 1);
        } else if (a == "--server") {
            const auto server = args.text();
            const auto colon = server.rfind(':');
            if (!o.login) o.login.emplace();
            if (colon == std::string::npos) {
                o.login->host = server;
            } else {
                o.login->host = server.substr(0, colon);
                o.login->port = args.asPort(o.login->port);
            }
        } else if (a == "--realm") {
            if (!o.login) o.login.emplace();
            o.login->realm = args.text();
        } else if (a == "--char") {
            if (!o.login) o.login.emplace();
            o.login->character = args.text();
        } else if (a == "--capture") {
            if (!o.login) o.login.emplace();
            o.login->capturePath = args.text();
        } else if (a == "-v")
            log::setLevel(log::Level::Debug);
        else
            args.fail("unknown option");
    }

    // Report once, after the loop, so the message names the first thing the user got wrong.
    if (args.failed()) return std::unexpected(args.what());
    if (!o.screenshot.empty() && !o.maxFrames) o.maxFrames = 60;
    if (o.login && o.login->user.empty()) return std::unexpected("--login needs USER:PASSWORD");
    return o;
}

} // namespace ow::app
