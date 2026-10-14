/* openwow: the Lua extensions the client adds on top of stock Lua 5.1.5.
 *
 * Each function here is openwow's own code written from evidence in Wow.exe (12340); none of it
 * is copied from an existing implementation. What each one does and how it was recovered is in
 * docs/re/lua.md.
 *
 * Nothing here is registered automatically. Stock Lua 5.1 has none of these, so a caller that
 * wants stock behaviour simply does not call the open functions.
 */

#pragma once

/* Includes the Lua headers through the C++ shim, which supplies the extern "C" guard Lua 5.1
 * lacks. Including "lua.h" directly from C++ would mangle every symbol. */
#include "ow_luacpp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* `bit`: bitwise operations on 32-bit unsigned integers held in Lua numbers. */
int ow_open_bit(lua_State *L);
/* Same table, registered as the global `bit`, the way the client does (FUN_00851010). */
void ow_open_bit_lib(lua_State *L);

/* String helpers the client adds: strsplit, strtrim, strjoin, strreplace, strconcat, strlenutf8. */
int ow_open_str(lua_State *L);
void ow_open_str_lib(lua_State *L);

/* The single entry the client adds to the standard `table` library: wipe. */
int ow_open_table(lua_State *L);
void ow_open_table_lib(lua_State *L);

#ifdef __cplusplus
}
#endif