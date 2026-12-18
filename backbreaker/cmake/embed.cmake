# cmake -DIN=<file> -DOUT=<file.cpp> -DFUNC=<function> -P embed.cmake
# Writes a C++ file whose function returns the bytes of IN as a std::string_view.
file(READ "${IN}" hex HEX)
string(LENGTH "${hex}" digits)
math(EXPR size "${digits} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
file(WRITE "${OUT}" "#include <string_view>\nstatic const unsigned char kData[] = {${bytes}};\n"
  "std::string_view ${FUNC}();\n"
  "std::string_view ${FUNC}() { return {reinterpret_cast<const char*>(kData), ${size}}; }\n")
