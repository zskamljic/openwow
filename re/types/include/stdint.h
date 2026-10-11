/* Minimal <stdint.h> for Ghidra's C parser, used by re/ghidra/ImportSymbols.java.
 *
 * Ghidra's preprocessor resolves #include only against the include paths it is given; it never
 * reads the host's /usr/include. Without this file every re/types/*.h that includes <stdint.h>
 * fails to parse and contributes no data types at all.
 *
 * These are the fixed-width integer typedefs from C99, written for the 32-bit x86 target the
 * original client was built for. Only the types our headers actually use are defined - add more
 * deliberately rather than pulling in the whole standard header.
 */

typedef signed char        int8_t;
typedef unsigned char      uint8_t;
typedef short              int16_t;
typedef unsigned short     uint16_t;
typedef int                int32_t;
typedef unsigned int       uint32_t;
typedef long long          int64_t;
typedef unsigned long long uint64_t;

typedef int                intptr_t;
typedef unsigned int       uintptr_t;
typedef int                ptrdiff_t;
typedef unsigned int       size_t;