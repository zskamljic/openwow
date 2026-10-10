Recovered types as C headers, one file per subsystem (e.g. `datastore.h`, `object.h`).
They must be accepted by Ghidra's C parser (File → Parse C Source): plain C, fixed-width types
from `stdint.h`, no templates. Put offsets in comments: `/* 0x0C */ uint32_t flags;`.
