# KDE frontend: plain Qt6 Widgets, not KDE Frameworks (Breeze arrives
# through the platform theme), as in the family's other KDE frontends; the
# FujiNet web UI opens in the system browser. Found-or-skipped so a machine
# without Qt still builds the core and the GNOME side.
#
# Structure from fujinet-go-coco-desktop's frontends/kde.

set(QT_NO_PRIVATE_MODULE_WARNING ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Qt 6.7 for QRhiWidget (the GPU display); ShaderTools bakes its shaders.
find_package(Qt6 6.7 COMPONENTS Widgets GuiPrivate ShaderTools QUIET)

if(NOT Qt6_FOUND)
  message(STATUS "KDE frontend: Qt6 (6.7 or newer) not found -- skipping")
  return()
endif()

set(CMAKE_AUTOMOC ON)

set(KDE_APP_ID online.fujinet.go.pmd85.kde)

set(PMD85_KDE_SOURCES
  MainWindow.cpp
  DisplayWidget.cpp
  SoftDisplayWidget.cpp
  DisplayMouse.cpp
  FrameFeed.cpp
  KeyForward.cpp
  SettingsDialog.cpp
  FujiNetWindows.cpp
  TapeWindow.cpp
  controllers/ArtPainter.cpp
  controllers/ControllersWindow.cpp
  debugger/DebuggerWindow.cpp
)

add_executable(fujinet-go-pmd85-kde main.cpp ${PMD85_KDE_SOURCES})
target_link_libraries(fujinet-go-pmd85-kde PRIVATE
  pmd85session Qt6::Widgets Qt6::GuiPrivate)
# The display's shaders, baked for every backend and embedded as resources.
qt_add_shaders(fujinet-go-pmd85-kde "display_shaders"
  PREFIX "/"
  FILES shaders/display.vert shaders/display.frag)
target_include_directories(fujinet-go-pmd85-kde PRIVATE
                           "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(fujinet-go-pmd85-kde PRIVATE -Wall -Wextra)
target_compile_definitions(fujinet-go-pmd85-kde PRIVATE
  PMD85_APP_ID="${KDE_APP_ID}"
  # Uninstalled runs fall back to the in-tree icon.
  PMD85_ICON_FILE="${CMAKE_SOURCE_DIR}/data/icons/hicolor/256x256/apps/fujinet-go-pmd85.png")

install(TARGETS fujinet-go-pmd85-kde RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/${KDE_APP_ID}.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# The current release's version comes from project() VERSION.
configure_file(data/${KDE_APP_ID}.metainfo.xml.in
               ${CMAKE_CURRENT_BINARY_DIR}/${KDE_APP_ID}.metainfo.xml @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/${KDE_APP_ID}.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

# The windows on the offscreen platform against a running session: the
# Controllers window's painter and hits, the Tape window, the Preferences
# dialog, and the main window's keys; and the Debugger window.
find_package(Qt6 COMPONENTS Test QUIET)
if(Qt6Test_FOUND)
  add_executable(kde_test kde_test.cpp ${PMD85_KDE_SOURCES})
  target_link_libraries(kde_test PRIVATE pmd85session Qt6::Widgets
                        Qt6::GuiPrivate Qt6::Test)
  qt_add_shaders(kde_test "display_shaders_test"
    PREFIX "/"
    FILES shaders/display.vert shaders/display.frag)
  target_include_directories(kde_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_options(kde_test PRIVATE -Wall -Wextra)
  target_compile_definitions(kde_test PRIVATE PMD85_APP_ID="${KDE_APP_ID}")
  add_test(NAME kde COMMAND kde_test)
  set_tests_properties(kde PROPERTIES
                       ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                       SKIP_RETURN_CODE 77)

  # The Debugger window (and Alt+F12 from the main window) against a running
  # session whose RAM holds a hand-assembled 8080 loop.
  add_executable(debugger_test debugger_test.cpp ${PMD85_KDE_SOURCES})
  target_link_libraries(debugger_test PRIVATE pmd85session Qt6::Widgets
                        Qt6::GuiPrivate Qt6::Test)
  qt_add_shaders(debugger_test "display_shaders_dbg"
    PREFIX "/"
    FILES shaders/display.vert shaders/display.frag)
  target_include_directories(debugger_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_options(debugger_test PRIVATE -Wall -Wextra)
  target_compile_definitions(debugger_test PRIVATE PMD85_APP_ID="${KDE_APP_ID}")
  add_test(NAME debugger_kde COMMAND debugger_test)
  set_tests_properties(debugger_kde PROPERTIES
                       ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                       SKIP_RETURN_CODE 77)
endif()

# Catch a malformed launcher at build time rather than after installing.
find_program(DESKTOP_FILE_VALIDATE desktop-file-validate)
if(DESKTOP_FILE_VALIDATE)
  add_test(NAME desktop_entry_kde
           COMMAND ${DESKTOP_FILE_VALIDATE}
                   "${CMAKE_CURRENT_SOURCE_DIR}/data/${KDE_APP_ID}.desktop")
endif()
find_program(APPSTREAMCLI appstreamcli)
if(APPSTREAMCLI)
  add_test(NAME metainfo_kde
           COMMAND ${APPSTREAMCLI} validate --no-net --pedantic
                   "${CMAKE_CURRENT_BINARY_DIR}/${KDE_APP_ID}.metainfo.xml")
endif()
