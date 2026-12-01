#include "ow/app/missile_motion.hpp"

#include "ow/core/log.hpp"
#include "ow/ui/script_vm.hpp"

#include "ow_lua.h"

#include <cmath>
#include <format>
#include <memory>

namespace ow::app {

namespace {

// orig: the name tables 0x00ADA7C0 (arguments) and 0x00ADA7F4 (results).
constexpr std::array<std::string_view, 12> kInputs{
    "progress",
    "time",
    "missileIndex",
    "missileCount",
    "distanceToFirePos",
    "distanceToImpactPos",
    "startDistance",
    "totalDistance",
    "rand1",
    "rand2",
    "rand3",
    "spellID",
};
constexpr std::array<std::string_view, 12> kOutputs{
    "transAngle", "transMag",  "transRight", "transFront",  "transUp",     "modelYaw",
    "modelPitch", "modelRoll", "speedAbs",   "speedScalar", "speedOffset", "scale",
};

void appendList(std::string& out, const auto& names) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += names[i];
    }
}

// 0x00700350: a result that is not finite (FUN_0040C932) reads as 0.
double finiteOr0(double v) { return std::isfinite(v) ? v : 0.0; }

} // namespace

std::string missileMotionSource(std::string_view body) {
    std::string s = "return function(";
    appendList(s, kInputs);
    s += ")\n";
    for (const auto name : kOutputs) {
        s += std::format("local {} = 0.0\n", name);
    }
    s += body;
    s += "\nreturn ";
    appendList(s, kOutputs);
    s += "\nend\n";
    return s;
}

std::expected<MissileMotion, std::string> MissileMotion::create() {
    auto vm = ui::ScriptVm::create();
    if (!vm) {
        return std::unexpected(vm.error());
    }
    MissileMotion m;
    m.m_vm = std::make_unique<ui::ScriptVm>(std::move(*vm));
    return m;
}

MissileMotion::~MissileMotion() = default;
MissileMotion::MissileMotion(MissileMotion&&) noexcept = default;
MissileMotion& MissileMotion::operator=(MissileMotion&&) noexcept = default;

// orig: 0x006FF0A0 -> 0x007587D0: load the wrapped chunk, run it once for the function it returns, keep that.
int MissileMotion::compile(std::uint32_t id, std::string_view body) {
    lua_State* L = m_vm->state();
    const auto source = missileMotionSource(body);
    const auto name = std::format("SpellMissileMotion {}", id);
    if (luaL_loadbuffer(L, source.data(), source.size(), name.c_str()) != 0) {
        log::warn("missile motion {}: {}", id, lua_tostring(L, -1));
        lua_pop(L, 1);
        return kDead;
    }
    if (!m_vm->call(0, 1)) {
        return kDead;
    }
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        return kDead;
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

std::optional<MotionOutputs> MissileMotion::run(std::uint32_t id, std::string_view body, const MotionInputs& in) {
    auto it = m_functions.find(id);
    if (it == m_functions.end()) {
        it = m_functions.emplace(id, compile(id, body)).first;
    }
    if (it->second == kDead) {
        return std::nullopt;
    }
    lua_State* L = m_vm->state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
    for (const double v : {
             in.progress,
             in.time,
             in.missileIndex,
             in.missileCount,
             in.distanceToFirePos,
             in.distanceToImpactPos,
             in.startDistance,
             in.totalDistance,
             in.rand1,
             in.rand2,
             in.rand3,
             in.spellId,
         }) {
        lua_pushnumber(L, v);
    }
    if (!m_vm->call(static_cast<int>(kInputs.size()), static_cast<int>(kOutputs.size()))) {
        // orig: 0x00758480 drops the function and marks the entry -2: the motion is not run again.
        luaL_unref(L, LUA_REGISTRYINDEX, it->second);
        it->second = kDead;
        return std::nullopt;
    }
    std::array<double, kOutputs.size()> r{};
    for (std::size_t i = 0; i < r.size(); ++i) {
        r[i] = finiteOr0(lua_tonumber(L, static_cast<int>(i) - static_cast<int>(r.size())));
    }
    lua_pop(L, static_cast<int>(r.size()));
    return MotionOutputs{
        .transAngle = r[0],
        .transMag = r[1],
        .transRight = r[2],
        .transFront = r[3],
        .transUp = r[4],
        .modelYaw = r[5],
        .modelPitch = r[6],
        .modelRoll = r[7],
        .speedAbs = r[8],
        .speedScalar = r[9],
        .speedOffset = r[10],
        .scale = r[11],
    };
}

} // namespace ow::app
