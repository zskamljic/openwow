add_library(ow_gx STATIC
    src/device.cpp
    src/glow.cpp
    src/pipelines.cpp
    src/renderer.cpp
    src/resources.cpp
    src/swapchain.cpp
    src/vma.cpp)
add_library(ow::gx ALIAS ow_gx)
target_include_directories(ow_gx PUBLIC include)
target_link_libraries(ow_gx PUBLIC ow::core Vulkan::Headers SDL3::SDL3 PRIVATE vma)
openwow_target_warnings(ow_gx)
openwow_add_shaders(ow_gx
    shaders/triangle.vert
    shaders/triangle.frag
    shaders/post.vert
    shaders/glowBox.frag
    shaders/glowGauss.frag
    shaders/glowComposite.frag
    shaders/glowDeath.frag
    shaders/netherBlur.vert
    shaders/netherBlur.frag
    shaders/netherCombine.frag
    shaders/specialInject.frag
    shaders/specialPropagate.frag
    shaders/specialCombine.vert
    shaders/specialCombine.frag)
