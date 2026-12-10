# The app's testable parts (public headers under include/ow/app/); the rest is the executable.
# spell_visuals.cpp is here too (T-0161): its wait-for-models paths are tested with fakes.
add_library(ow_app STATIC action_bar.cpp click_to_move.cpp missile_motion.cpp missile_trajectory.cpp companions.cpp client_config.cpp saved_camera.cpp hud_text.cpp look.cpp macro.cpp online_helpers.cpp options.cpp passenger.cpp reaction.cpp auras.cpp combat_log.cpp test_script.cpp spell_rules.cpp spellbook.cpp screen_effect.cpp item_push_events.cpp
    spell_missiles.cpp spell_visuals.cpp targeting.cpp aura_fades.cpp vehicle_seats.cpp mount_rig.cpp minimap_indoor.cpp minimap_party.cpp minimap_poi.cpp minimap_tracked.cpp tracking.cpp
    reputation_events.cpp sheath_change.cpp sound_feed.cpp)
add_library(ow::app ALIAS ow_app)
target_include_directories(ow_app PUBLIC include)
target_link_libraries(ow_app PUBLIC ow::client ow::core ow::db ow::gx ow::net ow::object ow::ui ow::world ow::sound)
openwow_target_warnings(ow_app)

add_executable(openwow main.cpp game_ui.cpp glue_model.cpp minimap_map.cpp ui_model.cpp glue_screen.cpp hud.cpp icons.cpp input.cpp online.cpp scene.cpp
    spell_bar.cpp ui_input.cpp)
target_link_libraries(openwow PRIVATE ow::app ow::core ow::gx ow::ui ow::vfs ow::db ow::world ow::client SDL3::SDL3)
openwow_target_warnings(openwow)
