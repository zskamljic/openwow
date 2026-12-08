// With OW_TRACE_DETAIL set, logs every CDetailDoodad_AddInstance call (0x007B31E0) with the chunk
// identity and all arguments the generator passed (T-0046). This is the per-instance oracle for
// ow::world::generateDetailDoodads: no game state is changed and no rendering is touched.
//
// The disassembly of the entry fixes the ABI: ECX is the CDetailDoodads batch object, and the
// doodad id is the FIRST stack word (`MOV EBX,ECX` at +0xc keeps ECX in EBX; `MOV ECX,[EBP+8]` at +0xe
// reads the id), followed by pos*, rot, scale, normal*, tri and colour*. The batch stores its owning
// CMapChunk at +0x98 (0x007D33AC: `MOV [batch+0x98], chunk`), and the chunk's generator seed coords are
// at +0x34/+0x38 (0x007D33BB: `CRandom_Seed(chunk+0x38 << 16 | chunk+0x34)`). The call site is
// 0x007D3DA8 inside CMapChunk_CreateDetailDoodads (0x007D3390).
//
// T-0555 adds the terrain-aligned orientation oracle: CDetailDoodad_BuildVertices (0x007B1B50, __fastcall,
// ECX = one batch at chunkDoodads + 4 + k * 0x24) logs a `detail-build` line the first time it sees a batch with
// a given instance array and count, and every CDetailDoodad_BuildTerrainMatrix (0x007B1000, __stdcall: RET 0x14, only
// called from there) inside that build logs a `detail-matrix` line: rotation, the 3x3 basis (rows b, t, n) and the
// resulting 3x3. Repeat builds of the same batch (it is rebuilt while drawn) are not logged.

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <tuple>

namespace owhook {
namespace {

// __thiscall(void* batches, int doodadId, float* pos, float rot, float scale, float* normal,
//            uint16_t tri, uint32_t* color). A MinHook detour uses __fastcall with a dummy EDX: ECX is `batches`,
// EDX is unused by the game, and *every* explicit argument starts at [EBP+8] -- including the id. Omitting the
// id from the detour's signature shifts the stack and crashes at 0x007B335A (seen on the first capture).
using AddInstanceFn = void(__fastcall*)(void* batches, void* edx, std::uint32_t doodadId, float* pos, float rot,
                                        float scale, float* normal, std::uint16_t tri, std::uint32_t* color);
AddInstanceFn s_addInstance = nullptr;
auto* const kGroundEffectDensity = reinterpret_cast<const std::uint32_t*>(0x00CD773C);

template <typename T> T at(const void* p, std::size_t offset) {
    T value{};
    std::memcpy(&value, static_cast<const std::uint8_t*>(p) + offset, sizeof value);
    return value;
}

void __fastcall addInstance(void* batches, void* edx, std::uint32_t doodadId, float* pos, float rot, float scale,
                            float* normal, std::uint16_t tri, std::uint32_t* color) {
    std::uint32_t gx = 0xffffffffu;
    std::uint32_t gy = 0xffffffffu;
    void* chunk = nullptr;
    if (hooks::readableMemory(reinterpret_cast<std::uintptr_t>(batches), 0x9c)) {
        chunk = at<void*>(batches, 0x98);
        if (chunk != nullptr && hooks::readableMemory(reinterpret_cast<std::uintptr_t>(chunk), 0x3c)) {
            gx = at<std::uint32_t>(chunk, 0x34);
            gy = at<std::uint32_t>(chunk, 0x38);
        }
    }
    const bool have = pos != nullptr && normal != nullptr && color != nullptr &&
                      hooks::readableMemory(reinterpret_cast<std::uintptr_t>(pos), 12) &&
                      hooks::readableMemory(reinterpret_cast<std::uintptr_t>(normal), 12) &&
                      hooks::readableMemory(reinterpret_cast<std::uintptr_t>(color), 4);
    log::print("detail batch={} chunk={} gx={} gy={} density={} id={} pos={:.9g},{:.9g},{:.9g} rot={:.9g} "
               "scale={:.9g} normal={:.9g},{:.9g},{:.9g} tri={} color={:08x}",
               batches, chunk, gx, gy, *kGroundEffectDensity, doodadId, have ? pos[0] : 0.0f, have ? pos[1] : 0.0f,
               have ? pos[2] : 0.0f, rot, scale, have ? normal[0] : 0.0f, have ? normal[1] : 0.0f,
               have ? normal[2] : 0.0f, tri, have ? *color : 0u);
    s_addInstance(batches, edx, doodadId, pos, rot, scale, normal, tri, color);
}

using BuildVerticesFn = void(__fastcall*)(void* batch);
BuildVerticesFn s_buildVertices = nullptr;
using BuildTerrainMatrixFn = void(__stdcall*)(float* out, float* rotScale, const float* basis, float rotation,
                                              const float* normal);
BuildTerrainMatrixFn s_buildTerrainMatrix = nullptr;
// Only the render thread builds detail batches, so plain statics suffice.
std::set<std::tuple<void*, void*, std::uint32_t>> s_builtBatches;
bool s_logMatrices = false;

void __fastcall buildVertices(void* batch) {
    s_logMatrices = false;
    if (hooks::readableMemory(reinterpret_cast<std::uintptr_t>(batch), 0x20)) {
        const auto count = at<std::uint32_t>(batch, 0x18);
        void* const instances = at<void*>(batch, 0x1c);
        if (s_builtBatches.emplace(batch, instances, count).second) {
            s_logMatrices = true;
            log::print("detail-build batch={} instances={} count={}", batch, instances, count);
        }
    }
    s_buildVertices(batch);
    s_logMatrices = false;
}

void __stdcall buildTerrainMatrix(float* out, float* rotScale, const float* basis, float rotation,
                                  const float* normal) {
    s_buildTerrainMatrix(out, rotScale, basis, rotation, normal);
    if (!s_logMatrices) {
        return;
    }
    log::print(
        "detail-matrix rot={:.9g} up={:.9g},{:.9g},{:.9g} basis={:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},"
        "{:.9g},{:.9g} out={:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g},{:.9g}",
        rotation, normal[0], normal[1], normal[2], basis[0], basis[1], basis[2], basis[3], basis[4], basis[5], basis[6],
        basis[7], basis[8], out[0], out[1], out[2], out[3], out[4], out[5], out[6], out[7], out[8]);
}

} // namespace

bool installDetailHooks() {
    if (std::getenv("OW_TRACE_DETAIL") == nullptr) {
        return true;
    }
    return hooks::attach("CDetailDoodad_AddInstance", 0x007B31E0, &addInstance, &s_addInstance) &&
           hooks::attach("CDetailDoodad_BuildVertices", 0x007B1B50, &buildVertices, &s_buildVertices) &&
           hooks::attach("CDetailDoodad_BuildTerrainMatrix", 0x007B1000, &buildTerrainMatrix, &s_buildTerrainMatrix);
}

} // namespace owhook
