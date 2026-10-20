# Unit tests (doctest). Tests that need real client data read OPENWOW_CLIENT_DIR
# and are skipped when it is unset, so the suite always runs on a bare checkout.
add_executable(ow_tests
    main.cpp
    adt_test.cpp
    args_test.cpp
    blp_test.cpp
    bytes_test.cpp
    camera_test.cpp
    capture_test.cpp
    character_test.cpp
    chat_test.cpp
    collision_test.cpp
    combat_test.cpp
    spell_test.cpp
    spellbook_test.cpp
    cvar_test.cpp
    dbc_test.cpp
    death_test.cpp
    detail_test.cpp
    equipment_test.cpp
    file_test.cpp
    formats_overread_test.cpp
    lighting_test.cpp
    liquid_grid_test.cpp
    liquid_test.cpp
    look_test.cpp
    lua_str_test.cpp
    lua_table_test.cpp
    lua_taint_test.cpp
    lua_test.cpp
    m2_test.cpp
    movement_sender_test.cpp
    movement_test.cpp
    net_test.cpp
    particles_test.cpp
    player_test.cpp
    strings_test.cpp
    targeting_test.cpp
    text_field_test.cpp
    textures_test.cpp
    ui_test.cpp
    update_object_test.cpp
    vfs_test.cpp
    world_session_test.cpp)
target_link_libraries(ow_tests PRIVATE ow::core ow::vfs ow::db ow::net ow::object ow::client ow::formats ow::world ow::app ow::ui ow::lua51 doctest::doctest ZLIB::ZLIB)
openwow_target_warnings(ow_tests)
add_test(NAME ow_tests COMMAND ow_tests)
