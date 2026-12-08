// With OW_TRACE_ANIM set, logs every CM2Model_ChooseSequenceVariation call (0x00826E60): the model, its file,
// the sequence it was asked for, the variation it picked and the number of links walked (T-0099). This is the
// oracle for how often the client re-picks an idle unit's Stand variation (docs/re/animation-variations.md).
// Also logs every CGUnit_C_StartAnimation call (0x00737EF0, T-0630): the unit's GUID, the part (0: the whole model,
// 1: the key bone set +0xB84), the animation it starts and the one that part plays. No game state is changed. With
// OW_TRACE_ANIM_EVAL the same detour runs the evaluator oracle (anim_eval.cpp) on the main thread: at the first call
// and again 20 s later.
//
// ABI: __thiscall(CM2Model* this, int* outLinks, ushort* inoutSequence), RET 8 (two stack words; the entry
// reads [EBP+8] as outLinks and [EBP+0xC] as the sequence, 0x00826E63 / 0x00826E80). The model's CM2Shared is
// at +0x2C (0x00826E77), its path is the inline string at +0x3C (CM2Shared_LoadSequence passes shared+0x3C to
// CM2Shared_BuildAnimPath, 0x0083DB11), and the sequence table pointer is at shared+0x150 -> +0x20 (64-byte
// records: id u16 at +0, variation u16 at +2).

#include "anim_eval.hpp"
#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace owhook {
namespace {

using ChooseFn = void(__fastcall*)(void* model, void* edx, int* outLinks, std::uint16_t* inoutSequence);
ChooseFn s_choose = nullptr;
bool s_tracePicks = false;
// orig: CGUnit_C_StartAnimation 0x00737EF0: __thiscall(CGUnit_C* this, int* record, int current, int upperPart,
// int, int, int), RET 0x18 (0x00738175). record[0] is the animation id.
using StartFn = void(__fastcall*)(void* unit, void* edx, int* record, int current, int upperPart, int a5, int a6,
                                  int a7);
StartFn s_start = nullptr;
bool s_evalPending = false; // OW_TRACE_ANIM_EVAL: run the evaluator oracle on the main thread
DWORD s_evalFirst = 0;      // tick of the first run; it runs again 20 s later ("late", device and UI up)

template <typename T> T at(const void* p, std::size_t offset) {
    T value{};
    std::memcpy(&value, static_cast<const std::uint8_t*>(p) + offset, sizeof value);
    return value;
}

// The model's file name and the (id, variation) of `sequence`, when the memory is readable.
struct ModelInfo {
    char path[96] = "?";
    const std::uint8_t* sequences = nullptr;
};

ModelInfo describe(void* model) {
    ModelInfo info;
    if (!hooks::readableMemory(reinterpret_cast<std::uintptr_t>(model), 0x30)) {
        return info;
    }
    auto* shared = at<const std::uint8_t*>(model, 0x2C);
    if (shared == nullptr || !hooks::readableMemory(reinterpret_cast<std::uintptr_t>(shared), 0x154)) {
        return info;
    }
    std::memcpy(info.path, shared + 0x3C, sizeof info.path - 1);
    info.path[sizeof info.path - 1] = '\0';
    auto* data = at<const std::uint8_t*>(shared, 0x150);
    if (data != nullptr && hooks::readableMemory(reinterpret_cast<std::uintptr_t>(data), 0x24)) {
        info.sequences = at<const std::uint8_t*>(data, 0x20);
    }
    return info;
}

std::uint32_t idOf(const ModelInfo& info, std::uint16_t sequence) {
    if (info.sequences == nullptr || sequence == 0xFFFF) {
        return 0xFFFFFFFFu;
    }
    const auto* rec = info.sequences + (static_cast<std::size_t>(sequence) * 0x40);
    if (!hooks::readableMemory(reinterpret_cast<std::uintptr_t>(rec), 4)) {
        return 0xFFFFFFFFu;
    }
    return (static_cast<std::uint32_t>(at<std::uint16_t>(rec, 0)) << 16) | at<std::uint16_t>(rec, 2);
}

void __fastcall choose(void* model, void* edx, int* outLinks, std::uint16_t* inoutSequence) {
    if (s_evalPending) {
        if (s_evalFirst == 0) {
            s_evalFirst = GetTickCount();
            runAnimEval("main");
        } else if (GetTickCount() - s_evalFirst >= 20000) {
            s_evalPending = false;
            runAnimEval("late");
        }
    }
    if (!s_tracePicks) {
        s_choose(model, edx, outLinks, inoutSequence);
        return;
    }
    const std::uint16_t asked = inoutSequence != nullptr ? *inoutSequence : 0xFFFF;
    s_choose(model, edx, outLinks, inoutSequence);
    const std::uint16_t picked = inoutSequence != nullptr ? *inoutSequence : 0xFFFF;
    const ModelInfo info = describe(model);
    const std::uint32_t pickedId = idOf(info, picked);
    log::print("anim pick model={} path={} asked={} picked={} id={} variation={} links={} caller={}", model, info.path,
               asked, picked, pickedId >> 16, pickedId & 0xFFFF, outLinks != nullptr ? *outLinks : -1,
               __builtin_return_address(0));
}

void __fastcall start(void* unit, void* edx, int* record, int current, int upperPart, int a5, int a6, int a7) {
    const int animation =
        record != nullptr && hooks::readableMemory(reinterpret_cast<std::uintptr_t>(record), 4) ? *record : -2;
    std::uint64_t guid = 0;
    if (hooks::readableMemory(reinterpret_cast<std::uintptr_t>(unit), 0xC)) {
        auto* fields = at<const std::uint8_t*>(unit, 0x8); // the descriptor block: OBJECT_FIELD_GUID first
        if (fields != nullptr && hooks::readableMemory(reinterpret_cast<std::uintptr_t>(fields), 8)) {
            guid = at<std::uint64_t>(fields, 0);
        }
    }
    log::print("anim start t={} guid={:#x} part={} anim={} current={} caller={}", GetTickCount(), guid, upperPart,
               animation, current, __builtin_return_address(0));
    s_start(unit, edx, record, current, upperPart, a5, a6, a7);
}

} // namespace

bool installAnimHooks() {
    s_tracePicks = std::getenv("OW_TRACE_ANIM") != nullptr;
    if (std::getenv("OW_TRACE_ANIM_EVAL") != nullptr) {
        runAnimEval("init");
        s_evalPending = true;
    }
    if (!s_tracePicks && !s_evalPending) {
        return true;
    }
    if (s_tracePicks && !hooks::attach("CGUnit_C_StartAnimation", 0x00737EF0, &start, &s_start)) {
        return false;
    }
    return hooks::attach("CM2Model_ChooseSequenceVariation", 0x00826E60, &choose, &s_choose);
}

} // namespace owhook
