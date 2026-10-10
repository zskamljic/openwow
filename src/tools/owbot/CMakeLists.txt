add_executable(owbot main.cpp)
target_link_libraries(owbot PRIVATE ow::core ow::net)
openwow_target_warnings(owbot)
