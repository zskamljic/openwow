add_library(ow_client STATIC
    src/achievement.cpp
    src/interact.cpp
    src/logon.cpp
    src/equipment_sets.cpp
    src/group.cpp
    src/inventory.cpp
    src/gm_ticket.cpp
    src/gossip.cpp
    src/merchant.cpp
    src/quest.cpp
    src/quest_givers.cpp
    src/reputation.cpp
    src/loot.cpp
    src/loot_roll.cpp
    src/macros.cpp
    src/movement_sender.cpp
    src/runes.cpp
    src/session.cpp
    src/spells.cpp
    src/stand_state.cpp
    src/transport.cpp
    src/vehicle.cpp
    src/vehicle_state.cpp)
add_library(ow::client ALIAS ow_client)
target_include_directories(ow_client PUBLIC include)
target_link_libraries(ow_client PUBLIC ow::core ow::net ow::object)
openwow_target_warnings(ow_client)
