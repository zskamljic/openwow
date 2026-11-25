# dr_mp3 (https://github.com/mackron/dr_libs), a single-header MP3 decoder; see README.md.
add_library(dr_mp3 STATIC dr_mp3.c)
add_library(ow::dr_mp3 ALIAS dr_mp3)
target_include_directories(dr_mp3 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(dr_mp3 PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
