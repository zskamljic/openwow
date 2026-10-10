add_executable(openwow main.cpp)
target_link_libraries(openwow PRIVATE ow::core ow::gx ow::vfs ow::world SDL3::SDL3)
openwow_target_warnings(openwow)
