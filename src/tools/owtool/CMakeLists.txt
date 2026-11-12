add_executable(owtool main.cpp adt_cmd.cpp blp_cmd.cpp m2_cmd.cpp ui_cmd.cpp wmo_cmd.cpp)
target_link_libraries(owtool PRIVATE ow::core ow::vfs ow::net ow::object ow::formats ow::db ow::ui)
openwow_target_warnings(owtool)
