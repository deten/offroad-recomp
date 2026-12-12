# TinyCC (libtcc) as a shared library, LGPL-2.1. The game loads it at run time to compile
# recompiled game code in memory; without it the game uses the interpreter. Keeping it a
# separate library lets anyone replace it with their own build, as the LGPL asks.

set(TCC_GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(STRINGS VERSION TCC_VERSION LIMIT_COUNT 1)
file(MAKE_DIRECTORY ${TCC_GEN})
file(CONFIGURE OUTPUT ${TCC_GEN}/config.h CONTENT [[
#define TCC_VERSION "@TCC_VERSION@"
#define CONFIG_TCC_PREDEFS 1
#define CONFIG_TCC_BACKTRACE 0
#define CONFIG_TCC_BCHECK 0
#define CONFIG_TCC_SEMLOCK 0
]] @ONLY)

# tccdefs.h becomes C strings inside the library, so it needs no files at run time.
add_executable(tcc_c2str conftest.c)
target_compile_definitions(tcc_c2str PRIVATE C2STR=1)
if(MSVC)
    target_compile_options(tcc_c2str PRIVATE /w)
    target_compile_definitions(tcc_c2str PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_custom_command(
    OUTPUT ${TCC_GEN}/tccdefs_.h
    COMMAND tcc_c2str ${CMAKE_CURRENT_SOURCE_DIR}/include/tccdefs.h ${TCC_GEN}/tccdefs_.h
    DEPENDS tcc_c2str include/tccdefs.h
    VERBATIM)

add_library(tcc SHARED libtcc.c ${TCC_GEN}/tccdefs_.h)
target_include_directories(tcc PRIVATE ${TCC_GEN} ${CMAKE_CURRENT_SOURCE_DIR})
# Next to the game executable, where it is looked for.
set_target_properties(tcc PROPERTIES PREFIX "lib" OUTPUT_NAME tcc C_VISIBILITY_PRESET default
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
if(WIN32)
    target_compile_definitions(tcc PRIVATE TCC_TARGET_PE TCC_TARGET_X86_64 LIBTCC_AS_DLL)
endif()
if(MSVC)
    target_compile_options(tcc PRIVATE /w)
    target_compile_definitions(tcc PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(tcc PRIVATE -w -fno-strict-aliasing)
    target_link_libraries(tcc PRIVATE ${CMAKE_DL_LIBS} m)
endif()
