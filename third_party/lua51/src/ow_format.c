/* openwow: WoW's string.format.
 *
 * orig: Script_format @ 0x00853C50 (the string library's table 0x00A478E0; docs/re/lua.md). Stock Lua
 * 5.1's format plus two things the shipped UI relies on:
 *
 *  - Positional arguments: "%1$s" .. "%99$s" take argument N (the first after the format string is 1).
 *    The argument counter is then N, so a following unnumbered "%s" takes N + 1, as the client's does.
 *    Localised global strings use them (Blizzard_CombatLog: TEXT_MODE_A_STRING_*).
 *  - "%F", which the client turns into "%f" before formatting.
 *
 * A missing argument is the luaL_check* error for that argument, as in the client (it has no separate
 * "no value" check). Written from the decompilation; not copied from another implementation.
 */

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"

#define OW_FORMAT_FLAGS "-+ #0"
#define OW_FORMAT_MAX 32 /* "%" + spec (the client allows 16) + the length modifier + NUL */
#define OW_FORMAT_ITEM 512 /* the client's buffer for one formatted item */

/* Copies one spec ("-08.3" up to and including the conversion letter) into `form` as "%-08.3d" and
 * returns a pointer to the conversion letter. Flags, then a width and a precision of two digits each. */
static const char *ow_scan_spec(lua_State *L, const char *p, char *form)
{
    const char *start = p;
    size_t n;

    while (*p != '\0' && strchr(OW_FORMAT_FLAGS, *p) != NULL)
        p++;
    if ((size_t)(p - start) >= sizeof(OW_FORMAT_FLAGS))
        luaL_error(L, "invalid format (repeated flags)");
    if (isdigit((unsigned char)*p))
        p++;
    if (isdigit((unsigned char)*p))
        p++;
    if (*p == '.') {
        p++;
        if (isdigit((unsigned char)*p))
            p++;
        if (isdigit((unsigned char)*p))
            p++;
    }
    if (isdigit((unsigned char)*p))
        luaL_error(L, "invalid format (width or precision too long)");
    n = (size_t)(p - start) + 1;
    form[0] = '%';
    memcpy(form + 1, start, n);
    form[n + 1] = '\0';
    return p;
}

/* Puts the l modifier in front of the conversion letter: "%5d" -> "%5ld". */
static void ow_add_long(char *form)
{
    size_t l = strlen(form);
    char spec = form[l - 1];
    form[l - 1] = 'l';
    form[l] = spec;
    form[l + 1] = '\0';
}

static void ow_add_quoted(lua_State *L, luaL_Buffer *b, int arg)
{
    size_t l;
    const char *s = luaL_checklstring(L, arg, &l);
    luaL_addchar(b, '"');
    while (l--) {
        if (*s == '"' || *s == '\\' || *s == '\n') {
            luaL_addchar(b, '\\');
            luaL_addchar(b, *s);
        } else if (*s == '\r') {
            luaL_addlstring(b, "\\r", 2);
        } else if (*s == '\0') {
            luaL_addlstring(b, "\\000", 4);
        } else {
            luaL_addchar(b, *s);
        }
        s++;
    }
    luaL_addchar(b, '"');
}

static int ow_str_format(lua_State *L)
{
    size_t length;
    const char *p = luaL_checklstring(L, 1, &length);
    const char *end = p + length;
    int arg = 1;
    luaL_Buffer b;

    luaL_buffinit(L, &b);
    while (p < end) {
        char form[OW_FORMAT_MAX];
        char item[OW_FORMAT_ITEM];
        char *f;

        if (*p != '%') {
            luaL_addchar(&b, *p++);
            continue;
        }
        if (p[1] == '%') {
            luaL_addchar(&b, '%');
            p += 2;
            continue;
        }
        p++;
        /* %N$ and %NN$: argument N. */
        if (isdigit((unsigned char)p[0])) {
            if (p[1] == '$') {
                arg = p[0] - '0';
                p += 2;
            } else if (isdigit((unsigned char)p[1]) && p[2] == '$') {
                arg = (p[0] - '0') * 10 + (p[1] - '0');
                p += 3;
            }
        }
        arg++;
        p = ow_scan_spec(L, p, form);
        switch (*p++) {
        case 'c':
            sprintf(item, form, (int)luaL_checknumber(L, arg));
            break;
        case 'd':
        case 'i':
            ow_add_long(form);
            sprintf(item, form, (long)luaL_checknumber(L, arg));
            break;
        case 'o':
        case 'u':
        case 'x':
        case 'X':
            ow_add_long(form);
            sprintf(item, form, (unsigned long)luaL_checknumber(L, arg));
            break;
        case 'F':
            for (f = form; *f != '\0'; f++) {
                if (*f == 'F')
                    *f = 'f';
            }
            sprintf(item, form, (double)luaL_checknumber(L, arg));
            break;
        case 'e':
        case 'E':
        case 'f':
        case 'g':
        case 'G':
            sprintf(item, form, (double)luaL_checknumber(L, arg));
            break;
        case 'q':
            ow_add_quoted(L, &b, arg);
            continue;
        case 's': {
            size_t l;
            const char *s = luaL_checklstring(L, arg, &l);
            if (strchr(form, '.') == NULL && l >= 100) {
                /* no precision and too long for the item buffer: the string as it is */
                lua_pushvalue(L, arg);
                luaL_addvalue(&b);
                continue;
            }
            sprintf(item, form, s);
            break;
        }
        default:
            return luaL_error(L, "invalid option in `format'");
        }
        luaL_addlstring(&b, item, strlen(item));
    }
    luaL_pushresult(&b);
    return 1;
}

/* Replaces string.format (the client's string library has only this one). Run before anything copies
 * string.format elsewhere (the compat `format` global). */
void ow_open_format_lib(lua_State *L)
{
    lua_getglobal(L, "string");
    lua_pushcfunction(L, ow_str_format);
    lua_setfield(L, -2, "format");
    lua_pop(L, 1);
}
