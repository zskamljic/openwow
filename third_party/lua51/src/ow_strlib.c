/* openwow: WoW's string helpers.
 *
 * Recovered from Wow.exe (12340). See docs/re/lua.md for the addresses, the decompilation, and the
 * behaviour observed by calling the running client. Written from that evidence; not copied from any
 * existing implementation.
 *
 * All six of the client's added string helpers are here: strsplit, strtrim, strjoin, strreplace,
 * strconcat and strlenutf8.
 */

#include <stddef.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"

/* ---------------------------------------------------------------- helpers

 * A plain substring search over explicit lengths. strstr() would stop at an embedded NUL and Lua
 * strings may contain them, so the lengths are carried rather than relying on termination.
 */
static const char *find_plain(const char *hay, size_t haylen, const char *needle, size_t needlelen)
{
    size_t i;

    if (needlelen == 0 || needlelen > haylen)
        return NULL;
    for (i = 0; i + needlelen <= haylen; i++) {
        if (memcmp(hay + i, needle, needlelen) == 0)
            return hay + i;
    }
    return NULL;
}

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

/* ---------------------------------------------------------------- strjoin

 * Usage: strjoin(sep, ...)
 *
 * Joins every argument after `sep` with `sep`. The client does it on the Lua stack: it inserts a
 * copy of the separator between the values (lua_insert) and then calls lua_concat. Both of those
 * details are observable from Lua, so this reproduces them rather than "the obvious thing":
 *
 *   * With exactly one value the result is that value *unchanged, whatever its type* - lua_concat
 *     with n == 1 does nothing. strjoin(",", 42) is the number 42 and strjoin(",", nil) is nil.
 *   * With two or more, ordinary concatenation rules apply: numbers convert, but nil, booleans and
 *     tables raise "attempt to concatenate a <type> value".
 *   * strjoin(sep) with no values at all is "", not an error.
 *   * An empty separator takes a separate path in the client that concatenates every argument
 *     including the separator, which yields the same string: strjoin("", "a", "b") is "ab".
 *     (An earlier reading of the decompilation in docs/re/lua.md claimed this returns the last
 *     argument. The running client says otherwise, and the binary agrees once lua_remove and
 *     lua_concat are told apart - the helper it calls is lua_concat.)
 */
static int ow_strjoin(lua_State *L)
{
    size_t seplen;
    const char *sep = luaL_checklstring(L, 1, &seplen);
    const int n = lua_gettop(L);
    const int nargs = n - 1;
    int i, left;

    if (seplen == 0) {
        /* Nothing to insert: concatenating the whole stack is the join. */
        lua_concat(L, n);
        return 1;
    }
    if (nargs == 0) {
        lua_pushstring(L, "");
        return 1;
    }
    if (!lua_checkstack(L, nargs * 2))
        return luaL_error(L, "strjoin(): Stack overflow");

    /* [sep, v1, .., vN] -> [sep, v1, sep, v2, .., sep, vN], then concatenate the top 2N-1 values.
     * The insert index walks 3, 5, 7, .. because each value from v2 up gains a separator before it
     * and the ones already handled keep their new positions. */
    for (i = 3, left = nargs - 1; left > 0; --left, i += 2) {
        lua_pushlstring(L, sep, seplen);
        lua_insert(L, i);
    }
    lua_concat(L, nargs * 2 - 1);
    return 1;
}

/* ---------------------------------------------------------------- strreplace

 * Usage: strreplace(str, find, replace [, maxcount]) -> newstring, count
 *
 * `find` is a PLAIN substring, not a Lua pattern, and the scan is non-overlapping from left to
 * right; the replacement is never re-scanned. `maxcount` caps the number of replacements: 0 (the
 * default) means all of them, and a negative value means none. The count is returned as a second
 * result, always, so a caller can tell "nothing matched" from "matched but replaced with nothing".
 *
 * Two deliberate differences from the client, both because the client's version is unsafe:
 *
 *   * The client assembles the result in a fixed 4096-byte stack buffer and silently truncates
 *     anything longer (replacing 5000 characters with two bytes each gives a 4096-byte string but
 *     still reports 5000). Worse, it copies the whole replacement at that buffer position without
 *     clamping it to the space left, so oversized results run past the end of the buffer. We build
 *     the result with luaL_Buffer and have neither problem.
 *   * `find` == "" matches everywhere in the client's search primitive, but the client then never
 *     advances its cursor, so that case overruns the buffer and corrupts its stack (observed:
 *     4096 filler bytes and a count of 4097 - undefined behaviour, not a specification). We treat
 *     an empty `find` as nothing to replace.
 */
static int ow_strreplace(lua_State *L)
{
    size_t len, findlen, replen;
    const char *str = luaL_checklstring(L, 1, &len);
    const char *find = luaL_checklstring(L, 2, &findlen);
    const char *repl = luaL_checklstring(L, 3, &replen);
    const int maxcount = luaL_optint(L, 4, 0);
    const char *cur = str;
    const char *end = str + len;
    luaL_Buffer b;
    int count = 0;

    luaL_buffinit(L, &b);
    if (findlen > 0) {
        while ((size_t)(end - cur) >= findlen && (maxcount == 0 || count < maxcount)) {
            const char *hit = find_plain(cur, (size_t)(end - cur), find, findlen);
            if (hit == NULL)
                break;
            luaL_addlstring(&b, cur, (size_t)(hit - cur));
            luaL_addlstring(&b, repl, replen);
            cur = hit + findlen;
            count++;
        }
    }
    luaL_addlstring(&b, cur, (size_t)(end - cur)); /* the tail, or the whole string if nothing hit */
    luaL_pushresult(&b);
    lua_pushinteger(L, count);
    return 2;
}

/* ---------------------------------------------------------------- strconcat

 * Usage: strconcat(...)
 *
 * Plain concatenation of every argument - and it is *exactly* lua_concat(L, lua_gettop(L)):
 *
 *   * no arguments gives "" (lua_concat with n == 0 pushes an empty string),
 *   * one argument gives that value verbatim, whatever it is (n == 1 does nothing), so
 *     strconcat(42) is the number 42 and strconcat(t) is the table t,
 *   * two or more use concatenation rules.
 */
static int ow_strconcat(lua_State *L)
{
    lua_concat(L, lua_gettop(L));
    return 1;
}

/* ---------------------------------------------------------------- strlenutf8

 * Usage: strlenutf8(string)
 *
 * The number of UTF-8 *characters* in a string, i.e. the number of bytes that are not continuation
 * bytes (0x80..0xBF); it stops at the first NUL, like the C string it walks. That reproduces the
 * client's quirks on malformed input: a lone continuation byte counts as nothing ("\169" is 0), an
 * invalid lead byte counts as one (0xFF is 1), and truncated sequences are not special-cased.
 *
 * Numbers are accepted because the client's check is lua_isstring, which is true for them; anything
 * else raises the client's own message rather than the usual "bad argument" one.
 */
static int ow_strlenutf8(lua_State *L)
{
    const unsigned char *s;
    int count = 0;

    if (!lua_isstring(L, 1))
        return luaL_error(L, "Usage: strlenutf8(string)");
    s = (const unsigned char *)lua_tostring(L, 1);
    for (; *s != '\0'; s++) {
        if ((*s & 0xC0) != 0x80)
            count++;
    }
    lua_pushinteger(L, count);
    return 1;
}

/* ---------------------------------------------------------------- registration */

static const luaL_Reg ow_str[] = {
    {"strsplit", ow_strsplit},
    {"strtrim", ow_strtrim},
    {"strjoin", ow_strjoin},
    {"strreplace", ow_strreplace},
    {"strconcat", ow_strconcat},
    {"strlenutf8", ow_strlenutf8},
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

    lua_pushstring(L, "strjoin");
    lua_pushcfunction(L, ow_strjoin);
    lua_settable(L, LUA_GLOBALSINDEX);

    lua_pushstring(L, "strreplace");
    lua_pushcfunction(L, ow_strreplace);
    lua_settable(L, LUA_GLOBALSINDEX);

    lua_pushstring(L, "strconcat");
    lua_pushcfunction(L, ow_strconcat);
    lua_settable(L, LUA_GLOBALSINDEX);

    lua_pushstring(L, "strlenutf8");
    lua_pushcfunction(L, ow_strlenutf8);
    lua_settable(L, LUA_GLOBALSINDEX);
}