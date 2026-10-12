/* openwow: WoW's `bit` library.
 *
 * Recovered from Wow.exe (12340) by decompiling the registration table at 0x00A475A0 and the
 * eight C functions it points at. See docs/re/lua.md.
 *
 * The behaviour below is not stock Lua 5.1 - there is no `bit` library there at all - and three
 * details are easy to get wrong, so each is marked with the code that fixes it:
 *
 *   1. Shift counts are masked to five bits. `bit.lshift(1, 32)` is 1, not 0.
 *   2. Every result is normalised to [0, 2^32) by adding 2^32 when the 32-bit signed result is
 *      negative - except `arshift`, which does not, so `bit.arshift(-1, 1)` is -1 while
 *      `bit.rshift(-1, 1)` is 2147483647.
 *   3. `band`, `bor` and `bxor` fold over *every* argument, so `bit.band()` is 0 (the identity),
 *      not an error.
 *
 * The normalisation constant in the binary is the double 0x41F0000000000000 = 4294967296.0
 * (_DAT_009e56B8), which is where the 2^32 below comes from.
 *
 * This is our own code written from that evidence. It is not copied from any existing Lua `bit`
 * implementation, and it is deliberately written to be readable rather than clever.
 */

#include <stdint.h>

#include "lua.h"
#include "lauxlib.h"

/* ---------------------------------------------------------------- helpers */

/* The original reads its arguments with FUN_0088B9F6, which is Lua 5.1's lua_number2int:
 * round-to-nearest to an integer, then the caller keeps the low 32 bits. */
static uint32_t tobit(lua_State *L, int index)
{
    lua_Number n = luaL_checknumber(L, index);
    return (uint32_t)(int64_t)n;
}

/* Push a 32-bit result the way the original does, in [0, 2^32). Everything except arshift uses
 * this; see note 2 above. */
static void push_normalised(lua_State *L, uint32_t v)
{
    int32_t s = (int32_t)v;
    lua_Number d = (lua_Number)s;
    if (s < 0)
        d += 4294967296.0; /* 2^32 */
    lua_pushnumber(L, d);
}

/* Number of arguments to fold over. FUN_0084dbd0 is lua_gettop. */
static int argtop(lua_State *L)
{
    return lua_gettop(L);
}

/* ---------------------------------------------------------------- ops */

static int lb_bnot(lua_State *L)
{
    luaL_checkany(L, 1);
    push_normalised(L, (uint32_t) ~tobit(L, 1));
    return 1;
}

/* Variadic fold, shared by band/bor/bxor. `seed` is the identity of the operation. */
static uint32_t fold(lua_State *L, uint32_t seed, uint32_t (*op)(uint32_t, uint32_t))
{
    int n = argtop(L);
    uint32_t acc = seed;
    int i;
    for (i = 1; i <= n; i++)
        acc = op(acc, tobit(L, i));
    return acc;
}

static uint32_t op_and(uint32_t a, uint32_t b) { return a & b; }
static uint32_t op_or(uint32_t a, uint32_t b) { return a | b; }
static uint32_t op_xor(uint32_t a, uint32_t b) { return a ^ b; }

static int lb_band(lua_State *L)
{
    push_normalised(L, fold(L, 0xFFFFFFFFu, op_and));
    return 1;
}

static int lb_bor(lua_State *L)
{
    push_normalised(L, fold(L, 0u, op_or));
    return 1;
}

static int lb_bxor(lua_State *L)
{
    push_normalised(L, fold(L, 0u, op_xor));
    return 1;
}

/* Shift count: the original reads argument 2 first, then argument 1. Order only matters for
 * error reporting. */
static int shift_count(lua_State *L)
{
    int b = (int)tobit(L, 2);
    return b & 0x1F; /* note 1 */
}

static int lb_lshift(lua_State *L)
{
    uint32_t a = tobit(L, 1);
    int b = shift_count(L);
    /* The original computes this as a signed int shift and then normalises, so
     * bit.lshift(1, 31) is 2147483648 rather than -2147483648. */
    push_normalised(L, (uint32_t)((int32_t)a << b));
    return 1;
}

static int lb_rshift(lua_State *L)
{
    uint32_t a = tobit(L, 1);
    int b = shift_count(L);
    push_normalised(L, a >> b); /* logical */
    return 1;
}

static int lb_arshift(lua_State *L)
{
    int32_t a = (int32_t)tobit(L, 1);
    int b = shift_count(L);
    /* Not normalised - this is the one function that pushes the signed result directly. */
    lua_pushnumber(L, (lua_Number)(a >> b));
    return 1;
}

static int lb_mod(lua_State *L)
{
    int32_t b = (int32_t)tobit(L, 2);
    int32_t a = (int32_t)tobit(L, 1);
    if (b == 0) {
        /* The original divides 1 by the second argument, which for 0 yields infinity rather than
         * raising. Reproduced rather than "fixed". */
        lua_pushnumber(L, (lua_Number)1 / (lua_Number)b);
    } else {
        lua_pushnumber(L, (lua_Number)(a % b));
    }
    return 1;
}

/* ---------------------------------------------------------------- registration */

static const luaL_Reg ow_bit[] = {
    {"bnot", lb_bnot},
    {"band", lb_band},
    {"bor", lb_bor},
    {"bxor", lb_bxor},
    {"lshift", lb_lshift},
    {"rshift", lb_rshift},
    {"arshift", lb_arshift},
    {"mod", lb_mod},
    {NULL, NULL},
};

/* Creates the `bit` table. Not called automatically: the client registers it explicitly, and so
 * does anything embedding us that wants stock Lua behaviour. */
int ow_open_bit(lua_State *L)
{
    lua_newtable(L);
    luaL_register(L, NULL, ow_bit);
    return 1;
}

/* Registers `bit` as a global, the way the client does: FUN_00851010 @ 0x00851010 is a single
 * luaL_register of the table at 0x00A475A0 under the name "bit". */
void ow_open_bit_lib(lua_State *L)
{
    lua_pushcfunction(L, ow_open_bit);
    lua_pushstring(L, "bit");
    lua_call(L, 1, 1); /* 1 result - the table ow_open_bit builds. With 0 it would be discarded. */
    lua_setglobal(L, "bit");
}