/*
** $Id: lobject.h,v 2.20.1.2 2008/08/06 13:29:48 roberto Exp $
** Type definitions for Lua objects
** See Copyright Notice in lua.h
*/


#ifndef lobject_h
#define lobject_h


#include <stdarg.h>


#include "llimits.h"
#include "lua.h"


/* tags for values visible from Lua */
#define LAST_TAG	LUA_TTHREAD

#define NUM_TAGS	(LAST_TAG+1)


/*
** Extra tags for non-values
*/
#define LUA_TPROTO	(LAST_TAG+1)
#define LUA_TUPVAL	(LAST_TAG+2)
#define LUA_TDEADKEY	(LAST_TAG+3)


/*
** Union of all collectable objects
*/
typedef union GCObject GCObject;


/*
** Common Header for all collectable objects (in macro form, to be
** included in other objects)
*/
#define CommonHeader	GCObject *next; lu_byte tt; lu_byte marked


/*
** Common header in struct form
*/
typedef struct GCheader {
  CommonHeader;
} GCheader;




/*
** Union of all Lua values
*/
typedef union {
  GCObject *gc;
  void *p;
  lua_Number n;
  int b;
} Value;


/*
** Tagged Values
**
** openwow: Wow.exe carries a taint source next to every value - a word at offset 0xC of its
** 16-byte TValue (value, then tt, then the taint), which is why the copy rule below shows up
** inlined in the client's decompiled VM. 0 means "secure"; anything else names the source of the
** taint, and issecurevariable() hands that name back to Lua.
**
** We store the same word as a small integer id (ow_taint.c keeps the id -> name table), which
** also keeps a 64-bit TValue at 16 bytes: the field lands in the padding that stock Lua 5.1
** already has after `tt`. The client's 32-bit build is 12 bytes + the same word = 16.
**
** This is the ONE deliberate deviation from upstream lua-5.1.5 in this directory: a per-value
** field cannot be added from outside the struct. Keep it to this block and to the OW_TAINT_*
** lines in the setters below, so a re-vendor stays a mechanical re-apply. Everything else of ours
** lives in the ow_*.c files. See docs/re/lua.md and T-0083.
*/

#define TValuefields	Value value; int tt; int ow_taint

typedef struct lua_TValue {
  TValuefields;
} TValue;


/* Macros to test type */
#define ttisnil(o)	(ttype(o) == LUA_TNIL)
#define ttisnumber(o)	(ttype(o) == LUA_TNUMBER)
#define ttisstring(o)	(ttype(o) == LUA_TSTRING)
#define ttistable(o)	(ttype(o) == LUA_TTABLE)
#define ttisfunction(o)	(ttype(o) == LUA_TFUNCTION)
#define ttisboolean(o)	(ttype(o) == LUA_TBOOLEAN)
#define ttisuserdata(o)	(ttype(o) == LUA_TUSERDATA)
#define ttisthread(o)	(ttype(o) == LUA_TTHREAD)
#define ttislightuserdata(o)	(ttype(o) == LUA_TLIGHTUSERDATA)

/* Macros to access values */
#define ttype(o)	((o)->tt)
#define gcvalue(o)	check_exp(iscollectable(o), (o)->value.gc)
#define pvalue(o)	check_exp(ttislightuserdata(o), (o)->value.p)
#define nvalue(o)	check_exp(ttisnumber(o), (o)->value.n)
#define rawtsvalue(o)	check_exp(ttisstring(o), &(o)->value.gc->ts)
#define tsvalue(o)	(&rawtsvalue(o)->tsv)
#define rawuvalue(o)	check_exp(ttisuserdata(o), &(o)->value.gc->u)
#define uvalue(o)	(&rawuvalue(o)->uv)
#define clvalue(o)	check_exp(ttisfunction(o), &(o)->value.gc->cl)
#define hvalue(o)	check_exp(ttistable(o), &(o)->value.gc->h)
#define bvalue(o)	check_exp(ttisboolean(o), (o)->value.b)
#define thvalue(o)	check_exp(ttisthread(o), &(o)->value.gc->th)

#define l_isfalse(o)	(ttisnil(o) || (ttisboolean(o) && bvalue(o) == 0))

/*
** for internal debug only
*/
#define checkconsistency(obj) \
  lua_assert(!iscollectable(obj) || (ttype(obj) == (obj)->value.gc->gch.tt))

#define checkliveness(g,obj) \
  lua_assert(!iscollectable(obj) || \
  ((ttype(obj) == (obj)->value.gc->gch.tt) && !isdead(g, (obj)->value.gc)))


/*
** openwow: the two pieces of taint state the value copies below need (docs/re/lua.md).
**
** `current` is the current context's taint id (0 = secure) - Wow.exe's DAT_00d4139c.
** `section` is the nesting depth of the taint-tracking sections (the client's
** DAT_00d413a0): FrameScript_Execute brackets every script with it, the secure helpers bump it
** around a lookup or a call, and outside a section the value -> context direction is off. The
** client also has a second flag, DAT_00d413a4, that suppresses the value -> context direction
** while the VM shuffles values; we do not model it (it was not observable from the API).
**
** The rule, read off the client's own copy sites (lua_insert, lua_remove, ...):
**
**   copying an untainted value in  -> the target takes the *current* context's taint
**   copying a tainted value        -> the target keeps it, and (in a section) the context
**                                     becomes tainted as well
**
** That first direction is what makes a value read out of a table in a tainted context tainted,
** and the second is what makes issecurevariable() able to *see* a stored value's taint: it zeroes
** the context, does the lookup, and reads the context back.
**
** Known divergence from the client: writing a bare constant (`x = 1`) into a table while the
** context is tainted leaves that value secure in Wow.exe but tainted here - their constant-load
** path does not run the rule, and a value copy cannot tell a constant from a read. Ours is the
** conservative direction (more taint, never less). Measured, recorded in docs/re/lua.md.
**
** The client has one Lua state, so its two words are globals. Ours belong to each lua_State
** (ow_taint.c keeps them in the state's registry); `ow_taint_active` points at the context of the
** state that is running a script, switched by ow_taint_begin()/ow_taint_end() - the bracket every
** script runs in, as FrameScript_Execute does in the client. Outside any bracket it points at a
** shared default context. One thread runs Lua at a time. `blocking` is the per-state copy of the
** client's blocked-action reentry guard 0x00BD0C68 (T-0101); protected calls stay outside the VM.
*/
typedef struct ow_TaintContext {
  int current;
  int section;
  int blocking; /* a blocked-action event is already being signalled (T-0101) */
} ow_TaintContext;

extern ow_TaintContext *ow_taint_active;

#define OW_TAINT_COPY(o1, o2) \
  { int i_ot=(o2)->ow_taint; \
    (o1)->ow_taint = i_ot ? i_ot : ow_taint_active->current; \
    if (i_ot && ow_taint_active->section) ow_taint_active->current = i_ot; }

/* A value that is being created from nothing (pushnil, a new table, a C return, ...) is as
** tainted as the context that created it. */
#define OW_TAINT_NEW(o1) ((o1)->ow_taint = ow_taint_active->current)


/* Macros to set values.
** openwow: upstream's setnilvalue is an *expression* and is used as an unbraced if/while body
** (ldebug.c, lcode.c), so it has to stay one - but it must also evaluate its argument exactly
** once, because three call sites pass `L->top++` or `&f->k[oldsize++]`. A macro that mentions its
** argument twice (the obvious comma expression) increments those twice and leaves uninitialised
** constant slots behind for the GC to trip over. Hence a function.
**
** It takes a void* because ltable.c passes the node key, an anonymous struct whose first fields
** are TValuefields (upstream's macro writes through whatever pointer it is given). */
static inline void ow_setnilvalue(void *p)
{
  TValue *o = (TValue *)p;
  o->tt = LUA_TNIL;
  OW_TAINT_NEW(o);
}

#define setnilvalue(obj)	ow_setnilvalue(obj)

#define setnvalue(obj,x) \
  { TValue *i_o=(obj); i_o->value.n=(x); i_o->tt=LUA_TNUMBER; OW_TAINT_NEW(i_o); }

#define setpvalue(obj,x) \
  { TValue *i_o=(obj); i_o->value.p=(x); i_o->tt=LUA_TLIGHTUSERDATA; OW_TAINT_NEW(i_o); }

#define setbvalue(obj,x) \
  { TValue *i_o=(obj); i_o->value.b=(x); i_o->tt=LUA_TBOOLEAN; OW_TAINT_NEW(i_o); }

#define setsvalue(L,obj,x) \
  { TValue *i_o=(obj); \
    i_o->value.gc=cast(GCObject *, (x)); i_o->tt=LUA_TSTRING; \
    checkliveness(G(L),i_o); OW_TAINT_NEW(i_o); }

#define setuvalue(L,obj,x) \
  { TValue *i_o=(obj); \
    i_o->value.gc=cast(GCObject *, (x)); i_o->tt=LUA_TUSERDATA; \
    checkliveness(G(L),i_o); OW_TAINT_NEW(i_o); }

#define setthvalue(L,obj,x) \
  { TValue *i_o=(obj); \
    i_o->value.gc=cast(GCObject *, (x)); i_o->tt=LUA_TTHREAD; \
    checkliveness(G(L),i_o); OW_TAINT_NEW(i_o); }

#define setclvalue(L,obj,x) \
  { TValue *i_o=(obj); \
    i_o->value.gc=cast(GCObject *, (x)); i_o->tt=LUA_TFUNCTION; \
    checkliveness(G(L),i_o); OW_TAINT_NEW(i_o); }

#define sethvalue(L,obj,x) \
  { TValue *i_o=(obj); \
    i_o->value.gc=cast(GCObject *, (x)); i_o->tt=LUA_TTABLE; \
    checkliveness(G(L),i_o); OW_TAINT_NEW(i_o); }

#define setptvalue(L,obj,x) \
  { TValue *i_o=(obj); \
    i_o->value.gc=cast(GCObject *, (x)); i_o->tt=LUA_TPROTO; \
    checkliveness(G(L),i_o); OW_TAINT_NEW(i_o); }




#define setobj(L,obj1,obj2) \
  { const TValue *o2=(obj2); TValue *o1=(obj1); \
    o1->value = o2->value; o1->tt=o2->tt; \
    OW_TAINT_COPY(o1, o2); \
    checkliveness(G(L),o1); }


/*
** different types of sets, according to destination
*/

/* from stack to (same) stack */
#define setobjs2s	setobj
/* to stack (not from same stack) */
#define setobj2s	setobj
#define setsvalue2s	setsvalue
#define sethvalue2s	sethvalue
#define setptvalue2s	setptvalue
/* from table to same table */
#define setobjt2t	setobj
/* to table */
#define setobj2t	setobj
/* to new object */
#define setobj2n	setobj
#define setsvalue2n	setsvalue

#define setttype(obj, tt) (ttype(obj) = (tt))


#define iscollectable(o)	(ttype(o) >= LUA_TSTRING)



typedef TValue *StkId;  /* index to stack elements */


/*
** String headers for string table
*/
typedef union TString {
  L_Umaxalign dummy;  /* ensures maximum alignment for strings */
  struct {
    CommonHeader;
    lu_byte reserved;
    unsigned int hash;
    size_t len;
  } tsv;
} TString;


#define getstr(ts)	cast(const char *, (ts) + 1)
#define svalue(o)       getstr(rawtsvalue(o))



typedef union Udata {
  L_Umaxalign dummy;  /* ensures maximum alignment for `local' udata */
  struct {
    CommonHeader;
    struct Table *metatable;
    struct Table *env;
    size_t len;
  } uv;
} Udata;




/*
** Function Prototypes
*/
typedef struct Proto {
  CommonHeader;
  TValue *k;  /* constants used by the function */
  Instruction *code;
  struct Proto **p;  /* functions defined inside the function */
  int *lineinfo;  /* map from opcodes to source lines */
  struct LocVar *locvars;  /* information about local variables */
  TString **upvalues;  /* upvalue names */
  TString  *source;
  int sizeupvalues;
  int sizek;  /* size of `k' */
  int sizecode;
  int sizelineinfo;
  int sizep;  /* size of `p' */
  int sizelocvars;
  int linedefined;
  int lastlinedefined;
  GCObject *gclist;
  lu_byte nups;  /* number of upvalues */
  lu_byte numparams;
  lu_byte is_vararg;
  lu_byte maxstacksize;
} Proto;


/* masks for new-style vararg */
#define VARARG_HASARG		1
#define VARARG_ISVARARG		2
#define VARARG_NEEDSARG		4


typedef struct LocVar {
  TString *varname;
  int startpc;  /* first point where variable is active */
  int endpc;    /* first point where variable is dead */
} LocVar;



/*
** Upvalues
*/

typedef struct UpVal {
  CommonHeader;
  TValue *v;  /* points to stack or to its own value */
  union {
    TValue value;  /* the value (when closed) */
    struct {  /* double linked list (when open) */
      struct UpVal *prev;
      struct UpVal *next;
    } l;
  } u;
} UpVal;


/*
** Closures
*/

#define ClosureHeader \
	CommonHeader; lu_byte isC; lu_byte nupvalues; GCObject *gclist; \
	struct Table *env

typedef struct CClosure {
  ClosureHeader;
  lua_CFunction f;
  TValue upvalue[1];
} CClosure;


typedef struct LClosure {
  ClosureHeader;
  struct Proto *p;
  UpVal *upvals[1];
} LClosure;


typedef union Closure {
  CClosure c;
  LClosure l;
} Closure;


#define iscfunction(o)	(ttype(o) == LUA_TFUNCTION && clvalue(o)->c.isC)
#define isLfunction(o)	(ttype(o) == LUA_TFUNCTION && !clvalue(o)->c.isC)


/*
** Tables
*/

typedef union TKey {
  struct {
    TValuefields;
    struct Node *next;  /* for chaining */
  } nk;
  TValue tvk;
} TKey;


typedef struct Node {
  TValue i_val;
  TKey i_key;
} Node;


typedef struct Table {
  CommonHeader;
  lu_byte flags;  /* 1<<p means tagmethod(p) is not present */ 
  lu_byte lsizenode;  /* log2 of size of `node' array */
  struct Table *metatable;
  TValue *array;  /* array part */
  Node *node;
  Node *lastfree;  /* any free position is before this position */
  GCObject *gclist;
  int sizearray;  /* size of `array' array */
} Table;



/*
** `module' operation for hashing (size is always a power of 2)
*/
#define lmod(s,size) \
	(check_exp((size&(size-1))==0, (cast(int, (s) & ((size)-1)))))


#define twoto(x)	(1<<(x))
#define sizenode(t)	(twoto((t)->lsizenode))


#define luaO_nilobject		(&luaO_nilobject_)

LUAI_DATA const TValue luaO_nilobject_;

#define ceillog2(x)	(luaO_log2((x)-1) + 1)

LUAI_FUNC int luaO_log2 (unsigned int x);
LUAI_FUNC int luaO_int2fb (unsigned int x);
LUAI_FUNC int luaO_fb2int (int x);
LUAI_FUNC int luaO_rawequalObj (const TValue *t1, const TValue *t2);
LUAI_FUNC int luaO_str2d (const char *s, lua_Number *result);
LUAI_FUNC const char *luaO_pushvfstring (lua_State *L, const char *fmt,
                                                       va_list argp);
LUAI_FUNC const char *luaO_pushfstring (lua_State *L, const char *fmt, ...);
LUAI_FUNC void luaO_chunkid (char *out, const char *source, size_t len);


#endif

