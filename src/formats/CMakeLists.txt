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

# Header-only formats that other builds must agree on byte for byte, without linking
# ow_formats. ow::capture_format is the .owpk packet-capture container: ow_net writes
# those files and hook/dll (a 32-bit mingw DLL) writes them too. Keep such headers
# dependency-free.
add_library(ow_capture_format INTERFACE)
target_include_directories(ow_capture_format INTERFACE include)
add_library(ow::capture_format ALIAS ow_capture_format)