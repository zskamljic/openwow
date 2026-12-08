find_package(glm CONFIG REQUIRED)

add_library(ow_world STATIC
    src/camera.cpp
    src/character.cpp
    src/collision.cpp
    src/wmo_portals.cpp
    src/equipment.cpp
    src/detail.cpp
    src/lighting.cpp
    src/liquid.cpp
    src/liquid_grid.cpp
    src/m2.cpp
    src/m2_animation.cpp
    src/m2_lighting.cpp
    src/model_prep.cpp
    src/particles.cpp
    src/ribbons.cpp
    src/player.cpp
    src/scene_collision.cpp
    src/sphere_grid.cpp
    src/spell_shadow.cpp
    src/sky.cpp
    src/terrain.cpp
    src/textures.cpp
    src/transport_motion.cpp
    src/unit_animator.cpp
    src/unit_split.cpp
    src/animation_map.cpp
    src/wmo_minimap.cpp
    src/unit_motion.cpp
    src/wmo.cpp
    src/world.cpp)
add_library(ow::world ALIAS ow_world)
target_include_directories(ow_world PUBLIC include)
target_link_libraries(ow_world PUBLIC ow::core ow::gx ow::formats ow::vfs ow::db glm::glm)
openwow_target_warnings(ow_world)
openwow_add_shaders(ow_world
    shaders/terrain.vert
    shaders/terrain.frag
    shaders/wmo.vert
    shaders/wmo.frag
    shaders/m2.vert
    shaders/m2.frag
    shaders/sky.vert
    shaders/sky.frag
    shaders/liquid.vert
    shaders/liquid.frag
    shaders/detail.vert
    shaders/detail.frag
    shaders/particle.vert
    shaders/particle.frag
    shaders/projector.vert
    shaders/projector.frag
    DEPENDS shaders/scene.glsl)
