# Writes IN as a C++ source defining `const char* NAME()` that returns the file's text.
# Usage: cmake -DIN=<file> -DOUT=<file.cpp> -DNAME=<qualified function name> -P embed_text.cmake
file(READ "${IN}" hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" bytes "${bytes}")
string(REGEX MATCH "^(.*)::([^:]+)$" _ "${NAME}")
file(WRITE "${OUT}" "// Generated from ${IN} at build time.\nnamespace ${CMAKE_MATCH_1} {\nnamespace { const char kText[] = {\n${bytes}0}; }\nconst char* ${CMAKE_MATCH_2}() { return kText; }\n}\n")
