# ow_ui: the interface engine. FrameXML/GlueXML loading (TOC, XML, templates), the frame tree and the
# Lua VM it runs in. See docs/re/ui.md.
add_library(ow_ui STATIC
    src/frame_xml.cpp
    src/load_log.cpp
    src/script_vm.cpp
    src/toc.cpp
    src/widget.cpp
    src/xml.cpp)
add_library(ow::ui ALIAS ow_ui)
target_include_directories(ow_ui PUBLIC include)
target_link_libraries(ow_ui PUBLIC ow::core ow::vfs ow::lua51 PRIVATE EXPAT::EXPAT)
openwow_target_warnings(ow_ui)
