# Hook track: a launcher that starts the original Wow.exe suspended and injects
# openwow_hook.dll, which detours functions inside the original client.
# Built only via the `hook` preset (32-bit Windows, mingw-w64), see docs/re/hook.md.

# libstdc++exp provides std::print's terminal support on mingw.
link_libraries(stdc++exp)

include(FetchShared)
set(FETCHCONTENT_BASE_DIR "${CMAKE_BINARY_DIR}/_deps" CACHE PATH "FetchContent build directory (per build dir)" FORCE)

# MinHook (BSD-2-Clause): x86 inline detours.
openwow_fetch(minhook https://github.com/TsudaKageyu/minhook.git v1.3.4)

add_executable(owlaunch launcher/main.cpp)
target_link_options(owlaunch PRIVATE -municode)
openwow_target_warnings(owlaunch)

add_library(openwow_hook SHARED
    dll/dllmain.cpp
    dll/log.cpp
    dll/hooks.cpp
    dll/module_check.cpp
    dll/hooks/file_io.cpp
    dll/hooks/packets.cpp
    dll/hooks/command.cpp
    dll/hooks/capture.cpp
    dll/hooks/movement.cpp
    dll/hooks/lighting.cpp
    dll/hooks/trajectory.cpp
    dll/hooks/detail.cpp
    dll/hooks/anim.cpp
    dll/hooks/anim_eval.cpp)
set_target_properties(openwow_hook PROPERTIES PREFIX "")
# dll/ is this target's own code. src/formats/include is added for ONE dependency-free
# header, ow/formats/capture_format.hpp: the .owpk container, which our own client
# (ow_net) also writes. The `hook` preset configures only hook/, so src/formats/ is not
# part of this build and there is no ow::capture_format target to link - and none is
# needed, the header is header-only. Never add ow_formats itself: it is a host library.
target_include_directories(openwow_hook PRIVATE dll ${CMAKE_SOURCE_DIR}/src/formats/include)
target_link_libraries(openwow_hook PRIVATE minhook)
target_link_options(openwow_hook PRIVATE -Wl,--kill-at)  # undecorated stdcall export names
openwow_target_warnings(openwow_hook)
