add_executable(owbot main.cpp loot_run.cpp)
target_link_libraries(owbot PRIVATE ow::core ow::net ow::client)
openwow_target_warnings(owbot)
