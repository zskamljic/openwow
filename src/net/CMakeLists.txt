add_library(ow_net STATIC
    src/capture.cpp)
add_library(ow::net ALIAS ow_net)
target_include_directories(ow_net PUBLIC include)
target_link_libraries(ow_net PUBLIC ow::core)
openwow_target_warnings(ow_net)
