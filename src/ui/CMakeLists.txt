# ow_ui: the interface engine. FrameXML/GlueXML loading (TOC, XML, templates), the frame tree and the
# Lua VM it runs in, plus the interim 2D layer the glue screens draw with (draw2d.hpp). See docs/re/ui.md.
add_library(ow_ui STATIC
    src/action_api.cpp
    src/companion_api.cpp
    src/vehicle_api.cpp
    src/equipment_api.cpp
    src/emotes.cpp
    src/action_watch.cpp
    src/backdrop.cpp
    src/bindings.cpp
    src/chat.cpp
    src/chat_api.cpp
    src/combat_log.cpp
    src/draw2d.cpp
    src/font.cpp
    src/frame_draw.cpp
    src/frame_methods.cpp
    src/frame_script.cpp
    src/frame_xml.cpp
    src/game_api.cpp
    src/game_methods.cpp
    src/glue_api.cpp
    src/sound_api.cpp
    src/glue_characters.cpp
    src/glue_renderer.cpp
    src/input.cpp
    src/edit_keys.cpp
    src/input_control.cpp
    src/inventory.cpp
    src/inventory_api.cpp
    src/interface.cpp
    src/load_log.cpp
    src/log_lines.cpp
    src/gossip_api.cpp
    src/gossip_frame.cpp
    src/quest_api.cpp
    src/quest_frame.cpp
    src/quest_log_api.cpp
    src/quest_log.cpp
    src/reputation_state.cpp
    src/loot_api.cpp
    src/message_frame.cpp
    src/movement_api.cpp
    src/loot_frame.cpp
    src/merchant_api.cpp
    src/merchant_frame.cpp
    src/minimap.cpp
    src/macro_resolve.cpp
    src/macro_facts.cpp
    src/script_vm.cpp
    src/quest_text.cpp
    src/spell_text.cpp
    src/simple_html.cpp
    src/edit_history.cpp
    src/text_field.cpp
    src/toc.cpp
    src/trainer_api.cpp
    src/trainer_frame.cpp
    src/trainer_rules.cpp
    src/tooltip.cpp
    src/tooltip_content.cpp
    src/stat_api.cpp
    src/unit_api.cpp
    src/unit_names.cpp
    src/unit_world.cpp
    src/widget.cpp
    src/zone_text.cpp
    src/layout.cpp
    src/xml.cpp)
add_library(ow::ui ALIAS ow_ui)
target_include_directories(ow_ui PUBLIC include)
# gx for the 2D layer's pipeline/atlas (T-0117); FreeType rasterises the glyphs.
target_link_libraries(ow_ui PUBLIC ow::core ow::vfs ow::gx ow::lua51 ow::object PRIVATE ow::db ow::formats ow::sound EXPAT::EXPAT Freetype::Freetype)
openwow_add_shaders(ow_ui
    shaders/ui.vert
    shaders/ui.frag)
openwow_target_warnings(ow_ui)
