# Third-party dependencies.
#
# Policy (see docs/ARCHITECTURE.md#dependencies):
#   * Libraries that every Linux distro ships (SDL3, FreeType, zlib, bzip2, OpenSSL)
#     come from the system via find_package.
#   * Everything else is pinned to a tag via openwow_fetch (cmake/FetchShared.cmake): sources
#     are shared in ~/.cache/openwow-deps/src, builds stay inside each build directory.
#   * Libraries we must modify (e.g. WoW's patched Lua 5.1) are vendored in third_party/.

include(FetchShared)

# Older configurations cached a shared FetchContent base dir; builds must be per build dir.
set(FETCHCONTENT_BASE_DIR "${CMAKE_BINARY_DIR}/_deps" CACHE PATH "FetchContent build directory (per build dir)" FORCE)

find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)

# --- Expat: UI XML (system). The original client parses FrameXML/GlueXML with Expat too, so
# well-formedness errors match ("Couldn't parse XML in %s", docs/re/ui.md).
find_package(EXPAT REQUIRED)

# --- StormLib: MPQ archive reading ------------------------------------------
# Built against the system zlib/bzip2. Unicode off: MPQ paths are ASCII.
set(STORM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(STORM_USE_BUNDLED_LIBRARIES OFF CACHE BOOL "" FORCE)
set(STORM_UNICODE OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
openwow_fetch(stormlib https://github.com/ladislav-zezula/StormLib.git v9.31)
# Its own warnings are not ours to fix, and check.sh fails on any warning in the build log (clang: -Wswitch).
target_compile_options(storm PRIVATE -w)

# --- SDL3: window, input, audio device (system) -----------------------------
find_package(SDL3 REQUIRED CONFIG)

# --- FreeType: TrueType rasterising for the UI's fonts (system) -------------
# The original client has its own rasteriser (docs/re/ui.md); we use FreeType, the way the plan in
# Dependencies.cmake's policy lists it, and read the same Fonts\*.TTF files from the archives.
find_package(Freetype REQUIRED)

# --- Vulkan: headers incl. Vulkan-Hpp RAII wrappers (loader is dlopen'ed at runtime)
openwow_fetch(vulkan_headers https://github.com/KhronosGroup/Vulkan-Headers.git vulkan-sdk-1.4.357.0)

# --- VulkanMemoryAllocator: GPU memory sub-allocation (header-only) ---------
openwow_fetch(vma https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git v3.3.0 NO_ADD)
add_library(vma INTERFACE)
target_include_directories(vma SYSTEM INTERFACE ${vma_SOURCE_DIR}/include)
target_link_libraries(vma INTERFACE Vulkan::Headers)

find_program(GLSLC glslc REQUIRED)

# --- doctest: unit tests ----------------------------------------------------
if(OPENWOW_BUILD_TESTS)
    openwow_fetch(doctest https://github.com/doctest/doctest.git v2.5.3) # 2.5: <version>, not <ciso646> (clang + libstdc++ 16)
endif()

# --- Lua 5.1.5: vendored, because we patch it (see third_party/lua51/README.md) ----
add_subdirectory(third_party/lua51)

# --- dr_mp3: vendored single-header MP3 decoder (third_party/dr_libs/README.md; the user's choice, T-0127) ---
add_subdirectory(third_party/dr_libs)
