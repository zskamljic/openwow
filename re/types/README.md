Recovered types as C headers, one file per subsystem (e.g. `datastore.h`, `object.h`).
They must be accepted by Ghidra's C parser (File → Parse C Source): plain C, fixed-width types
from `stdint.h`, no templates. Put offsets in comments: `/* 0x0C */ uint32_t flags;`.

## Parsing them into the project

`tools/ghidra.sh import` runs `re/ghidra/ImportSymbols.java`, which preprocesses every `*.h`
here with Ghidra's `PreProcessor` and parses the result into the program's data type manager.
Headers are parsed in sorted order, so a header may depend on an earlier one.

`include/` holds the headers the preprocessor needs. Ghidra resolves `#include` **only** against
the include paths it is given and never reads the host's `/usr/include`, so `#include <stdint.h>`
fails without it. `include/stdint.h` is our own minimal set of fixed-width typedefs for 32-bit
x86. Add to it deliberately rather than copying in the full standard header.

Override the directories with `OW_TYPES_DIR` and `OW_INCLUDE_DIR` if needed.

Both stages report through the headless log (`grep 'ImportSymbols.java>'` on it). A header that
fails does not abort the rest of the import.