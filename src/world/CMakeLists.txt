find_package(glm CONFIG REQUIRED)

add_library(ow_world STATIC
    src/camera.cpp
    src/terrain.cpp
    src/textures.cpp
    src/wmo.cpp
    src/world.cpp)
add_library(ow::world ALIAS ow_world)
target_include_directories(ow_world PUBLIC include)
target_link_libraries(ow_world PUBLIC ow::core ow::gx ow::formats ow::vfs glm::glm)
openwow_target_warnings(ow_world)
openwow_add_shaders(ow_world
    shaders/terrain.vert
    shaders/terrain.frag
    shaders/wmo.vert
    shaders/wmo.frag
    DEPENDS shaders/scene.glsl)
