# Hook track: a launcher that starts the original Wow.exe suspended and injects
# openwow_hook.dll, which detours functions inside the original client.
# Built only via the `hook` preset (32-bit Windows, mingw-w64), see docs/re/hook.md.

# libstdc++exp provides std::print's terminal support on mingw.
link_libraries(stdc++exp)

include(FetchContent)
set(FETCHCONTENT_BASE_DIR "$ENV{HOME}/.cache/openwow-deps/hook-mingw32" CACHE PATH "" FORCE)

# MinHook (BSD-2-Clause): x86 inline detours.
FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG        v1.3.4
    GIT_SHALLOW    TRUE
    SYSTEM)
FetchContent_MakeAvailable(minhook)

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
    dll/hooks/capture.cpp)
set_target_properties(openwow_hook PROPERTIES PREFIX "")
target_include_directories(openwow_hook PRIVATE dll)
target_link_libraries(openwow_hook PRIVATE minhook)
target_link_options(openwow_hook PRIVATE -Wl,--kill-at)  # undecorated stdcall export names
openwow_target_warnings(openwow_hook)
