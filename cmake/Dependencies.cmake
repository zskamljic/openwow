# Third-party dependencies.
#
# Policy (see docs/ARCHITECTURE.md#dependencies):
#   * Libraries that every Linux distro ships (SDL3, FreeType, zlib, bzip2, OpenSSL)
#     come from the system via find_package.
#   * Everything else is pinned with FetchContent. Pin to a tag, never a branch.
#   * Sources are cached in ~/.cache/openwow-deps so that every git worktree shares
#     one download (override with -DFETCHCONTENT_BASE_DIR=...).
#   * Libraries we must modify (e.g. WoW's patched Lua 5.1) are vendored in third_party/.

include(FetchContent)

if(NOT DEFINED FETCHCONTENT_BASE_DIR OR FETCHCONTENT_BASE_DIR STREQUAL "${CMAKE_BINARY_DIR}/_deps")
    set(FETCHCONTENT_BASE_DIR "$ENV{HOME}/.cache/openwow-deps/${CMAKE_SYSTEM_NAME}-${CMAKE_CXX_COMPILER_ID}"
        CACHE PATH "Shared FetchContent download/build directory" FORCE)
endif()

find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)

# --- StormLib: MPQ archive reading ------------------------------------------
# Built against the system zlib/bzip2. Unicode off: MPQ paths are ASCII.
set(STORM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(STORM_USE_BUNDLED_LIBRARIES OFF CACHE BOOL "" FORCE)
set(STORM_UNICODE OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(stormlib
    GIT_REPOSITORY https://github.com/ladislav-zezula/StormLib.git
    GIT_TAG        v9.31
    GIT_SHALLOW    TRUE
    SYSTEM)
FetchContent_MakeAvailable(stormlib)

# --- doctest: unit tests ----------------------------------------------------
if(OPENWOW_BUILD_TESTS)
    FetchContent_Declare(doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.4.12
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(doctest)
endif()
