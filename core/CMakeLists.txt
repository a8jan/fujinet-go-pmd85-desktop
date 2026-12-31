# libpmd85session: the toolkit-agnostic session core. Compiles the staged
# GPMD85Emulator machine sources plus our host (core/pmd85) and the desktop
# session/audio/FujiNet/debugger layers.

set(GP "${CMAKE_SOURCE_DIR}/core/gpmd85-generated")

if(NOT EXISTS "${GP}/src/ChipCpu8080.cpp")
  message(FATAL_ERROR
    "Staged GPMD85Emulator tree is missing. cmake/StageGPMD85.cmake should "
    "have produced it; re-run with -DGPMD85_RESTAGE=ON.")
endif()

find_package(SDL3 CONFIG REQUIRED)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# ---- the staged machine ----------------------------------------------------
# GPMD85Emulator's machine sources (the list cmake/StageGPMD85.cmake stages),
# SAASound, and our host in their place of TEmulator/ScreenPMD85/SoundDriver.
set(GPMD85_MACHINE_SOURCES ${GPMD85_STAGED_SOURCES})
list(TRANSFORM GPMD85_MACHINE_SOURCES PREPEND "${GP}/src/")
list(TRANSFORM GPMD85_MACHINE_SOURCES APPEND ".cpp")
file(GLOB GPMD85_SAA_SOURCES "${GP}/saa/*.cpp")

add_library(gpmd85_core STATIC
  ${GPMD85_MACHINE_SOURCES}
  ${GPMD85_SAA_SOURCES}
  pmd85/pmd85_host.cpp
  pmd85/pmd85_becker.cpp
  pmd85/dbc.c
  pmd85/pmd85_shim.cpp
)
set_target_properties(gpmd85_core PROPERTIES
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS ON
  POSITION_INDEPENDENT_CODE ON)
# The SDL stand-in goes FIRST, so upstream's #include "SDL.h" finds it and
# never a real SDL a toolchain might have on its default path.
target_include_directories(gpmd85_core BEFORE PUBLIC
  "${CMAKE_SOURCE_DIR}/tools/gpmd85/support/shim")
target_include_directories(gpmd85_core PUBLIC
  "${GP}" "${GP}/src" "${GP}/saa"
  "${CMAKE_CURRENT_SOURCE_DIR}/pmd85"
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
# GPMD85Emulator's own warning policy (its CMakeLists: -Wno-deprecated); the
# rest are upstream's to fix, and silencing them only on its sources keeps
# ours visible.
target_compile_options(gpmd85_core PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated>)
set_source_files_properties(${GPMD85_MACHINE_SOURCES} ${GPMD85_SAA_SOURCES}
  PROPERTIES COMPILE_OPTIONS "-w")
# Ours: -Wall, less one that misfires on upstream's classes -- they have
# virtual functions but no virtual destructor, and the host deletes each
# through its own concrete type exactly as upstream's TEmulator does.
target_compile_options(gpmd85_core PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wno-delete-non-virtual-dtor>)
if(WIN32)
  target_link_libraries(gpmd85_core PUBLIC ws2_32)
endif()
# std::filesystem (Pmd32, CommonUtils) is in libstdc++ proper from GCC 9.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
  target_link_libraries(gpmd85_core PUBLIC stdc++fs)
endif()

# ---- the embedded firmware ---------------------------------------------------
file(GLOB PMD85_EMBED_IMAGES
  "${GP}/rom/*.rom"
  "${GP}/rom/*.rmm")
list(APPEND PMD85_EMBED_IMAGES
  "${CMAKE_SOURCE_DIR}/tools/gpmd85/roms/fujinet-config.rmm")
set(PMD85_ROMS_C "${CMAKE_CURRENT_BINARY_DIR}/roms_embedded.c")
add_custom_command(
  OUTPUT "${PMD85_ROMS_C}"
  COMMAND "${Python3_EXECUTABLE}" -I
          "${CMAKE_SOURCE_DIR}/tools/gpmd85/embed-roms.py"
          "${PMD85_ROMS_C}" ${PMD85_EMBED_IMAGES}
  DEPENDS "${CMAKE_SOURCE_DIR}/tools/gpmd85/embed-roms.py"
          ${PMD85_EMBED_IMAGES}
  COMMENT "Embedding the PMD 85 firmware images"
  VERBATIM)

# ---- the session --------------------------------------------------------------
add_library(pmd85session STATIC
  src/session.c
  src/settings.c
  src/paths.c
  src/input_map.c
  src/keyboard.c
  src/hid_keys.c
  src/pmd_chars.c
  src/controls.c
  src/bindings.c
  src/audio_sdl.c
  src/gamepad_sdl.c
  src/joy_input.c
  src/pad_assign.c
  src/fujinet_runtime.c
  debugger/debugger.c
  debugger/i8080dasm.c
  debugger/expr.c
  debugger/symtab.c
  debugger/monitor_symbols.c
  debugger/memtools.c
  debugger/dwtrace.c
  debugger/prompt.c
  "${PMD85_ROMS_C}"
)
target_include_directories(pmd85session
  PUBLIC include pmd85
  PRIVATE src debugger "${CMAKE_CURRENT_BINARY_DIR}"
)
target_compile_options(pmd85session PRIVATE -Wall -Wextra -Wno-format-truncation)
# GCC 13's rewritten loop unswitching miscompiles the DriveWire trace at -O3
# (dwtrace_test: a TIME's reply split off from its request); GCC 14 and 15
# get it right, and ASan/UBSan find nothing in the code. GCC 13 is Ubuntu
# 24.04's, the MinGW-w64 cross compiler's included.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 14)
  set_source_files_properties(debugger/dwtrace.c PROPERTIES COMPILE_OPTIONS -fno-unswitch-loops)
endif()
target_compile_definitions(pmd85session PRIVATE
  _GNU_SOURCE
  # The dev fallback for the FujiNet runtime, so a git checkout runs without
  # an install step; and the install locations, baked in.
  PMD85_DEV_FUJINET_OUT="${PMD85_FUJINET_WORK}/out"
  PMD85_INSTALL_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/fujinet-go-pmd85"
  PMD85_INSTALL_LIBDIR="${CMAKE_INSTALL_FULL_LIBDIR}/fujinet-go-pmd85"
)
target_link_libraries(pmd85session PUBLIC
  gpmd85_core
  SDL3::SDL3
  Threads::Threads
)
if(WIN32)
  target_link_libraries(pmd85session PUBLIC ws2_32 winmm)
else()
  target_link_libraries(pmd85session PUBLIC dl m)
endif()

# ---- tools -----------------------------------------------------------------------
# pmd85-headless: a windowless machine for scripted runs (rigs, profiling).

add_executable(pmd85-headless tools/pmd85_headless.c)
target_link_libraries(pmd85-headless pmd85session)
target_compile_options(pmd85-headless PRIVATE -Wall -Wextra)
target_compile_definitions(pmd85-headless PRIVATE _GNU_SOURCE
  PMD85_DEV_FUJINET_OUT="${PMD85_FUJINET_WORK}/out")
# Installed beside the app on Linux (the packages, the flatpak: there
# `flatpak run --command=pmd85-headless online.fujinet.go.pmd85.gnome`); it
# then uses the installed FujiNet runtime. On macOS it goes into the app
# bundle instead, beside the app's executable (frontends/macos), and uses the
# bundle's runtime.
if(UNIX AND NOT APPLE)
  install(TARGETS pmd85-headless RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# controls-dump: the Controllers window's display list as JSON, for
# tools/controls/render.py (a look at the art without a window). Not installed.
add_executable(controls-dump tools/controls_dump.c)
target_link_libraries(controls-dump pmd85session)
target_compile_options(controls-dump PRIVATE -Wall -Wextra)

# ---- tests ---------------------------------------------------------------------
# Boot-dependent tests skip (77) rather than fail when they cannot boot.

add_executable(input_map_test tests/input_map_test.c)
target_link_libraries(input_map_test pmd85session)
add_test(NAME input_map COMMAND input_map_test)

add_executable(controls_test tests/controls_test.c)
target_link_libraries(controls_test pmd85session)
target_include_directories(controls_test PRIVATE src)
add_test(NAME controls COMMAND controls_test)

add_executable(keyboard_test tests/keyboard_test.c)
target_link_libraries(keyboard_test pmd85session)
target_include_directories(keyboard_test PRIVATE src)
add_test(NAME keyboard COMMAND keyboard_test)

# The Natural mode's and paste's character table against the monitors' own
# keyboard routine, on every model with it (pmd85-headless, real time, the
# models in parallel: about 15 s).
add_test(NAME paste_probe
  COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/paste_probe.py"
          $<TARGET_FILE:pmd85-headless> "${CMAKE_CURRENT_SOURCE_DIR}/src/pmd_chars_table.h")
set_tests_properties(paste_probe PROPERTIES TIMEOUT 300)
if(CMAKE_CROSSCOMPILING_EMULATOR)
  set_tests_properties(paste_probe PROPERTIES
    ENVIRONMENT "PMD85_TEST_EMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}")
endif()

add_executable(hostport_test tests/hostport_test.c)
target_link_libraries(hostport_test pmd85session)
add_test(NAME hostport COMMAND hostport_test)

add_executable(dasm_test tests/dasm_test.c debugger/i8080dasm.c)
target_include_directories(dasm_test PRIVATE include)
add_test(NAME dasm COMMAND dasm_test "${GPMD85_DIR}")
set_tests_properties(dasm PROPERTIES SKIP_RETURN_CODE 77)

add_executable(tape_test tests/tape_test.c)
target_link_libraries(tape_test pmd85session)
target_include_directories(tape_test PRIVATE src)
add_test(NAME tape COMMAND tape_test)
set_tests_properties(tape PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

add_executable(boot_smoke tests/boot_smoke.c)
target_link_libraries(boot_smoke pmd85session)
target_include_directories(boot_smoke PRIVATE src)
add_test(NAME boot_smoke COMMAND boot_smoke)
set_tests_properties(boot_smoke PROPERTIES SKIP_RETURN_CODE 77)

# The DBC protocol module alone: frames, the stream demux, the push protocol.
add_executable(dbc_test tests/dbc_test.c pmd85/dbc.c)
target_include_directories(dbc_test PRIVATE pmd85)
add_test(NAME dbc COMMAND dbc_test)

# The FujiNet tab's trace: DriveWire exchanges and ROM push (DBC) entries.
add_executable(dwtrace_test tests/dwtrace_test.c)
target_link_libraries(dwtrace_test pmd85session)
target_include_directories(dwtrace_test PRIVATE debugger)
add_test(NAME dwtrace COMMAND dwtrace_test)

add_executable(becker_test tests/becker_test.cpp)
target_link_libraries(becker_test pmd85session)
target_include_directories(becker_test PRIVATE src)
add_test(NAME becker COMMAND becker_test)
set_tests_properties(becker PROPERTIES SKIP_RETURN_CODE 77)

add_executable(session_test tests/session_test.c)
target_link_libraries(session_test pmd85session)
add_test(NAME session COMMAND session_test)
set_tests_properties(session PROPERTIES SKIP_RETURN_CODE 77)

add_executable(debug_test tests/debug_test.c)
target_link_libraries(debug_test pmd85session)
add_test(NAME debug COMMAND debug_test)
set_tests_properties(debug PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

add_executable(drivewire_smoke tests/drivewire_smoke.c)
target_link_libraries(drivewire_smoke pmd85session)
target_compile_definitions(drivewire_smoke PRIVATE
  PMD85_DEV_FUJINET_OUT="${PMD85_FUJINET_WORK}/out")
add_test(NAME drivewire_smoke COMMAND drivewire_smoke)
set_tests_properties(drivewire_smoke PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
add_executable(rebuild_test tests/rebuild_test.c)
target_link_libraries(rebuild_test pmd85session)
target_include_directories(rebuild_test PRIVATE src)
add_test(NAME rebuild COMMAND rebuild_test)
add_executable(hotplug_test tests/hotplug_test.c)
target_link_libraries(hotplug_test pmd85session)
target_include_directories(hotplug_test PRIVATE src)
add_test(NAME hotplug COMMAND hotplug_test)
set_tests_properties(hotplug PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
# POSIX only: it runs a tnfsd beside FujiNet (fork, waitpid); the restart
# itself is drivewire_smoke's too, which runs everywhere.
if(NOT WIN32)
  add_executable(fujinet_restart_test tests/fujinet_restart_test.c)
  target_link_libraries(fujinet_restart_test pmd85session)
  target_compile_definitions(fujinet_restart_test PRIVATE
    PMD85_DEV_FUJINET_OUT="${PMD85_FUJINET_WORK}/out")
  add_test(NAME fujinet_restart COMMAND fujinet_restart_test)
  set_tests_properties(fujinet_restart PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
endif()
add_executable(joystick_test tests/joystick_test.c)
target_link_libraries(joystick_test pmd85session)
target_include_directories(joystick_test PRIVATE src)
add_test(NAME joystick COMMAND joystick_test)
add_executable(pad_assign_test tests/pad_assign_test.c src/pad_assign.c)
target_include_directories(pad_assign_test PRIVATE src)
add_test(NAME pad_assign COMMAND pad_assign_test)
add_executable(gamepad_test tests/gamepad_test.c)
target_link_libraries(gamepad_test pmd85session)
add_test(NAME gamepad COMMAND gamepad_test)
set_tests_properties(gamepad PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
add_executable(mouse_test tests/mouse_test.c)
target_link_libraries(mouse_test pmd85session)
target_include_directories(mouse_test PRIVATE src)
add_test(NAME mouse COMMAND mouse_test)
add_executable(pmd32_test tests/pmd32_test.c)
target_link_libraries(pmd32_test pmd85session)
target_include_directories(pmd32_test PRIVATE src)
add_test(NAME pmd32 COMMAND pmd32_test)
set_tests_properties(pmd32 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
