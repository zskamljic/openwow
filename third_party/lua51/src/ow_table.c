/* openwow: the one entry the client adds to Lua's standard `table` library.
 *
 * Recovered from Wow.exe (12340). The client's table registration (0x00A47798, ltablib's own
 * function table) carries "wipe" -> Script_wipe @ 0x00852180 next to the stock functions. Upstream
 * ltablib.c is not edited - we are a clean overwrite on re-vendoring - so the entry is added
 * afterwards by ow_open_table_lib().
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

/* ---------------------------------------------------------------- registration */

static const luaL_Reg ow_table[] = {
    {"wipe", ow_wipe},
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
    lua_pop(L, 1);
}
