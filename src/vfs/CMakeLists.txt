add_library(ow_vfs STATIC
    src/filesystem.cpp)
add_library(ow::vfs ALIAS ow_vfs)
target_include_directories(ow_vfs PUBLIC include)
target_link_libraries(ow_vfs PUBLIC ow::core PRIVATE storm)
openwow_target_warnings(ow_vfs)
