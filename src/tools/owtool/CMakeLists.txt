add_executable(owtool main.cpp blp_cmd.cpp m2_cmd.cpp)
target_link_libraries(owtool PRIVATE ow::core ow::vfs ow::net ow::object ow::formats ow::db)
openwow_target_warnings(owtool)
