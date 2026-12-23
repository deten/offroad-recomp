cmake_minimum_required(VERSION 3.28)  # FetchContent_Declare(EXCLUDE_FROM_ALL)

project(OffroadRecomp
    VERSION 0.17.1
    DESCRIPTION "Unofficial native runtime for the Super Off-Road arcade romset (bring your own files)"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(OFFROAD_BUILD_TESTS "Build unit tests" ON)

include(FetchContent)

# --- SDL3 (static, so releases are a single portable executable) -------------
if(ANDROID)
    # Java loads SDL as a library of its own. See docs/android.md and android/.
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(OFFROAD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    # Android 15 has devices with 16 KB memory pages.
    add_link_options(-Wl,-z,max-page-size=16384)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.22
    GIT_SHALLOW    TRUE
    EXCLUDE_FROM_ALL
    SYSTEM)

# --- miniz (zip reading + CRC32) ----------------------------------------------
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_HEADER_ONLY OFF CACHE BOOL "" FORCE)
set(BUILD_NO_STDIO OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG        3.1.2
    GIT_SHALLOW    TRUE
    EXCLUDE_FROM_ALL
    SYSTEM)

FetchContent_MakeAvailable(SDL3 miniz)

if(ANDROID)
    # SDL's Java half is kept in android/, and must be the same release as the C half.
    file(GLOB sdl_java RELATIVE ${sdl3_SOURCE_DIR}/android-project/app/src/main/java
        ${sdl3_SOURCE_DIR}/android-project/app/src/main/java/org/libsdl/app/*.java)
    foreach(f IN LISTS sdl_java)
        file(SHA256 ${sdl3_SOURCE_DIR}/android-project/app/src/main/java/${f} theirs)
        set(ours "")
        if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/java/${f})
            file(SHA256 ${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/java/${f} ours)
        endif()
        if(NOT ours STREQUAL theirs)
            message(FATAL_ERROR "android/app/src/main/java/${f} is not SDL's own of this release: "
                "copy ${sdl3_SOURCE_DIR}/android-project/app/src/main/java/org over it.")
        endif()
    endforeach()
endif()

# --- TinyCC (shared, loaded at run time) ------------------------------------------
add_subdirectory(third_party/tinycc)
set(TCCDEFS_BUILT ${CMAKE_CURRENT_BINARY_DIR}/third_party/tinycc/gen/tccdefs_.h)
# RecompLauncher's achievements library; its own tests and samples stay off. With its
# RetroAchievements part: the player can sign in from Options (casual, SNES version only).
set(RL_ACH_RETROACHIEVEMENTS ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/rl-achievements/sdk EXCLUDE_FROM_ALL)

# --- Core library: everything except the window/main loop, so tests can link it
add_library(offroad_core STATIC
    src/cpu/z80/z80.cpp
    src/cpu/m6502/m6502.cpp
    src/cpu/w65816/w65816.cpp
    src/cpu/spc700/spc700.cpp
    src/cpu/i186/i186.cpp
    src/cpu/i186/i186_periph.cpp
    src/core/args.cpp
    src/core/config.cpp
    src/core/paths.cpp
    src/core/rewind.cpp
    src/core/mods.cpp
    src/core/best_times.cpp
    src/core/ghost.cpp
    src/core/hd_art.cpp
    src/core/romset.cpp
    src/core/sha1.cpp
    src/core/sha256.cpp
    src/machine/code_marks.cpp
    src/machine/test_machine.cpp
    src/machine/leland/ay8910.cpp
    src/machine/leland/eeprom_93c46.cpp
    src/machine/leland/offroad_machine.cpp
    src/machine/leland/offroad_ram.cpp
    src/track/custom_track.cpp
    src/track/track_edit.cpp
    src/track/track_field.cpp
    src/track/track_picture.cpp
    src/track/track_hd.cpp
    src/present/image_ops.cpp
    src/machine/leland/pit8254.cpp
    src/machine/leland/leland_sound.cpp
    src/audio/mixer.cpp
    src/audio/post.cpp
    src/input/bindings.cpp
    src/input/touch_controls.cpp
    src/input/wheel.cpp
    src/ui/symbols.cpp
    src/machine/nes/apu.cpp
    src/machine/nes/cart.cpp
    src/machine/nes/nes.cpp
    src/machine/nes/nes_machine.cpp
    src/machine/nes/nes_ram.cpp
    src/machine/nes/ppu.cpp
    src/machine/snes/apu.cpp
    src/machine/snes/cart.cpp
    src/machine/snes/dsp.cpp
    src/machine/snes/ppu.cpp
    src/machine/snes/snes.cpp
    src/machine/snes/snes_machine.cpp
    src/machine/snes/snes_ram.cpp
    src/input/input.cpp
    src/recomp/tcc.cpp
    src/recomp/z80_decode.cpp
    src/recomp/codemap.cpp
    src/recomp/translate.cpp
    src/recomp/runtime.cpp
    src/recomp/w65816_map.cpp
    src/recomp/w65816_translate.cpp
    src/recomp/w65816_runtime.cpp
    src/recomp/m6502_map.cpp
    src/recomp/m6502_translate.cpp
    src/recomp/m6502_runtime.cpp
    src/present/hd_board.cpp
    src/present/hd_pack.cpp
    src/present/hd_picture.cpp
    src/present/hd_scene.cpp
    src/present/hd_screen.cpp
    src/net/http.cpp
    src/net/join_code.cpp
    src/net/reach.cpp
    src/net/router.cpp
    src/net/stun.cpp
    src/net/tcp.cpp
    src/net/udp.cpp
    src/net/udp_link.cpp
    src/net/netplay.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/gen/z80_sem_text.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/gen/w65816_sem_text.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/gen/m6502_sem_text.cpp
)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/z80_sem_text.cpp
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/src/cpu/z80/z80_sem.h
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/gen/z80_sem_text.cpp -DNAME=offroad::recomp::z80_sem_source
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake
    DEPENDS src/cpu/z80/z80_sem.h cmake/embed_text.cmake
    VERBATIM)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/w65816_sem_text.cpp
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/src/cpu/w65816/w65816_sem.h
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/gen/w65816_sem_text.cpp -DNAME=offroad::recomp::w65::w65816_sem_source
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake
    DEPENDS src/cpu/w65816/w65816_sem.h cmake/embed_text.cmake
    VERBATIM)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/m6502_sem_text.cpp
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/src/cpu/m6502/m6502_sem.h
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/gen/m6502_sem_text.cpp -DNAME=offroad::recomp::m65::m6502_sem_source
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake
    DEPENDS src/cpu/m6502/m6502_sem.h cmake/embed_text.cmake
    VERBATIM)
target_include_directories(offroad_core PUBLIC src)
target_link_libraries(offroad_core PUBLIC SDL3::SDL3 miniz)
if(WIN32)
    target_link_libraries(offroad_core PUBLIC ws2_32 iphlpapi winhttp)
else()
    target_link_libraries(offroad_core PUBLIC ${CMAKE_DL_LIBS})
endif()
target_compile_definitions(offroad_core PUBLIC
    OFFROAD_VERSION="${PROJECT_VERSION}")

if(MSVC)
    target_compile_options(offroad_core PUBLIC /W4 /permissive- /utf-8)
    target_compile_definitions(offroad_core PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(offroad_core PUBLIC -Wall -Wextra -Wpedantic)
    # A track's ID is a hash of what is worked out for it. ARM compilers join a multiply and an
    # add into one step that rounds differently, and the same track got another ID there.
    target_compile_options(offroad_core PUBLIC -ffp-contract=off)
endif()

# --- Executable ------------------------------------------------------------------
set(OFFROAD_APP_SOURCES
    src/main.cpp
    src/app/app.cpp
    src/app/achievements.cpp
    src/app/track_builder.cpp
    src/present/presenter.cpp
    src/present/shader_chain.cpp
    src/ui/overlay.cpp
)
if(ANDROID)
    # libmain.so, loaded by SDL's activity. libtcc.so goes in the APK beside it.
    add_library(offroad-recomp SHARED ${OFFROAD_APP_SOURCES} src/platform/android.cpp)
    set_target_properties(offroad-recomp PROPERTIES OUTPUT_NAME main)
    target_link_libraries(offroad-recomp PRIVATE android log)
else()
    add_executable(offroad-recomp ${OFFROAD_APP_SOURCES})
endif()
# Slang shaders: librashader's C header only; the library is loaded at run time if present.
target_include_directories(offroad-recomp SYSTEM PRIVATE third_party/librashader/include)
target_link_libraries(offroad-recomp PRIVATE offroad_core rl_achievements)
add_dependencies(offroad-recomp tcc)
if(WIN32)
    set_target_properties(offroad-recomp PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(ANDROID)
    return()  # Gradle packages the libraries
endif()

# Keep the release folder layout flat: exe + recomplauncher.json + notices.
install(TARGETS offroad-recomp RUNTIME DESTINATION .)
install(TARGETS tcc RUNTIME DESTINATION . LIBRARY DESTINATION .)
install(FILES third_party/tinycc/COPYING DESTINATION . RENAME LICENSE-TinyCC.txt)
if(WIN32)
    # Windows packages carry librashader.dll (added by the release build); its license.
    install(FILES third_party/librashader/LICENSE-MPL-2.0.md DESTINATION . RENAME LICENSE-librashader.txt)
    install(FILES third_party/librashader/README.md DESTINATION . RENAME README-librashader.txt)
endif()
install(FILES third_party/rl-achievements/LICENSE DESTINATION . RENAME LICENSE-RecompAchievements.txt)
install(FILES third_party/rl-achievements/sdk/third_party/rcheevos/LICENSE DESTINATION . RENAME LICENSE-rcheevos.txt)
install(FILES third_party/rl-achievements/sdk/third_party/cjson/LICENSE DESTINATION . RENAME LICENSE-cJSON.txt)
install(FILES packaging/recomplauncher.json THIRD_PARTY_NOTICES.md README.md DESTINATION .)

# --- Tests -------------------------------------------------------------------------
if(OFFROAD_BUILD_TESTS)
    enable_testing()
    add_executable(offroad_tests tests/test_main.cpp tests/test_nes.cpp tests/test_input.cpp tests/test_net.cpp tests/test_state.cpp)
    target_sources(offroad_tests PRIVATE tests/test_hd.cpp src/present/presenter.cpp src/present/shader_chain.cpp)
    target_include_directories(offroad_tests SYSTEM PRIVATE third_party/librashader/include)
    target_link_libraries(offroad_tests PRIVATE offroad_core)
    target_compile_definitions(offroad_tests PRIVATE OFFROAD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(offroad_tests tcc)
    add_test(NAME offroad_tests COMMAND offroad_tests)
    add_test(NAME tccdefs_up_to_date COMMAND ${CMAKE_COMMAND} -E compare_files --ignore-eol
        ${TCCDEFS_BUILT} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinycc/prebuilt/tccdefs_.h)

    add_executable(i186_tests tests/i186_tests.cpp)
    target_link_libraries(i186_tests PRIVATE offroad_core)
    add_test(NAME i186_tests COMMAND i186_tests)

    add_executable(offroad-headless tools/headless.cpp)
    target_link_libraries(offroad-headless PRIVATE offroad_core)
    add_dependencies(offroad-headless tcc)

    # Z80 instruction exerciser (ZEXDOC/ZEXALL). The test programs are not in this
    # repository; set ZEX_DIR to a folder containing zexdoc.com / zexall.com.
    add_executable(z80_exerciser tests/z80_exerciser.cpp)
    target_link_libraries(z80_exerciser PRIVATE offroad_core)
    if(DEFINED ENV{ZEX_DIR})
        add_test(NAME zexdoc COMMAND z80_exerciser "$ENV{ZEX_DIR}/zexdoc.com")
        add_test(NAME zexall COMMAND z80_exerciser "$ENV{ZEX_DIR}/zexall.com")
    endif()
    # Optional: verify a real romset if the developer points at one (never in CI).
    if(DEFINED ENV{OFFROAD_ROMSET})
        add_test(NAME romset_verify COMMAND offroad_tests --romset "$ENV{OFFROAD_ROMSET}")
    endif()
endif()
