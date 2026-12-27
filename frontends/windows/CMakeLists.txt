# Windows frontend: native Win32 (Direct3D 11 display, GDI fallback; the
# Controllers window painted with Direct2D and DirectWrite) over the shared
# session core. Cross-built with MinGW-w64 on Linux and tested under Wine
# (.github/workflows/windows.yml, tools/dev-windows.sh). WIN32_EXECUTABLE: a
# WinMain entry point, no console window.
#
# Structure from fujinet-go-coco-desktop's frontends/windows.

if(NOT WIN32)
  return()
endif()

enable_language(RC)

# The manifest carries the app version in its assembly identity, so it is
# generated from PROJECT_VERSION. resource.rc picks the generated copy up
# through the RC compiler's include path.
configure_file(app.manifest.in "${CMAKE_CURRENT_BINARY_DIR}/app.manifest" @ONLY)

add_executable(fujinet-go-pmd85-windows WIN32
  main.c
  util.c
  display.c
  prefs.c
  tape.c
  fujilog.c
  devgrab.c
  controllers/controllers_window.c
  debugger/dbg_window.c
  controllers/art_d2d.cpp
  resource.rc
)
target_link_libraries(fujinet-go-pmd85-windows PRIVATE
  pmd85session
  # d3d11: the picture (display.c; d3dcompiler_47 and avrt are loaded, not
  # linked). dwmapi: DwmFlush, the GDI fallback's frame clock. d2d1, dwrite:
  # the Controllers window's art. comctl32: the status bar, list view, tabs
  # and task dialogs (v6, from the manifest).
  d3d11 d2d1 dwrite gdi32 user32 comdlg32 dwmapi shell32 comctl32 ole32 uuid
)
target_include_directories(fujinet-go-pmd85-windows PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_options(fujinet-go-pmd85-windows PRIVATE -Wall -Wextra)
target_compile_definitions(fujinet-go-pmd85-windows PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN)

# The MinGW runtime linked in statically, so the .exe needs only system DLLs.
target_link_options(fujinet-go-pmd85-windows PRIVATE
  -static -static-libgcc -static-libstdc++)

# A folder you unzip: the exe and pmd85-headless in bin/, the FujiNet
# runtime beside them (cmake/FujiNetRuntime.cmake).
install(TARGETS fujinet-go-pmd85-windows RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS pmd85-headless RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
