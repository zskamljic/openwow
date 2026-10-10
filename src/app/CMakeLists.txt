add_executable(openwow main.cpp)
target_link_libraries(openwow PRIVATE ow::core ow::gx SDL3::SDL3)
openwow_target_warnings(openwow)
