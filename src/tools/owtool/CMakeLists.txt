add_executable(owtool main.cpp)
target_link_libraries(owtool PRIVATE ow::core ow::vfs)
openwow_target_warnings(owtool)
