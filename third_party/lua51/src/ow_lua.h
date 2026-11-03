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

/* The entries the client adds to the standard `table` library: wipe and removemulti. */
int ow_open_table(lua_State *L);
void ow_open_table_lib(lua_State *L);
/* ow_format.c: the client's string.format (positional %N$ arguments, %F). */
void ow_open_format_lib(lua_State *L);

/* Wow's Lua taint tracking: issecure, issecurevariable, forceinsecure, securecall and
 * hooksecurefunc, plus the taint word and the copy rule they run on (lobject.h). The client has no
 * `taint` table - they are globals - so ow_open_taint_lib() only registers globals, while
 * ow_open_taint() pushes a table for a caller that wants them out of the way. */
int ow_open_taint(lua_State *L);
void ow_open_taint_lib(lua_State *L);

/* The taint state itself, for the rest of openwow and for tests. A taint is a small id naming its
 * source; 0 is "secure", 1 is the forced taint, and other sources are interned per state by
 * ow_taint_intern(). Every lua_State has its own context and its own names.
 *
 * The frame-script executor has to wrap every script in ow_taint_begin()/ow_taint_end(), the way
 * the client's FrameScript_Execute does: a script starts secure and the caller's taint comes back
 * when it returns. Values a script left tainted stay tainted - that is the whole point of the
 * mechanism, and it is what issecurevariable() reads. The bracket also selects whose context the
 * VM uses, so every script of a state runs inside one (and a state is not closed inside one). */
#define OW_TAINT_SECURE 0
typedef struct ow_TaintScope {
  void *previous; /* the context that was active before */
  int current;    /* the state's taint before the script */
} ow_TaintScope;
ow_TaintScope ow_taint_begin(lua_State *L);   /* enter a script of L */
void ow_taint_end(lua_State *L, ow_TaintScope scope);
int ow_taint_get(lua_State *L);
void ow_taint_set(lua_State *L, int taint);
int ow_taint_intern(lua_State *L, const char *name);   /* copies the name into the state */
const char *ow_taint_name(lua_State *L, int taint);    /* NULL for 0 or an unknown id; valid while L lives */

#ifdef __cplusplus
}
#endif