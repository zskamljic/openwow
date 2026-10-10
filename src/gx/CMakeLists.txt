# Shaders: GLSL -> SPIR-V words (glslc -mfmt=num) -> embedded C++ arrays in <build>/shaders/<name>_<stage>.hpp
set(OW_SHADERS
    shaders/triangle.vert
    shaders/triangle.frag)
set(shader_headers)
foreach(src ${OW_SHADERS})
    get_filename_component(name ${src} NAME_WE)
    get_filename_component(ext ${src} LAST_EXT)
    string(SUBSTRING ${ext} 1 -1 stage)
    set(spv ${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.${stage}.inc)
    set(hdr ${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}_${stage}.hpp)
    string(SUBSTRING ${stage} 0 1 first)
    string(TOUPPER ${first} first)
    string(SUBSTRING ${stage} 1 -1 rest)
    string(SUBSTRING ${name} 0 1 nfirst)
    string(TOUPPER ${nfirst} nfirst)
    string(SUBSTRING ${name} 1 -1 nrest)
    add_custom_command(
        OUTPUT ${hdr}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
        COMMAND ${GLSLC} --target-env=vulkan1.3 -O -mfmt=num -o ${spv} ${CMAKE_CURRENT_SOURCE_DIR}/${src}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${spv} -DOUTPUT=${hdr} -DNAME=k${nfirst}${nrest}${first}${rest}
                -P ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
        DEPENDS ${src} ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
        COMMENT "Compiling shader ${src}")
    list(APPEND shader_headers ${hdr})
endforeach()
add_custom_target(ow_gx_shaders DEPENDS ${shader_headers})

add_library(ow_gx STATIC
    src/device.cpp
    src/renderer.cpp
    src/swapchain.cpp
    src/vma.cpp)
add_library(ow::gx ALIAS ow_gx)
add_dependencies(ow_gx ow_gx_shaders)
target_include_directories(ow_gx PUBLIC include PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(ow_gx PUBLIC ow::core Vulkan::Headers SDL3::SDL3 PRIVATE vma)
openwow_target_warnings(ow_gx)
