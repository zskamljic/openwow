/* openwow: Wow's Lua taint tracking (T-0083) and protected-call refusal (T-0101).
 *
 * Wow.exe is stock Lua 5.1.5 with a taint word per value and five extra C functions around it.
 * The value half of the machinery lives in lobject.h (the word in TValue and the copy rule in the
 * setters) and in ltable.c (keys never carry a taint). This file is the API half: issecure,
 * issecurevariable, forceinsecure, securecall and hooksecurefunc, plus the bracket
 * FrameScript_Execute (0x00819210) puts around every script, and the small C surface the rest of
 * openwow can use to ask about or set a taint.
 *
 * A taint names its *source*, as a string: the client stores a pointer to the name in the value,
 * we store a small id and keep the names in this file - which also keeps our 64-bit TValue at 16
 * bytes (the id lands in the padding stock Lua 5.1 already has). 0 is "secure".
 *
 * Recovered from Wow.exe 12340 and then checked by driving the running client. The addresses, the
 * decompiled logic and every answer quoted below are recorded in docs/re/lua.md; the one place we
 * knowingly differ from the client is noted there too (a bare constant written in a tainted
 * context is secure in the client, tainted here). None of this is copied from another
 * implementation.
 */

#include <stddef.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "ow_lua.h"

#include "lstate.h"   /* lua_State's stack pointers: the taint setters work on raw slots */
#include "lobject.h"  /* TValue.ow_taint, and the two globals this file defines */

/* The client's forced-taint source, byte for byte (Script_forceinsecure @ 0x00816F00). Every state
 * has it as id 1. */
#define OW_TAINT_FORCED 1
static const char ow_taint_forced_name[] = "*** TaintForced ***";

/* ---------------------------------------------------------------- per-state taint

 * The client keeps its context in two globals (it has one Lua state). Each of our states has its
 * own context and its own source names, kept in its registry so that they live and die with it:
 *
 *   registry[&ow_context_key] = full userdata holding the state's ow_TaintContext
 *   registry[&ow_names_key]   = { [1] = "*** TaintForced ***", [id] = name, [name] = id }
 *
 * The VM's value setters reach the context through `ow_taint_active` (lobject.h), which the
 * execution bracket points at the running state's context.
 */

static ow_TaintContext ow_taint_default = {0, 0, 0};
ow_TaintContext *ow_taint_active = &ow_taint_default;

static const char ow_context_key = 0;
static const char ow_names_key = 0;

/* Registry bookkeeping must neither be tainted nor taint anything: run it with a context of its
 * own that is secure and outside any section, so the copy rule leaves every value at 0. */
#define OW_QUIET_BEGIN { ow_TaintContext ow_quiet = {0, 0, 0}; ow_TaintContext *ow_loud = ow_taint_active; \
                         ow_taint_active = &ow_quiet;
#define OW_QUIET_END     ow_taint_active = ow_loud; }

/* The state's names table on the stack top (created with the forced source on first use). Quiet. */
static void ow_push_names(lua_State *L)
{
    lua_pushlightuserdata(L, (void *)&ow_names_key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushstring(L, ow_taint_forced_name);
    lua_rawseti(L, -2, OW_TAINT_FORCED);
    lua_pushstring(L, ow_taint_forced_name);
    lua_pushinteger(L, OW_TAINT_FORCED);
    lua_rawset(L, -3);
    lua_pushlightuserdata(L, (void *)&ow_names_key);
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/* The state's context, created secure on first use. */
static ow_TaintContext *ow_context_of(lua_State *L)
{
    ow_TaintContext *context;
    OW_QUIET_BEGIN
    lua_pushlightuserdata(L, (void *)&ow_context_key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    context = (ow_TaintContext *)lua_touserdata(L, -1);
    lua_pop(L, 1);
    if (context == NULL) {
        lua_pushlightuserdata(L, (void *)&ow_context_key);
        context = (ow_TaintContext *)lua_newuserdata(L, sizeof(ow_TaintContext));
        context->current = 0;
        context->section = 0;
        context->blocking = 0;
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    OW_QUIET_END
    return context;
}

/* ---------------------------------------------------------------- the small C surface

 * Everything in this section is for openwow's own use (the frame-script executor, the addon
 * loader, tests). None of it exists in the client under these names.
 */

int ow_taint_intern(lua_State *L, const char *name)
{
    int id;
    if (name == NULL)
        return 0;
    OW_QUIET_BEGIN
    ow_push_names(L);
    lua_getfield(L, -1, name);
    id = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    if (id == 0) {
        /* The names table holds both directions, so its length counts the ids handed out. */
        id = (int)lua_objlen(L, -1) + 1;
        lua_pushstring(L, name);   /* the state's own copy: the caller's string may go away */
        lua_rawseti(L, -2, id);
        lua_pushinteger(L, id);
        lua_setfield(L, -2, name);
    }
    lua_pop(L, 1);
    OW_QUIET_END
    return id;
}

const char *ow_taint_name(lua_State *L, int taint)
{
    const char *name;
    if (taint <= 0)
        return NULL;
    OW_QUIET_BEGIN
    ow_push_names(L);
    lua_rawgeti(L, -1, taint);
    name = lua_tostring(L, -1);   /* anchored in the names table, so valid while the state lives */
    lua_pop(L, 2);
    OW_QUIET_END
    return name;
}

int ow_taint_get(lua_State *L)
{
    return ow_context_of(L)->current;
}

void ow_taint_set(lua_State *L, int taint)
{
    ow_context_of(L)->current = taint;
}

/* ---------------------------------------------------------------- protected calls (T-0101)

 * Script_CheckProtected 0x005191C0 asks the same question of every protected C entry, but with a
 * `kind` that decides whether the game-state words can excuse the taint. The two words the client
 * reads are CSimpleTop+0x1250 (protected state may change) and +0x124C (not in combat lockdown);
 * they belong to the game, so our caller supplies them instead. Unknown kinds fall through as in
 * the client: allowed. */
static int ow_protected_signal(int kind, int stateAllowed, int combatAllowed)
{
    if ((kind >= 0 && kind <= 5) || kind == 0x10 || kind == 0x11)
        return 0; /* always protected: ADDON_ACTION_FORBIDDEN */
    if ((kind >= 6 && kind <= 9) || kind == 0xF || (kind >= 0x12 && kind <= 0x15) || kind == 0x17)
        return stateAllowed ? -1 : 1; /* ADDON_ACTION_BLOCKED */
    if ((kind >= 0xB && kind <= 0xE) || kind == 0x16)
        return combatAllowed ? -1 : 2; /* ADDON_ACTION_BLOCKED */
    return -1;
}

int ow_taint_check_protected(lua_State *L, int kind, int stateAllowed, int combatAllowed,
                             ow_BlockedAction *action)
{
    const int taint = ow_taint_active->current;
    int signal;
    if (taint == 0)
        return 1;
    signal = ow_protected_signal(kind, stateAllowed, combatAllowed);
    if (signal < 0)
        return 1;
    /* Script_SignalBlockedAction 0x00513530 has a reentry guard: a handler that itself calls a
     * protected function is refused too, but does not fire a second event. */
    if (ow_taint_active->blocking != 0)
        return -1;
    ow_taint_active->blocking = 1;
    if (action != NULL) {
        action->source = ow_taint_name(L, taint);
        if (action->source == NULL)
            action->source = ""; /* the client's macro source is the empty string */
        action->signal = signal;
    }
    return 0;
}

void ow_taint_signal_done(lua_State *L)
{
    (void)L;
    ow_taint_active->blocking = 0;
}

/* FrameScript_Execute's bracket: a script starts with no taint at all and the caller's context
 * comes back when it returns. That is why forceinsecure() only lasts for the current execution,
 * while the taints of the *values* a script stored stay behind for later scripts to find. It also
 * makes `L`'s context the one the VM uses until the matching ow_taint_end(). */
ow_TaintScope ow_taint_begin(lua_State *L)
{
    ow_TaintContext *context = ow_context_of(L);
    ow_TaintScope scope;
    scope.previous = ow_taint_active;
    scope.current = context->current;
    ow_taint_active = context;
    context->section++;
    if (context->section != 0)
        context->current = 0;
    return scope;
}

void ow_taint_end(lua_State *L, ow_TaintScope scope)
{
    ow_TaintContext *context = ow_context_of(L);
    if (context->section != 0)
        context->current = scope.current;
    context->section--;
    if (context->section < 1)
        context->section = 0;
    ow_taint_active = (ow_TaintContext *)scope.previous;
}

/* Set the taint of a stack slot - the client's FUN_0084F0D0 (index2adr(L, idx), then the word at
 * +0xC). Only stack slots are needed here, so pseudo-indices are not handled. */
static void ow_taint_set_slot(lua_State *L, int idx, int taint)
{
    StkId o;
    if (idx > 0)
        o = L->base + (idx - 1);
    else if (idx < 0 && -idx <= L->top - L->base)
        o = L->top + idx;
    else
        return;
    if (o >= L->top)
        return;
    o->ow_taint = taint;
}

/* ---------------------------------------------------------------- the five functions

 * The client registers them as globals (registration array 0x00A443A8, next to the str* helpers);
 * there is no `taint` table in the client, so ow_open_taint_lib() creates none.
 */

/* issecure() -> 1 or nil. Asks whether the *current context* is tainted, i.e. whether this code
 * is running as a result of insecure code. Nested Lua calls see the same answer (the context is
 * global), and a later execution starts secure again. */
static int ow_lua_issecure(lua_State *L)
{
    if (ow_taint_active->current == 0)
        lua_pushnumber(L, 1.0);
    else
        lua_pushnil(L);
    return 1;
}

/* forceinsecure() -> nothing. Taints the rest of the current execution, nested calls included.
 * The client's own helper for testing taint handling; addons cannot call it (it exists so the
 * client's UI code can deliberately run an insecure path). */
static int ow_lua_forceinsecure(lua_State *L)
{
    (void)L;
    ow_taint_active->current = OW_TAINT_FORCED;
    return 0;
}

/* issecurevariable([table,] "name") -> (1, nil) or (nil, source).
 *
 * Reports the taint of the *value* stored in `table[name]` (the globals table when the first
 * argument is not one), not of the current context: a value stored before the taint arrived stays
 * secure, and a missing name is always secure. Numbers are accepted as names, as every Lua string
 * argument is.
 *
 * The lookup has to see the stored value's own taint, so it runs with the context zeroed: the
 * value-copy rule hands a tainted value's taint to the context, and we read it back out. That is
 * exactly the client's sequence (save the context, zero it, rawget, read it back, restore). */
static int ow_lua_issecurevariable(lua_State *L)
{
    const char *name;
    int saved, taint;

    if (lua_type(L, 1) != LUA_TTABLE) {
        lua_pushvalue(L, LUA_GLOBALSINDEX);
        lua_insert(L, 1);
    }
    if (!lua_isstring(L, 2))
        return luaL_error(L, "Usage: issecurevariable([table,] \"variable\")");
    name = lua_tolstring(L, 2, NULL);

    saved = ow_taint_active->current;
    ow_taint_active->section++;
    if (ow_taint_active->section != 0)
        ow_taint_active->current = 0;

    lua_pushstring(L, name);
    lua_rawget(L, 1);
    taint = ow_taint_active->current;   /* whatever the copy rule saw when the value was fetched */
    lua_settop(L, -3);          /* drop the fetched value (the client does the same) */

    if (ow_taint_active->section != 0)
        ow_taint_active->current = saved;
    ow_taint_active->section--;
    if (ow_taint_active->section < 1)
        ow_taint_active->section = 0;

    if (taint == 0) {
        lua_pushnumber(L, 1.0);
        lua_pushnil(L);
    }
    else {
        lua_pushnil(L);
        lua_pushstring(L, ow_taint_name(L, taint));
    }
    return 2;
}

/* The error handler securecall installs. The client pushes its own from the registry, and its
 * effect is what this one does: report nothing, so a failed securecall returns no values and the
 * error goes unlogged. */
static int ow_securecall_error(lua_State *L)
{
    (void)L;
    return 0;
}

/* securecall([name,] f, ...) -> f's results, or nothing if f raised an error.
 *
 * The call is protected and the caller's taint is stamped onto the results afterwards, so calling
 * an insecure function through securecall does not spread the taint to this context. Note that the
 * *callee* keeps whatever taint it had (issecure() inside a securecall in tainted code is still
 * nil, measured): this protects the caller, not the callee. */
static int ow_lua_securecall(lua_State *L)
{
    int saved = ow_taint_active->current;
    int i, n, status;

    ow_taint_active->section++;
    if (lua_isstring(L, 1)) {
        /* The "[name,]" form: the name of a global function to call. The client pushes the name,
         * looks it up, removes the argument and moves the function to slot 1. */
        const char *name = lua_tolstring(L, 1, NULL);
        lua_pushstring(L, name);
        lua_gettable(L, LUA_GLOBALSINDEX);
        lua_remove(L, 1);
        lua_insert(L, 1);
    }
    if (lua_gettop(L) == 0)
        lua_pushnil(L);   /* nothing to call: let the protected call report it */

    lua_pushcfunction(L, ow_securecall_error);
    lua_insert(L, 1);     /* the handler has to sit below the function */
    status = lua_pcall(L, lua_gettop(L) - 2, LUA_MULTRET, 1);

    if (status != 0) {
        lua_settop(L, 0);
        n = 0;
    }
    else {
        /* The protected call leaves the error handler where it was put, below the results. */
        lua_remove(L, 1);
        n = lua_gettop(L);
        for (i = 1; i <= n; i++)
            ow_taint_set_slot(L, i, saved);   /* the caller's taint, not the callee's */
    }

    if (ow_taint_active->section != 0)
        ow_taint_active->current = saved;
    ow_taint_active->section--;
    if (ow_taint_active->section < 1)
        ow_taint_active->section = 0;
    return n;
}

/* The function hooksecurefunc installs. Upvalue 1 is the original, upvalue 2 the hook. The
 * original runs first with all the caller's arguments, then the hook runs with the same arguments
 * and its results are dropped, then the original's results come back unchanged.
 *
 * Both are called unprotected, as in the client: an error in either reaches the caller. */
static int ow_hooksecure_call(lua_State *L)
{
    int nargs = lua_gettop(L);
    int i, nres;

    /* The hook runs after the original but with the same arguments, so keep a copy of the
     * arguments below the call. The VM takes the function to call from just under the arguments,
     * so the stack is built as:  a1..an s1..sn orig b1..bn */
    for (i = 1; i <= nargs; i++)
        lua_pushvalue(L, i);                    /* s1..sn, the copy the hook will get */
    lua_pushvalue(L, lua_upvalueindex(1));      /* the original */
    for (i = nargs + 1; i <= 2 * nargs; i++)
        lua_pushvalue(L, i);                    /* b1..bn, its arguments */
    lua_call(L, nargs, LUA_MULTRET);            /* the original's results replace b1..bn */

    nres = lua_gettop(L) - 2 * nargs;           /* a1..an and s1..sn stay below them */

    lua_pushvalue(L, lua_upvalueindex(2));      /* the hook */
    for (i = nargs + 1; i <= 2 * nargs; i++)
        lua_pushvalue(L, i);                    /* the saved arguments, for it this time */
    lua_call(L, nargs, 0);                      /* and its results are dropped */

    return nres;
}

/* hooksecurefunc([table,] "name", hook) -> nothing. Replaces table[name] with a closure over the
 * original and the hook. Hook it twice and both hooks run: the second call wraps the first
 * wrapper.
 *
 * The original is looked up with the context zeroed and the wrapper's upvalues are stamped with
 * the original's taint (and the hook with *our* taint). That is the client's sequence, and it is
 * observable: an addon hooking a Blizzard function in tainted code leaves a wrapper that spreads
 * the taint to whoever calls it (measured - a fresh, secure execution that calls the hooked
 * function ends up insecure), while the original itself stays as secure as it was. */
static int ow_lua_hooksecurefunc(lua_State *L)
{
    const char *name;
    int saved, original_taint;

    if (lua_type(L, 1) != LUA_TTABLE) {
        lua_pushvalue(L, LUA_GLOBALSINDEX);
        lua_insert(L, 1);
    }
    if (!lua_isstring(L, 2) || !lua_isfunction(L, 3))
        return luaL_error(L, "Usage: hooksecurefunc([table,] \"function\", hookfunc)");
    name = lua_tolstring(L, 2, NULL);

    saved = ow_taint_active->current;
    ow_taint_active->section++;
    if (ow_taint_active->section != 0)
        ow_taint_active->current = 0;

    lua_settop(L, 3);
    lua_getfield(L, 1, name);          /* the original, with its own taint and not ours */
    original_taint = ow_taint_active->current;

    if (ow_taint_active->section != 0)
        ow_taint_active->current = saved;
    ow_taint_active->section--;
    if (ow_taint_active->section < 1)
        ow_taint_active->section = 0;

    if (!lua_isfunction(L, -1))
        return luaL_error(L, "hooksecurefunc(): %s is not a function", name);

    ow_taint_set_slot(L, -1, original_taint);   /* the original */
    ow_taint_set_slot(L, 3, saved);             /* the hook gets our taint */
    lua_pushvalue(L, -1);
    lua_pushvalue(L, 3);
    lua_pushcclosure(L, ow_hooksecure_call, 2);
    ow_taint_set_slot(L, -1, original_taint);   /* and so does the wrapper */
    lua_setfield(L, 1, name);
    return 0;
}

/* ---------------------------------------------------------------- registration */

static const struct luaL_reg ow_taint_lib[] = {
    {"issecure", ow_lua_issecure},
    {"issecurevariable", ow_lua_issecurevariable},
    {"forceinsecure", ow_lua_forceinsecure},
    {"securecall", ow_lua_securecall},
    {"hooksecurefunc", ow_lua_hooksecurefunc},
    {NULL, NULL},
};

/* Pushes the five into a fresh table. Handy for a caller that wants them without the globals; the
 * client itself never builds such a table. */
int ow_open_taint(lua_State *L)
{
    lua_newtable(L);
    luaL_register(L, NULL, ow_taint_lib);
    return 1;
}

/* Registers them as the globals the client has. */
void ow_open_taint_lib(lua_State *L)
{
    int i;
    for (i = 0; ow_taint_lib[i].name != NULL; i++) {
        lua_pushstring(L, ow_taint_lib[i].name);
        lua_pushcfunction(L, ow_taint_lib[i].func);
        lua_settable(L, LUA_GLOBALSINDEX);
    }
}
