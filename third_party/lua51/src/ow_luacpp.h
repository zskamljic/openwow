/* C++ shim for the Lua 5.1 headers.
 *
 * Lua 5.1 predates widespread C++ use and its headers have no `extern "C"` guard, so including
 * them from a C++ translation unit produces mangled names and the link fails. We do not edit the
 * vendored sources, so C++ callers include this instead of "lua.h" directly.
 *
 *     #include "ow_luacpp.h"     // instead of #include "lua.h" / "lauxlib.h" / "lualib.h"
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

#ifdef __cplusplus
}
#endif