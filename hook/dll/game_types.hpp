#pragma once

// Layouts of original-client types the hook reads. Keep in sync with re/types/*.h.

#include <cstdint>

namespace owhook {

// CDataStore (engine/source/base/CDataStore.h). Byte at logical offset x is at
// buffer[x - base]. Verified from CDataStore::GetUInt16 @ 0x0047B380.
struct CDataStore {
    void* vtable;           // 0x00
    std::uint8_t* buffer;   // 0x04
    std::uint32_t base;     // 0x08
    std::uint32_t alloc;    // 0x0C  (-1 for wrapped external buffers)
    std::uint32_t size;     // 0x10
    std::uint32_t read;     // 0x14
};
static_assert(sizeof(CDataStore) == 0x18);

inline const std::uint8_t* dataAt(const CDataStore& s, std::uint32_t logical) { return s.buffer + (logical - s.base); }

} // namespace owhook
