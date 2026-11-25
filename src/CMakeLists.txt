# One directory per engine module; each builds a static library `ow_<module>`
# with public headers under <module>/include/ow/<module>/.
add_subdirectory(core)
add_subdirectory(vfs)
add_subdirectory(db)
add_subdirectory(net)
add_subdirectory(object)
add_subdirectory(client)
add_subdirectory(formats)
add_subdirectory(gx)
add_subdirectory(world)
add_subdirectory(sound)
add_subdirectory(ui)
add_subdirectory(app)

if(OPENWOW_BUILD_TOOLS)
    add_subdirectory(tools/owtool)
    add_subdirectory(tools/owbot)
endif()
