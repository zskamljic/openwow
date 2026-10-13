add_executable(openwow main.cpp input.cpp online.cpp options.cpp scene.cpp)
target_link_libraries(openwow PRIVATE ow::core ow::gx ow::vfs ow::db ow::world ow::client SDL3::SDL3)
openwow_target_warnings(openwow)
