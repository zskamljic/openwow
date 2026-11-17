add_library(ow_core STATIC
    src/log.cpp
    src/random.cpp
    src/storm_hash.cpp
    src/client_cvars.cpp
    src/cvar.cpp
    src/file.cpp)
add_library(ow::core ALIAS ow_core)
target_include_directories(ow_core PUBLIC include)
openwow_target_warnings(ow_core)
