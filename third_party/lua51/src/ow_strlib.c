/* openwow: WoW's string helpers.
 *
 * Recovered from Wow.exe (12340). See docs/re/lua.md for the addresses and the decompilation.
 * Written from that evidence; not copied from any existing implementation.
 *
 * The two helpers here are strsplit and strtrim. The rest of the client's string library
 * (strjoin, strreplace, strconcat, strlenutf8) is located and documented but not implemented
 * yet - see docs/re/lua.md for why strjoin in particular needs more care than it looks.
 */

#include <stddef.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"

/* ---------------------------------------------------------------- strsplit

 * Usage: strsplit(delim, str [, maxsplits])
 *
 * Two things about this are easy to get wrong:
 *
 *   * **The delimiter is a set of characters, not a substring.** The outer loop walks the
 *     string; the inner loop walks the delimiter and splits wherever *any* delimiter character
 *     matches. strsplit(",", "a,b,c") works because of the coincidence that "," is one character;
 *     strsplit("ab", "1a2b3") splits at every 'a' and every 'b'.
 *
 *   * **The delimiter comes first.** Argument 1 is the delimiter set, argument 2 is the string.
 *
 * The third argument caps the number of splits; 0 (the default) means no cap. When the cap is
 * reached the rest of the string is kept whole as the final element.
 *
 * Returns a table of the pieces, the last of which is the remainder.
 */
static int ow_strsplit(lua_State *L)
{
    const char *delim = luaL_checkstring(L, 1);
    const char *str = luaL_checkstring(L, 2);
    int maxsplits = luaL_optint(L, 3, 0);
    size_t n = 0;

    lua_newtable(L);

    /* The original only enters the loop when there is no cap or the cap is greater than one,
     * because with maxsplits == 1 it would split once and then stop anyway. */
    if (maxsplits == 0 || maxsplits > 1) {
        const char *p;
        for (p = str; *p != '\0'; p++) {
            const char *q;
            for (q = delim; *q != '\0'; q++) {
                if (*q != *p)
                    continue;
                n++;
                /* FUN_0084dab0 is lua_checkstack. The original raises "Stack overflow" rather
                 * than growing the stack, so a pathological split count is an error, not a crash. */
                if (!lua_checkstack(L, (int)n)) {
                    lua_pop(L, 1); /* drop the table, keep the error readable */
                    return luaL_error(L, "strsplit(): Stack overflow");
                }
                lua_pushlstring(L, str, (size_t)(p - str));
                lua_rawseti(L, -2, (int)n);
                str = p + 1;
                if (n == (size_t)maxsplits - 1)
                    goto done;
                break;
            }
        }
    }

done:
    if (!lua_checkstack(L, (int)n + 1)) {
        lua_pop(L, 1);
        return luaL_error(L, "strsplit(): Stack overflow");
    }
    lua_pushstring(L, str); /* the remainder */
    lua_rawseti(L, -2, (int)n + 1);
    return 1;
}

/* ---------------------------------------------------------------- strtrim

 * Usage: strtrim(str [, chars])
 *
 * Strips any leading and trailing character that appears in `chars`, which defaults to
 * whitespace. As with strsplit, `chars` is a *set*, not a substring: strtrim("xxaxx", "x")
 * strips both ends.
 */
static int ow_strtrim(lua_State *L)
{
    size_t len;
    const char *s = luaL_checklstring(L, 1, &len);
    const char *chars = luaL_optstring(L, 2, " \t\r\n");
    size_t start = 0;
    size_t end = len;

    /* The s[i] != '\0' test matters: strchr(chars, '\0') returns a pointer to the terminator, so
     * without it an all-trimmed string would run off the end. */
    while (start < end && s[start] != '\0' && strchr(chars, s[start]) != NULL)
        start++;
    while (end > start && s[end - 1] != '\0' && strchr(chars, s[end - 1]) != NULL)
        end--;

    lua_pushlstring(L, s + start, end - start);
    return 1;
}

/* ---------------------------------------------------------------- registration */

static const luaL_Reg ow_str[] = {
    {"strsplit", ow_strsplit},
    {"strtrim", ow_strtrim},
    {NULL, NULL},
};

/* Pushes the table of string helpers; does not register it anywhere. */
int ow_open_str(lua_State *L)
{
    lua_newtable(L);
    luaL_register(L, NULL, ow_str);
    return 1;
}

/* Registers them as globals, the way the client does (table 0x00A443A8). */
void ow_open_str_lib(lua_State *L)
{
    lua_pushcfunction(L, ow_open_str);
    lua_pushstring(L, "str");
    lua_call(L, 1, 1);
    lua_setglobal(L, "str");

    /* The client puts these straight into the global namespace rather than behind a table. */
    lua_pushstring(L, "strsplit");
    lua_pushcfunction(L, ow_strsplit);
    lua_settable(L, LUA_GLOBALSINDEX);

    lua_pushstring(L, "strtrim");
    lua_pushcfunction(L, ow_strtrim);
    lua_settable(L, LUA_GLOBALSINDEX);
}