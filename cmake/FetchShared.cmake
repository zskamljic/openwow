# openwow_fetch(<name> <git-url> <tag> [NO_ADD])
#
# Pinned third-party sources shared by every checkout, worktree and preset, with
# builds kept inside each build directory:
#   * sources: ~/.cache/openwow-deps/src/<name>-<tag> (cloned once, under a file lock,
#     marked complete with .ow-complete; never modified afterwards)
#   * builds:  <build dir>/_deps/<name>-build (FetchContent default, per build dir)
# Sharing FetchContent's *build* directories between worktrees/presets (the old setup)
# made concurrent builds race on the same libraries and mixed Debug/Release objects.
#
# Sets <name>_SOURCE_DIR in the caller's scope. Unless NO_ADD is given, the project is
# added with FetchContent_MakeAvailable (as a SYSTEM dependency).
include(FetchContent)

set(OPENWOW_DEPS_CACHE "$ENV{HOME}/.cache/openwow-deps/src" CACHE PATH "Shared source cache for pinned dependencies")

function(openwow_fetch name url tag)
    cmake_parse_arguments(ARG "NO_ADD" "" "" ${ARGN})
    set(dir "${OPENWOW_DEPS_CACHE}/${name}-${tag}")
    file(MAKE_DIRECTORY "${OPENWOW_DEPS_CACHE}")
    file(LOCK "${OPENWOW_DEPS_CACHE}/${name}.lock" GUARD FUNCTION TIMEOUT 600)
    if(NOT EXISTS "${dir}/.ow-complete")
        file(REMOVE_RECURSE "${dir}")
        message(STATUS "openwow: fetching ${name} ${tag}")
        find_package(Git REQUIRED)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -c advice.detachedHead=false clone --quiet --depth 1 --branch "${tag}" "${url}" "${dir}"
            RESULT_VARIABLE rc)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "openwow: cloning ${url} at ${tag} failed")
        endif()
        file(TOUCH "${dir}/.ow-complete")
    endif()
    set(${name}_SOURCE_DIR "${dir}" PARENT_SCOPE)
    if(NOT ARG_NO_ADD)
        string(TOUPPER "${name}" upper)
        set(FETCHCONTENT_SOURCE_DIR_${upper} "${dir}" CACHE PATH "" FORCE)
        FetchContent_Declare(${name} SOURCE_DIR "${dir}" SYSTEM)
        FetchContent_MakeAvailable(${name})
    endif()
endfunction()
