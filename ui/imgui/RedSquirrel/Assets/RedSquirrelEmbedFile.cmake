# Turns any file into a C++ header with a byte array, so assets are compiled in.
# Usage: cmake -DINPUT=<file> -DOUTPUT=<header> -DSYMBOL=<name> -P RedSquirrelEmbedFile.cmake
if(NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR NOT DEFINED SYMBOL)
    message(FATAL_ERROR "RedSquirrelEmbedFile: need -DINPUT, -DOUTPUT and -DSYMBOL")
endif()
file(READ "${INPUT}" hexContent HEX)
file(SIZE "${INPUT}" byteCount)
# One regex pass instead of a per-byte loop: fast even for large fonts.
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," byteList "${hexContent}")
file(WRITE "${OUTPUT}"
    "// Generated from ${INPUT}. Do not edit.\n#pragma once\n"
    "inline constexpr unsigned char ${SYMBOL}[] = {${byteList}};\n"
    "inline constexpr unsigned int ${SYMBOL}Size = ${byteCount};\n")
