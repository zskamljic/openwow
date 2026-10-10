/* CDataStore: the client's serialisation buffer (engine/source/base/CDataStore.h).
 * Byte at logical offset x lives at buffer[x - base].
 * Evidence: CDataStore::GetUInt16 @ 0x0047B380, NetClient::HandleData @ 0x00632460. */
#include <stdint.h>

typedef struct CDataStore {
    /* 0x00 */ void** vftable;     /* 0x009E0E24 for the base class */
    /* 0x04 */ uint8_t* buffer;
    /* 0x08 */ uint32_t base;
    /* 0x0C */ uint32_t alloc;     /* 0xFFFFFFFF = wraps an external buffer */
    /* 0x10 */ uint32_t size;
    /* 0x14 */ uint32_t read;
} CDataStore;                      /* sizeof == 0x18 */
