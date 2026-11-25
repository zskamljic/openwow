# ow_sound: the client's sound (T-0127): WAV and MP3 sources, the mixer, the SDL3 output, SoundEntries kits and
# the zone music and ambience. See docs/re/sound.md.
add_library(ow_sound STATIC
    src/mixer.cpp
    src/sound_kits.cpp
    src/sound_system.cpp
    src/source.cpp
    src/zone_sounds.cpp)
add_library(ow::sound ALIAS ow_sound)
target_include_directories(ow_sound PUBLIC include)
target_link_libraries(ow_sound PUBLIC ow::core PRIVATE ow::db ow::vfs ow::dr_mp3 SDL3::SDL3)
openwow_target_warnings(ow_sound)
