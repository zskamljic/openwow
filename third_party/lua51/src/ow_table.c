/* openwow: the entries the client adds to Lua's standard `table` library.
 *
 * Recovered from Wow.exe (12340). The client's table registration (0x00A47798, ltablib's own
 * function table) carries "wipe" -> Script_wipe @ 0x00852180 and "removemulti" ->
 * Script_removemulti @ 0x00851B20 next to the stock functions. Upstream ltablib.c is not edited -
 * we are a clean overwrite on re-vendoring - so the entries are added afterwards by
 * ow_open_table_lib().
 *
 * The global `wipe` that addons use is *not* C: the client's own Lua shim ends with `wipe =
 * tab.wipe`. Nothing here creates it.
 *
 * Written from the decompilation and from calling the running client; see docs/re/lua.md.
 */

#include <stddef.h>

#include "lua.h"
#include "lauxlib.h"

/* ---------------------------------------------------------------- wipe

 * Usage: table.wipe(t)
 *
 * Empties `t` in place and returns it. It removes keys only, so any metatable survives, and wiping
 * an already-empty table is fine. A non-table raises the usual "table expected" argument error,
 * under the name `wipe` (the client registers it inside the table library, so that is the name Lua
 * reports).
 *
 * The writes are raw: the client's loop does use the metamethod-honouring setter, but every key it
 * writes is one lua_next() just produced, so no __newindex can fire either way.
 */
static int ow_wipe(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        lua_pushvalue(L, -2); /* the key */
        lua_pushnil(L);
        lua_rawset(L, 1);
        lua_pop(L, 1); /* drop the value lua_next left, keep the key for the next step */
    }

    lua_settop(L, 1); /* the table itself is the result */
    return 1;
}

/* ---------------------------------------------------------------- removemulti

 * Usage: table.removemulti(t [, pos [, count]])
 *
 * table.remove for `count` elements at once: returns t[pos] .. t[pos + count - 1] and moves the rest
 * down. `pos` defaults to the length and `count` to 1, so with neither it is table.remove(t).
 *
 * What the client does, checked against it through the hook's Lua channel (docs/re/lua.md):
 * - the length is lua_objlen(t), as table.getn;
 * - an empty table returns nothing at all, without looking at pos or count;
 * - otherwise pos must be in 1..length, count must not be negative and the run must end by the
 *   length, else "parameters out of bounds" (with the caller's position, as luaL_error gives it);
 * - count 0 removes nothing and returns nothing;
 * - every read and write is raw, and the slots from the length up to length + count - 1 are set to
 *   nil afterwards - one past the old end too, which is already nil.
 */
static int ow_removemulti(lua_State *L)
{
    int length, pos, count, i;

    luaL_checktype(L, 1, LUA_TTABLE);
    length = (int)lua_objlen(L, 1);
    pos = luaL_optint(L, 2, length);
    count = luaL_optint(L, 3, 1);
    if (length == 0)
        return 0;
    if (pos <= 0 || count < 0 || pos > length || pos + count - 1 > length)
        return luaL_error(L, "parameters out of bounds");

    luaL_checkstack(L, count, "too many results to removemulti");
    for (i = pos; i < pos + count; i++)
        lua_rawgeti(L, 1, i); /* the results, in order */
    for (i = pos; i < length; i++) {
        lua_rawgeti(L, 1, i + count);
        lua_rawseti(L, 1, i); /* t[i] = t[i + count] */
    }
    for (; i < length + count; i++) {
        lua_pushnil(L);
        lua_rawseti(L, 1, i);
    }
    return count;
}

/* ---------------------------------------------------------------- registration */

static const luaL_Reg ow_table[] = {
    {"wipe", ow_wipe},
    {"removemulti", ow_removemulti},
    {NULL, NULL},
};

/* Pushes a table of the extras; does not register them anywhere. */
int ow_open_table(lua_State *L)
{
    lua_newtable(L);
    luaL_register(L, NULL, ow_table);
    return 1;
}

/* Adds them to the standard `table` library, which is where the client registers them. Needs
 * luaL_openlibs() (or at least table's registration) to have run first. */
void ow_open_table_lib(lua_State *L)
{
    lua_getglobal(L, "table");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_pushcfunction(L, ow_wipe);
    lua_setfield(L, -2, "wipe");
    lua_pushcfunction(L, ow_removemulti);
    lua_setfield(L, -2, "removemulti");
    lua_pop(L, 1);
}
