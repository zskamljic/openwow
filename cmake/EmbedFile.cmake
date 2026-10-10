# cmake -DINPUT=<file.inc> -DOUTPUT=<header> -DNAME=<identifier> -P EmbedFile.cmake
# Wraps glslc's `-mfmt=num` output (comma-separated SPIR-V words) into a header with
# `inline constexpr std::uint32_t NAME[] = {...};`.
file(READ "${INPUT}" words)
file(WRITE "${OUTPUT}" "#pragma once\n// Generated from ${INPUT}\n#include <cstdint>\ninline constexpr std::uint32_t ${NAME}[] = {\n${words}\n};\n")
