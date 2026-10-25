add_library(ow_object STATIC
    src/object_manager.cpp
    src/update_report.cpp)
add_library(ow::object ALIAS ow_object)
target_include_directories(ow_object PUBLIC include)
target_link_libraries(ow_object PUBLIC ow::core ow::net)
openwow_target_warnings(ow_object)
