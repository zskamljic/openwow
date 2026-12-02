// With OW_TRACE_ANIM_EVAL set, calls the client's own track samplers and quaternion mixers on fixed synthetic
// tracks and logs every result as raw hex floats (T-0549). tests/m2_test.cpp "the client's evaluator, live"
// replays the same inputs through ow::world and compares. It runs twice: once from OwHookInit (before the game's
// main thread starts) and once on the main thread at the first CM2Model_ChooseSequenceVariation, with the x87
// control word of each, because Direct3D may lower the FPU precision. No game state is touched: every input is a
// local buffer laid out like the client's (docs/re/m2-animation.md).
//
// ABIs (all cdecl, plain RET):
//   CM2Model_SampleCompQuat   0x00828680 (model, record, track, out, def)
//   CM2Model_SampleSplineVec3 0x0082B460 (model, record, track, out, def)
//   Quaternion_Slerp          0x00982460 (out, t, a, b)
//   Quaternion_NormalizeApprox 0x00982570 __fastcall(q)
// The model is read only at +0x70 (global sequence clocks, by CM2Model_FindTrackKeys 0x008284D0); the record
// holds the current time/sequence at +0x40/+0x44, the cross-fade source at +0x64/+0x68 and its weight at +0xA8.
// `out` is {u32 cache, u32 sourceCache, value}; the track is the file's M2Track with its arrays as pointers.

#include "anim_eval.hpp"
#include "log.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

namespace owhook {
namespace {

struct Array {
    std::uint32_t count;
    const void* data;
};

struct Track {
    std::uint16_t interpolation;
    std::int16_t globalSequence;
    std::uint32_t timeCount;
    const Array* times;
    std::uint32_t valueCount;
    const Array* values;
};
static_assert(sizeof(Track) == 20);

struct Out {
    std::uint32_t cache = 0;
    std::uint32_t sourceCache = 0;
    float value[4] = {};
};

using SampleFn = void(__cdecl*)(void* model, void* record, const Track* track, Out* out, const float* def);
using SlerpFn = float*(__cdecl*)(float* out, float t, const float* a, const float* b);
using NormalizeFn = void(__fastcall*)(float* q);

const auto kSampleQuat = reinterpret_cast<SampleFn>(0x00828680);
const auto kSampleSpline = reinterpret_cast<SampleFn>(0x0082B460);
const auto kSlerp = reinterpret_cast<SlerpFn>(0x00982460);
const auto kNormalize = reinterpret_cast<NormalizeFn>(0x00982570);

// The inputs; tests/m2_test.cpp mirrors them.
constexpr std::uint32_t kQuatTimes[] = {0, 400, 1000, 1700, 3000};
constexpr std::uint16_t kQuatKeys[][4] = {
    {32768, 32768, 32768, 65535}, {40000, 30000, 20000, 60000}, {10000, 50000, 32768, 5000},
    {65535, 0, 32768, 32768},     {32768, 20000, 45000, 40000},
};
constexpr std::uint32_t kQuatTimes1[] = {0};
constexpr std::uint16_t kQuatKeys1[][4] = {{20000, 40000, 30000, 50000}};
// (sequence, time) in this order: the key cache carries over between calls as in the client.
constexpr std::uint32_t kQuatSamples[][2] = {{0, 0},    {0, 1},   {0, 200},  {0, 399},  {0, 400},  {0, 401},
                                             {0, 700},  {0, 999}, {0, 1500}, {0, 1700}, {0, 2999}, {0, 3000},
                                             {0, 5000}, {0, 100}, {0, 2500}, {1, 0},    {1, 50},   {5, 700}};
// (sequence, time, source sequence, source time, weight).
struct Fade {
    std::uint32_t seq, time, sourceSeq, sourceTime;
    float weight;
};
constexpr Fade kQuatFades[] = {
    {0, 700, 0, 2500, 0.3f}, {0, 700, 0, 2500, 0.7f},  {0, 1500, 1, 0, 0.5f},
    {0, 200, 0, 1200, 1.0f}, {0, 3000, 0, 100, 0.01f},
};

constexpr std::uint32_t kSplineTimes[] = {0, 1000, 2500};
// value, in-tangent, out-tangent per key.
constexpr float kSplineKeys[][9] = {
    {1, 2, 3, 0, 0, 0, 4, -1, 2},
    {-2, 5, 0.5f, 3, 3, -1, -6, 2, 7},
    {10, -4, 8, 1, -2, 0.25f, 0, 0, 0},
};
constexpr std::uint32_t kSplineSampleTimes[] = {0, 250, 500, 999, 1000, 1001, 1700, 2499, 2500, 3000};
constexpr Fade kSplineFade = {0, 250, 0, 1700, 0.4f};

constexpr float kNormalizeInputs[][4] = {
    {0, 0, 0, 1},
    {0.3f, 0.2f, 0.1f, 0.9f},
    {0.5f, 0.5f, 0.1f, 0.3f},
    {0.1f, 0.2f, 0.3f, 0.4f},
    {0.6f, 0.6f, 0.6f, 0.6f},
};
// a, b, t.
constexpr float kSlerpInputs[][9] = {
    {0, 0, 0, 1, 0.6f, 0, 0, 0.8f, 0.25f},
    {0, 0, 0, 1, 0, 0, 0.6f, -0.8f, 0.5f}, // opposite hemisphere: shortest arc
    {0.1f, 0.2f, 0.3f, 0.927362f, 0.1f, 0.2f, 0.3f, 0.927362f, 0.4f},
};

std::string hex(const float* values, int count) {
    std::string s;
    for (int i = 0; i < count; ++i) {
        s += std::format(" {:08x}", std::bit_cast<std::uint32_t>(values[i]));
    }
    return s;
}

struct Fixture {
    std::array<std::uint8_t, 0x100> model{};
    std::array<std::uint8_t, 0xAC> record{};
    std::uint32_t globalClocks[1] = {1234};

    Fixture() {
        const auto* clocks = globalClocks;
        std::memcpy(model.data() + 0x70, &clocks, sizeof clocks);
    }
    void set(std::uint32_t seq, std::uint32_t time, std::uint32_t sourceSeq = 0xFFFF, std::uint32_t sourceTime = 0,
             float weight = 0.0f) {
        std::memcpy(record.data() + 0x40, &time, 4);
        std::memcpy(record.data() + 0x44, &seq, 4);
        std::memcpy(record.data() + 0x64, &sourceTime, 4);
        std::memcpy(record.data() + 0x68, &sourceSeq, 4);
        std::memcpy(record.data() + 0xA8, &weight, 4);
    }
};

void evalQuats(std::string_view where) {
    const Array times[] = {{5, kQuatTimes}, {1, kQuatTimes1}};
    const Array values[] = {{5, kQuatKeys}, {1, kQuatKeys1}};
    const float identity[4] = {0, 0, 0, 1};
    for (std::uint16_t interpolation : {std::uint16_t{0}, std::uint16_t{1}}) {
        const Track track{interpolation, -1, 2, times, 2, values};
        Fixture fx;
        Out out;
        for (const auto& [seq, time] : kQuatSamples) {
            fx.set(seq, time);
            kSampleQuat(fx.model.data(), fx.record.data(), &track, &out, identity);
            log::print("animeval {} quat i{} s{} t{}{}", where, interpolation, seq, time, hex(out.value, 4));
        }
    }
    const Track linear{1, -1, 2, times, 2, values};
    for (const Fade& f : kQuatFades) {
        Fixture fx;
        Out out;
        fx.set(f.seq, f.time, f.sourceSeq, f.sourceTime, f.weight);
        kSampleQuat(fx.model.data(), fx.record.data(), &linear, &out, identity);
        log::print("animeval {} quatfade s{} t{} s{} t{} w{}{}", where, f.seq, f.time, f.sourceSeq, f.sourceTime,
                   f.weight, hex(out.value, 4));
    }
    // A global-sequence track reads its time from the model's clock (1234) and never cross-fades. Its times come
    // from sub-array 0 but its values from the record's sequence (0 when past the count), so like the data it
    // has one sub-array of each: with two, sequence 1 would pair sequence 0's key indices with its own values.
    const Track global{1, 0, 1, times, 1, values};
    Fixture fx;
    Out out;
    fx.set(1, 99, 0, 2500, 0.5f);
    kSampleQuat(fx.model.data(), fx.record.data(), &global, &out, identity);
    log::print("animeval {} quatglobal{}", where, hex(out.value, 4));
}

void evalSplines(std::string_view where) {
    const Array times[] = {{3, kSplineTimes}};
    const Array values[] = {{3, kSplineKeys}};
    const float zero[3] = {0, 0, 0};
    for (std::uint16_t interpolation : {std::uint16_t{1}, std::uint16_t{2}, std::uint16_t{3}}) {
        const Track track{interpolation, -1, 1, times, 1, values};
        Fixture fx;
        Out out;
        for (std::uint32_t time : kSplineSampleTimes) {
            fx.set(0, time);
            kSampleSpline(fx.model.data(), fx.record.data(), &track, &out, zero);
            log::print("animeval {} spline i{} t{}{}", where, interpolation, time, hex(out.value, 3));
        }
        const Fade& f = kSplineFade;
        Fixture fade;
        Out faded;
        fade.set(f.seq, f.time, f.sourceSeq, f.sourceTime, f.weight);
        kSampleSpline(fade.model.data(), fade.record.data(), &track, &faded, zero);
        log::print("animeval {} splinefade i{}{}", where, interpolation, hex(faded.value, 3));
    }
}

void evalMixers(std::string_view where) {
    for (const auto& in : kNormalizeInputs) {
        float q[4] = {in[0], in[1], in[2], in[3]};
        kNormalize(q);
        log::print("animeval {} normalize{}", where, hex(q, 4));
    }
    for (const auto& in : kSlerpInputs) {
        float q[4] = {};
        kSlerp(q, in[8], in, in + 4);
        log::print("animeval {} slerp{}", where, hex(q, 4));
    }
}

} // namespace

void runAnimEval(std::string_view where) {
    std::uint16_t cw = 0;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    log::print("animeval {} begin x87cw={:04x}", where, cw);
    evalQuats(where);
    evalSplines(where);
    evalMixers(where);
    log::print("animeval {} end", where);
}

} // namespace owhook
