# openwow_add_shaders(<target> <shader>... [DEPENDS <included .glsl>...])
# Compiles GLSL (stage from the extension: .vert/.frag/.comp) with glslc to SPIR-V words and
# embeds each as `inline constexpr std::uint32_t k<Name><Stage>[]` in
# <binary dir>/shaders/<name>_<stage>.hpp; include it as "shaders/<name>_<stage>.hpp".
function(openwow_add_shaders target)
    cmake_parse_arguments(ARG "" "" "DEPENDS" ${ARGN}) # DEPENDS: included .glsl files
    set(headers)
    foreach(src ${ARG_UNPARSED_ARGUMENTS})
        get_filename_component(name ${src} NAME_WE)
        get_filename_component(ext ${src} LAST_EXT)
        string(SUBSTRING ${ext} 1 -1 stage)
        set(inc ${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.${stage}.inc)
        set(hdr ${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}_${stage}.hpp)
        string(SUBSTRING ${stage} 0 1 s0)
        string(TOUPPER ${s0} s0)
        string(SUBSTRING ${stage} 1 -1 s1)
        string(SUBSTRING ${name} 0 1 n0)
        string(TOUPPER ${n0} n0)
        string(SUBSTRING ${name} 1 -1 n1)
        add_custom_command(
            OUTPUT ${hdr}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
            COMMAND ${GLSLC} --target-env=vulkan1.3 -O -mfmt=num -o ${inc} ${CMAKE_CURRENT_SOURCE_DIR}/${src}
            COMMAND ${CMAKE_COMMAND} -DINPUT=${inc} -DOUTPUT=${hdr} -DNAME=k${n0}${n1}${s0}${s1}
                    -P ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
            DEPENDS ${src} ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake ${ARG_DEPENDS}
            COMMENT "Compiling shader ${src}")
        list(APPEND headers ${hdr})
    endforeach()
    add_custom_target(${target}_shaders DEPENDS ${headers})
    add_dependencies(${target} ${target}_shaders)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
