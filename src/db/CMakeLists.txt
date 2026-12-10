# ow_db: DBC loading and typed record schemas for 3.3.5a (build 12340).
add_library(ow_db STATIC
    src/dbc.cpp
    src/dbc_columns.cpp
    src/wmo_area.cpp)
add_library(ow::db ALIAS ow_db)
target_include_directories(ow_db PUBLIC include)
target_link_libraries(ow_db PUBLIC ow::core ow::vfs)
openwow_target_warnings(ow_db)
