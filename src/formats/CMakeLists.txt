add_library(ow_formats STATIC
    src/adt.cpp
    src/blp.cpp
    src/decode.cpp
    src/dxt.cpp
    src/image.cpp
    src/m2.cpp
    src/png.cpp
    src/wmo.cpp)
add_library(ow::formats ALIAS ow_formats)
target_include_directories(ow_formats PUBLIC include)
target_link_libraries(ow_formats PUBLIC ow::core PRIVATE ZLIB::ZLIB)
openwow_target_warnings(ow_formats)