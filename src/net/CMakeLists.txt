find_package(OpenSSL REQUIRED COMPONENTS Crypto)

add_library(ow_net STATIC
    src/account_data.cpp
    src/auth_client.cpp
    src/capture.cpp
    src/char_enum.cpp
    src/chat.cpp
    src/combat.cpp
    src/achievement.cpp
    src/compression.cpp
    src/spell.cpp
    src/crypto.cpp
    src/death.cpp
    src/login_state.cpp
    src/logs.cpp
    src/equipment_set.cpp
    src/gm_ticket.cpp
    src/inventory.cpp
    src/gossip.cpp
    src/group.cpp
    src/loot.cpp
    src/merchant.cpp
    src/mirror_timer.cpp
    src/srp6.cpp
    src/stand_state.cpp
    src/tcp.cpp
    src/movement.cpp
    src/pet.cpp
    src/query.cpp
    src/quest.cpp
    src/update_object.cpp
    src/world_state.cpp
    src/world_session.cpp)
add_library(ow::net ALIAS ow_net)
target_include_directories(ow_net PUBLIC include)
target_link_libraries(ow_net PUBLIC ow::core ow::capture_format PRIVATE OpenSSL::Crypto ZLIB::ZLIB)
openwow_target_warnings(ow_net)
