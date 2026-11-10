cmake_minimum_required(VERSION 3.25)

project(openwow
    VERSION 0.0.1
    DESCRIPTION "Open-source reimplementation of the World of Warcraft 3.3.5a (12340) client"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(OPENWOW_BUILD_HOOK   "Build only the hook DLL + launcher (32-bit Windows, use the 'hook' preset)" OFF)
option(OPENWOW_BUILD_TESTS  "Build unit tests"                 ON)
option(OPENWOW_BUILD_TOOLS  "Build developer tools (owtool)"   ON)
option(OPENWOW_WERROR       "Treat warnings as errors"         OFF)

include(CompilerWarnings)

if(OPENWOW_BUILD_HOOK)
    if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
        message(FATAL_ERROR "The hook must be built for 32-bit Windows: cmake --preset hook")
    endif()
    add_subdirectory(hook)
    return()
endif()

include(BuildCache) # ccache and mold when installed; never for the hook (it returned above)
include(Dependencies)
include(Shaders)

add_subdirectory(src)

if(OPENWOW_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
