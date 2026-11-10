# ccache and mold when they are installed (T-0353): neither is required; without them the build is the same.
# OPENWOW_CCACHE / OPENWOW_MOLD turn either off (e.g. -DOPENWOW_MOLD=OFF to compare link times).
#
# ccache: every agent works in its own worktree (.worktrees/<task>), so the same sources sit under different
# absolute paths. base_dir = this checkout's root makes the paths ccache hashes relative to it, and no hashdir
# leaves the build directory out of the hash, so a fresh worktree reuses what master or another worktree compiled.
# The cost: a hit's debug info names the directory of the build that first compiled it. `ccache -s` shows the hits.
option(OPENWOW_CCACHE "Compile through ccache when it is installed" ON)
option(OPENWOW_MOLD "Link with mold when it is installed" ON)

if(OPENWOW_CCACHE)
    find_program(OPENWOW_CCACHE_PROGRAM ccache)
    if(OPENWOW_CCACHE_PROGRAM)
        set(_ow_launcher "${CMAKE_COMMAND}" -E env "CCACHE_BASEDIR=${CMAKE_SOURCE_DIR}" CCACHE_NOHASHDIR=1
                         "${OPENWOW_CCACHE_PROGRAM}")
        set(CMAKE_C_COMPILER_LAUNCHER ${_ow_launcher})
        set(CMAKE_CXX_COMPILER_LAUNCHER ${_ow_launcher})
        message(STATUS "openwow: compiling through ${OPENWOW_CCACHE_PROGRAM}")
    endif()
endif()

if(OPENWOW_MOLD AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(OPENWOW_MOLD_PROGRAM mold)
    if(OPENWOW_MOLD_PROGRAM)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
            set(CMAKE_LINKER_TYPE MOLD)
        else()
            add_link_options(-fuse-ld=mold)
        endif()
        message(STATUS "openwow: linking with ${OPENWOW_MOLD_PROGRAM}")
    endif()
endif()
