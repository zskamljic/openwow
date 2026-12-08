// owtool m2 — inspect M2 particle emitters and ribbons from the client archives.
//
//   owtool [--client DIR] m2 particles <mpq-path>   dump one model's emitters and ribbons
//   owtool [--client DIR] m2 batches <mpq-path>     dump the skin batches' shader/lookup fields
//   owtool [--client DIR] m2 scan <mask>             parse every match; check the emitter fields are sane
//                                                     and histogram the ones whose meaning is still open
//   owtool [--client DIR] m2 combiner-scan           histogram two-layer combinations across all client M2s
//
// `scan` is how the 476/176-byte record layouts were checked against the whole client (T-0055).

#include "commands.hpp"
#include "ow/formats/m2.hpp"
#include "ow/vfs/filesystem.hpp"

#include <cstdio>
#include <format>
#include <map>
#include <numeric>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fmt = ow::formats;

template <typename T> std::string curve(const fmt::M2LifeCurve<T>& c, auto show) {
    std::string out;
    for (std::size_t i = 0; i < c.times.size(); ++i) {
        out += std::format(" {:.2f}:{}", c.times[i], show(c.values[i]));
    }
    return out.empty() ? " -" : out;
}

// First key of the first sequence that has one, as a quick look at an animated value.
template <typename T> std::string first(const fmt::M2Track<T>& t) {
    for (const auto& k : t.sequences) {
        if (!k.values.empty()) {
            return std::format("{}", k.values.front());
        }
    }
    return "-";
}

int runParticles(const ow::vfs::FileSystem& fs, const std::string& path) {
    const auto data = fs.read(path);
    if (!data) {
        std::println(stderr, "cannot read {}", path);
        return 1;
    }
    const auto m = fmt::parseM2(*data);
    if (!m) {
        std::println(stderr, "{}: {}", path, m.error());
        return 1;
    }
    const auto vec3 = [](const fmt::M2Vec3& v) { return std::format("({:.0f},{:.0f},{:.0f})", v[0], v[1], v[2]); };
    const auto vec2 = [](const fmt::M2Vec2& v) { return std::format("({:.2f},{:.2f})", v[0], v[1]); };
    const auto num = [](auto v) { return std::format("{:.2f}", static_cast<float>(v)); };
    for (std::size_t i = 0; i < m->particleEmitters.size(); ++i) {
        const auto& p = m->particleEmitters[i];
        const auto texture = p.texture < m->textures.size() ? m->textures[p.texture].filename : std::string("?");
        std::println("particle {}: id {} flags {:#x} bone {} type {} blend {} ptype {} head/tail {} tiles {}x{} tex {}",
                     i, p.id, p.flags, p.bone, p.emitterType, p.blendMode, p.particleType, p.headOrTail, p.tileRows,
                     p.tileColumns, texture);
        std::println("  speed {} var {} vert {} horiz {} gravity {} life {} (+-{}) rate {} (+-{}) area {}x{} z {}",
                     first(p.speed), first(p.speedVariation), first(p.verticalRange), first(p.horizontalRange),
                     first(p.gravity), first(p.lifespan), p.lifespanVariation, first(p.emissionRate),
                     p.emissionRateVariation, first(p.areaLength), first(p.areaWidth), first(p.zSource));
        std::println("  colour{}\n  alpha{}\n  scale{} var {}", curve(p.color, vec3), curve(p.alpha, num),
                     curve(p.scale, vec2), vec2(p.scaleVariation));
        std::println("  twinkle speed {} percent {} scale {}..{} burst {}", p.twinkleSpeed, p.twinklePercent,
                     p.twinkleScale[0], p.twinkleScale[1], p.burstMultiplier);
        std::println("  head cells{} tail cells{} tail {} drag {} spin {}+-{} / {}+-{} wind {} spline {} pts",
                     curve(p.headCell, num), curve(p.tailCell, num), p.tailLength, p.drag, p.baseSpin,
                     p.baseSpinVariation, p.spin, p.spinVariation, vec3(p.wind), p.splinePoints.size());
    }
    for (std::size_t i = 0; i < m->ribbons.size(); ++i) {
        const auto& r = m->ribbons[i];
        std::println("ribbon {}: id {} bone {} textures {} materials {} edges/s {} life {} gravity {} tiles {}x{}", i,
                     r.id, r.bone, r.textures.size(), r.materials.size(), r.edgesPerSecond, r.edgeLifetime, r.gravity,
                     r.tileRows, r.tileColumns);
        std::println("  height above {} below {} alpha {}", first(r.heightAbove), first(r.heightBelow), first(r.alpha));
    }
    return 0;
}

// Sanity checks per emitter; returns the first problem, or an empty string.
std::string checkParticle(const fmt::M2Model& m, const fmt::M2ParticleEmitter& p) {
    if (p.bone >= m.bones.size()) {
        return "bone out of range";
    }
    if (p.emitterType < 1 || p.emitterType > 3) {
        return std::format("emitter type {}", p.emitterType);
    }
    if (p.blendMode > 7) {
        return std::format("blend mode {}", p.blendMode);
    }
    if (p.tileRows == 0 || p.tileColumns == 0 || p.tileRows > 64 || p.tileColumns > 64) {
        return "tile count";
    }
    for (const auto* times : {&p.color.times, &p.alpha.times, &p.scale.times}) {
        for (std::size_t i = 0; i < times->size(); ++i) {
            if ((*times)[i] < 0.0f || (*times)[i] > 1.0f || (i > 0 && (*times)[i] < (*times)[i - 1])) {
                return "life curve times";
            }
        }
    }
    if (p.emitterType == 3 && p.splinePoints.empty()) {
        return "spline emitter without points";
    }
    return {};
}

std::string_view checkRibbon(const fmt::M2Model& m, const fmt::M2Ribbon& r) {
    if (r.bone >= m.bones.size()) {
        return "bone out of range";
    }
    for (auto const t : r.textures) {
        if (t >= m.textures.size()) {
            return "texture out of range";
        }
    }
    for (auto const t : r.materials) {
        if (t >= m.materials.size()) {
            return "material out of range";
        }
    }
    if (r.edgeLifetime < 0.0f || r.edgeLifetime > 100.0f) {
        return "edge lifetime";
    }
    return {};
}

// A ribbon's texture/material counts and each drawn pair's material flags and blend, into the scan's histogram.
// CRibbonEmitter_Draw (0x00980B70) draws one pass per texture and takes material i for texture i (0x00832EA0).
void countRibbon(std::map<std::string, std::size_t>& histogram, const fmt::M2Model& m, const fmt::M2Ribbon& r) {
    ++histogram[std::format("ribbon textures {} materials {}", r.textures.size(), r.materials.size())];
    for (std::size_t i = 0; i < r.textures.size(); ++i) {
        if (i >= r.materials.size()) {
            ++histogram["ribbon pair without material"];
            continue;
        }
        const auto& mat = m.materials[r.materials[i]];
        ++histogram[std::format("ribbon material flags {:#04x} blend {}", mat.flags, mat.blendMode)];
    }
    ++histogram[std::format("ribbon tiles {}x{}", r.tileRows, r.tileColumns)];
    ++histogram[std::format("ribbon gravity {}", r.gravity != 0.0f ? "nonzero" : "0")];
}

// An emitter's type, blend, particle type, head/tail, flag bits and colour key count, into the scan's histogram.
template <typename Emitter> void countEmitter(std::map<std::string, std::size_t>& histogram, const Emitter& p) {
    ++histogram[std::format("type {}", p.emitterType)];
    ++histogram[std::format("blend {}", p.blendMode)];
    ++histogram[std::format("particleType {}", p.particleType)];
    ++histogram[std::format("headOrTail {}", p.headOrTail)];
    for (std::uint32_t bit = 0; bit < 32; ++bit) {
        if (p.flags & (1u << bit)) {
            ++histogram[std::format("flag {:#010x}", 1u << bit)];
        }
    }
    ++histogram[std::format("colour keys {}", p.color.times.size())];
}

// T-0299: the raw skin batch fields CM2Shared uses to choose a texture combiner (0x00836C90).
int runBatches(const ow::vfs::FileSystem& fs, const std::string& path) {
    const auto data = fs.read(path);
    if (!data) {
        std::println(stderr, "cannot read {}", path);
        return 1;
    }
    const auto m = fmt::parseM2(*data);
    if (!m) {
        std::println(stderr, "{}: {}", path, m.error());
        return 1;
    }
    const auto skinData = fs.read(fmt::m2SkinPath(path, 0));
    if (!skinData) {
        std::println(stderr, "cannot read {}", fmt::m2SkinPath(path, 0));
        return 1;
    }
    const auto skin = fmt::parseM2Skin(*skinData);
    if (!skin) {
        std::println(stderr, "{}: {}", fmt::m2SkinPath(path, 0), skin.error());
        return 1;
    }
    const auto lookup = [](const std::vector<std::int16_t>& table, std::uint16_t index) -> std::optional<int> {
        if (index < table.size() && table[index] >= 0) {
            return table[index];
        }
        return std::nullopt;
    };
    const auto show = [](std::optional<int> value) { return value ? std::to_string(*value) : std::string("-"); };
    const auto texture = [&](std::uint16_t index) {
        const auto i = lookup(m->textureLookup, index);
        if (!i.has_value()) {
            return std::string("-");
        }
        const auto slot = static_cast<std::size_t>(*i);
        return slot < m->textures.size() ? m->textures[slot].filename : std::string("?");
    };
    const auto combo = [](const std::vector<std::uint16_t>& table, std::uint16_t index, std::size_t layer) {
        return index + layer < table.size() ? table[index + layer] : 0u;
    };
    std::println("{}: flags {:#x}, {} combos, {} batches", path, m->globalFlags, m->textureCombinerCombos.size(),
                 skin->batches.size());
    for (std::size_t i = 0; i < skin->batches.size(); ++i) {
        const auto& b = skin->batches[i];
        const auto material = b.materialIndex < m->materials.size() ? m->materials[b.materialIndex] : fmt::M2Material{};
        std::println("batch {:3}: shader {:#06x} texCount {} mat {} layer {} blend {} flags {:#x} alpha[{}]={}", i,
                     b.shaderId, b.textureCount, b.materialIndex, b.materialLayer, material.blendMode, material.flags,
                     b.transparencyComboIndex, show(lookup(m->transparencyLookup, b.transparencyComboIndex)));
        for (std::size_t layer = 0; layer < std::min<std::size_t>(b.textureCount, 2); ++layer) {
            std::println(
                "      layer {}: tex[{}]={} coord[{}]={} transform[{}]={} blendMap[{}]={}", layer,
                b.textureComboIndex + layer, texture(b.textureComboIndex + layer), b.textureCoordComboIndex + layer,
                show(lookup(m->texCoordLookup, b.textureCoordComboIndex + layer)), b.textureTransformComboIndex + layer,
                show(lookup(m->textureTransformLookup, b.textureTransformComboIndex + layer)), b.shaderId + layer,
                combo(m->textureCombinerCombos, b.shaderId, layer));
        }
    }
    return 0;
}

// The client samples bone tracks with fixed strides and no spline branch (0x0082B0A0, 0x00828680), and only the
// camera samplers evaluate splines (0x0082B460, 0x0082B8A0): count what the data uses (docs/re/m2-animation.md).
// A global-sequence track takes its key times from sub-array 0 but the client's samplers pick the values by the
// model's sequence (docs/re/m2-animation.md "Key search"): count those with more than one sub-array.
template <typename T>
void countGlobalSubArrays(std::map<std::string, std::size_t>& histogram, const fmt::M2Track<T>& t) {
    if (t.globalSequence >= 0) {
        ++histogram[t.sequences.size() > 1 ? "global track, >1 sub-arrays" : "global track, 1 sub-array"];
    }
}

void countInterpolations(std::map<std::string, std::size_t>& histogram, const fmt::M2Model& m) {
    for (const auto& b : m.bones) {
        countGlobalSubArrays(histogram, b.translation);
        countGlobalSubArrays(histogram, b.rotation);
        countGlobalSubArrays(histogram, b.scale);
        ++histogram[std::format("bone T interp {}", b.translation.interpolation)];
        ++histogram[std::format("bone R interp {}", b.rotation.interpolation)];
        ++histogram[std::format("bone S interp {}", b.scale.interpolation)];
    }
    for (const auto& c : m.cameras) {
        ++histogram[std::format("camera pos interp {}", c.position.interpolation)];
        ++histogram[std::format("camera target interp {}", c.target.interpolation)];
        ++histogram[std::format("camera roll interp {}", c.roll.interpolation)];
    }
}

struct ScanTotals {
    std::size_t models = 0;
    std::size_t failed = 0;
    std::size_t emitters = 0;
    std::size_t ribbons = 0;
    std::size_t badEmitters = 0;
    std::size_t badRibbons = 0;
    std::map<std::string, std::size_t> histogram;
};

void scanModel(ScanTotals& t, std::string_view name, const fmt::M2Model& m) {
    for (const auto& p : m.particleEmitters) {
        ++t.emitters;
        if (const auto why = checkParticle(m, p); !why.empty()) {
            // Own budget: bad emitters must not spend the ribbon messages' allowance.
            if (++t.badEmitters <= 10) {
                std::println("bad emitter in {}: {}", name, why);
            }
            continue;
        }
        countEmitter(t.histogram, p);
    }
    countInterpolations(t.histogram, m);
    for (const auto& r : m.ribbons) {
        ++t.ribbons;
        if (const auto why = checkRibbon(m, r); !why.empty()) {
            if (++t.badRibbons <= 10) {
                std::println("bad ribbon in {}: {}", name, why);
            }
            continue;
        }
        countRibbon(t.histogram, m, r);
    }
}

int runModelScan(const ow::vfs::FileSystem& fs, const std::string& mask) {
    ScanTotals t;
    fs.list(
        mask,
        [&](std::string_view name) {
            const auto data = fs.read(name);
            if (!data) {
                return;
            }
            const auto m = fmt::parseM2(*data);
            ++t.models;
            if (!m) {
                if (++t.failed <= 5) {
                    std::println("parse failed: {}: {}", name, m.error());
                }
                return;
            }
            scanModel(t, name, *m);
        },
        0);
    std::println("{} models ({} failed to parse), {} particle emitters, {} ribbons, {} failed the checks", t.models,
                 t.failed, t.emitters, t.ribbons, t.badEmitters + t.badRibbons);
    for (const auto& [key, n] : t.histogram) {
        std::println("  {:24} {}", key, n);
    }
    return t.failed == 0 && t.badEmitters + t.badRibbons == 0 ? 0 : 1;
}

unsigned layerMode(const fmt::M2Model& model, const fmt::M2Batch& batch, std::size_t layer) {
    const auto index = std::size_t{batch.shaderId} + layer;
    const auto raw = index < model.textureCombinerCombos.size() ? model.textureCombinerCombos[index] : 0;
    const auto material =
        batch.materialIndex < model.materials.size() ? model.materials[batch.materialIndex] : fmt::M2Material{};
    return layer == 0 && material.blendMode == 0 ? 0u : (raw & 7u);
}

std::int16_t lookupLayer(const std::vector<std::int16_t>& lookup, std::uint16_t base, std::size_t layer) {
    const auto index = std::size_t{base} + layer;
    return index < lookup.size() ? lookup[index] : std::int16_t{-1};
}

std::optional<std::string> combinerSignature(const fmt::M2Model& model, const fmt::M2Batch& batch) {
    if (batch.textureCount != 2) {
        return std::nullopt;
    }
    return std::format("mode {}-{} uv {}-{} xform {}-{}", layerMode(model, batch, 0), layerMode(model, batch, 1),
                       lookupLayer(model.texCoordLookup, batch.textureCoordComboIndex, 0),
                       lookupLayer(model.texCoordLookup, batch.textureCoordComboIndex, 1),
                       lookupLayer(model.textureTransformLookup, batch.textureTransformComboIndex, 0),
                       lookupLayer(model.textureTransformLookup, batch.textureTransformComboIndex, 1));
}

void countModelCombiners(const ow::vfs::FileSystem& fs, std::string_view name,
                         std::map<std::string, std::size_t>& counts, std::map<std::string, std::string>& examples) {
    const auto data = fs.read(name);
    if (!data) {
        return;
    }
    const auto model = fmt::parseM2(*data);
    if (!model || (model->globalFlags & 8u) == 0) {
        return;
    }
    const auto skinData = fs.read(fmt::m2SkinPath(name, 0));
    if (!skinData) {
        return;
    }
    const auto skin = fmt::parseM2Skin(*skinData);
    if (!skin) {
        return;
    }
    for (const auto& batch : skin->batches) {
        const auto key = combinerSignature(*model, batch);
        if (!key) {
            continue;
        }
        ++counts[*key];
        examples.try_emplace(*key, std::format("{} batch shader {} textures {}+{}", name, batch.shaderId,
                                               batch.textureComboIndex, batch.textureComboIndex + 1));
    }
}

int runCombinerScan(const ow::vfs::FileSystem& fs) {
    std::map<std::string, std::size_t> counts;
    std::map<std::string, std::string> examples;
    fs.list("*.m2", [&](std::string_view name) { countModelCombiners(fs, name, counts, examples); });
    for (const auto& [key, count] : counts) {
        std::println("{}: {} ({})", key, count, examples.at(key));
    }
    std::println("{} two-texture batches", std::accumulate(counts.begin(), counts.end(), std::size_t{},
                                                           [](auto n, const auto& row) { return n + row.second; }));
    return 0;
}

} // namespace

int runM2(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() == 2 && args[0] == "particles") {
        return runParticles(fs, args[1]);
    }
    if (args.size() == 2 && args[0] == "batches") {
        return runBatches(fs, args[1]);
    }
    if (args.size() == 2 && args[0] == "scan") {
        return runModelScan(fs, args[1]);
    }
    if (args.size() == 1 && args[0] == "combiner-scan") {
        return runCombinerScan(fs);
    }
    std::println(
        stderr,
        "usage: owtool m2 (batches <mpq-path> | particles <mpq-path> | ribbons <mask> | scan <mask> | combiner-scan)");
    return 2;
}
