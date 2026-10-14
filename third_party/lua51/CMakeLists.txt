# Lua 5.1.5, plus openwow's extensions (ow_*.c). See README.md.
#
# The upstream sources are byte-for-byte Lua 5.1.5 from lua.org. Do not edit them in place: our
# changes live in ow_*.c so that re-vendoring upstream stays a clean overwrite.

# The Win32 and macOS dynamic loaders are not built; we link against the system libm/readline.
# The upstream interpreter core and libraries, minus the three standalone programs
# (lua.c, luac.c, print.c) which would each define main().
add_library(lua51 STATIC
    # core
    src/lapi.c
    src/lcode.c
    src/ldebug.c
    src/ldo.c
    src/ldump.c
    src/lfunc.c
    src/lgc.c
    src/llex.c
    src/lmem.c
    src/lobject.c
    src/lopcodes.c
    src/lparser.c
    src/lstate.c
    src/lstring.c
    src/ltable.c
    src/ltm.c
    src/lundump.c
    src/lvm.c
    src/lzio.c
    # libraries
    src/lauxlib.c
    src/lbaselib.c
    src/ldblib.c
    src/linit.c
    src/liolib.c
    src/lmathlib.c
    src/loadlib.c
    src/loslib.c
    src/lstrlib.c
    src/ltablib.c
    # openwow extensions - WoW's added Lua helpers, recovered from Wow.exe
    src/ow_bit.c
    src/ow_strlib.c
    src/ow_table.c)
add_library(ow::lua51 ALIAS lua51)

target_include_directories(lua51 PUBLIC src)
target_compile_definitions(lua51 PRIVATE LUA_USE_LINUX)

# The upstream sources are Lua 5.1.5 as published and do not compile warning-clean. We do not
# edit them, so silence their warnings rather than the project's.
set(OW_LUA_UPSTREAM_SOURCES
    src/lapi.c src/lcode.c src/ldebug.c src/ldo.c src/ldump.c src/lfunc.c src/lgc.c
    src/llex.c src/lmem.c src/lobject.c src/lopcodes.c src/lparser.c src/lstate.c
    src/lstring.c src/ltable.c src/ltm.c src/lundump.c src/lvm.c src/lzio.c
    src/lauxlib.c src/lbaselib.c src/ldblib.c src/linit.c src/liolib.c
    src/lmathlib.c src/loadlib.c src/loslib.c src/lstrlib.c src/ltablib.c)
set_source_files_properties(${OW_LUA_UPSTREAM_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")

# Our own ow_*.c are held to the project's warning level, not silenced.
openwow_target_warnings(lua51)