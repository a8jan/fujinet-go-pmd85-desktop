cmake_minimum_required(VERSION 3.20)

# Must be set before project() to take effect. Left unset, Clang stamps every
# binary with the build machine's SDK version as its minimum macOS, and an
# older Mac refuses the app ("The app cannot run on the current OS version")
# whatever Info.plist's LSMinimumSystemVersion says. 13.3 matches the siblings
# and Info.plist.in; the FujiNet runtime build gets it too (FujiNetRuntime.cmake).
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.3" CACHE STRING "Minimum macOS version")
endif()

# The version lives here and nowhere else: the About boxes, the macOS bundle
# and the release workflow all take it from PROJECT_VERSION.
project(fujinet-go-pmd85-desktop VERSION 0.3.0 LANGUAGES C CXX)

add_compile_definitions(PMD85_VERSION_STRING="${PROJECT_VERSION}")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Which native frontend(s) to build. Each is found-or-skipped so a lean
# machine can still build the other one (or just the core + tests).
set(FRONTEND "all" CACHE STRING
    "Frontend to build: gnome, kde, macos, windows, all, none")

# Included here, at the top of the tree, so every subdirectory sees the
# *variables* it defines: GNUInstallDirs caches CMAKE_INSTALL_DATADIR as an
# empty string and only sets its non-cache fallback (share) in the including
# scope. Including it in a subdirectory leaves the frontends with an empty
# DATADIR -- and "${CMAKE_INSTALL_DATADIR}/applications" then resolves to the
# absolute path /applications, outside the prefix.
include(GNUInstallDirs)

include(cmake/Dependencies.cmake)
include(cmake/StageGPMD85.cmake)

# Where the FujiNet runtime is built and collected (cmake/FujiNetRuntime.cmake),
# which uninstalled runs and tests load from. A cross build (the Windows app
# from Linux) gets a tree of its own in its build directory: the script empties
# its output folder on every build, and the host build's libfujinet.so there
# is what the dev runs use.
if(CMAKE_CROSSCOMPILING)
  set(PMD85_FUJINET_WORK "${CMAKE_BINARY_DIR}/fujinet-work")
else()
  set(PMD85_FUJINET_WORK "${CMAKE_SOURCE_DIR}/tools/fujinet/work")
endif()

enable_testing()
add_subdirectory(core)

# The FujiNet runtime: built from the pinned firmware sources as part of the
# normal build. Set up before the frontends so the macOS bundle can depend on
# the library it packs.
if(EXISTS "${CMAKE_SOURCE_DIR}/cmake/FujiNetRuntime.cmake")
  include(cmake/FujiNetRuntime.cmake)
endif()

# Each frontend is native to one platform; with FRONTEND=all (the default)
# only the host's viable frontends are considered. add_frontend skips a
# directory that has no CMakeLists.txt yet; naming it explicitly is an error.
function(add_frontend name)
  if(NOT EXISTS "${CMAKE_SOURCE_DIR}/frontends/${name}/CMakeLists.txt")
    if(FRONTEND STREQUAL name)
      message(FATAL_ERROR "The ${name} frontend is not implemented yet.")
    endif()
    message(STATUS "${name} frontend: not implemented yet -- skipping")
    return()
  endif()
  add_subdirectory("frontends/${name}")
endfunction()

if(FRONTEND STREQUAL "gnome" OR (FRONTEND STREQUAL "all" AND UNIX AND NOT APPLE))
  add_frontend(gnome)
endif()
if(FRONTEND STREQUAL "kde" OR (FRONTEND STREQUAL "all" AND UNIX AND NOT APPLE))
  add_frontend(kde)
endif()
if(FRONTEND STREQUAL "macos" OR (FRONTEND STREQUAL "all" AND APPLE))
  add_frontend(macos)
endif()
if(FRONTEND STREQUAL "windows" OR (FRONTEND STREQUAL "all" AND WIN32))
  add_frontend(windows)
endif()

# Application icons (the FujiNet Go mark in PMD 85 colours, rendered by
# tools/icons/make-icons.py). Desktop environments look the icon up by the
# desktop-entry id, so the art is installed under each frontend's id, at
# every hicolor size. Only for frontends actually built here.
set(PMD85_ICON_SIZES 16 24 32 48 64 128 192 256 512)
set(PMD85_ICON_TARGETS_AND_IDS
  fujinet-go-pmd85-gnome online.fujinet.go.pmd85.gnome
  fujinet-go-pmd85-kde online.fujinet.go.pmd85.kde)
list(LENGTH PMD85_ICON_TARGETS_AND_IDS _pmd85_icon_n)
math(EXPR _pmd85_icon_last "${_pmd85_icon_n} - 1")
foreach(_i RANGE 0 ${_pmd85_icon_last} 2)
  list(GET PMD85_ICON_TARGETS_AND_IDS ${_i} _target)
  math(EXPR _j "${_i} + 1")
  list(GET PMD85_ICON_TARGETS_AND_IDS ${_j} _id)
  if(TARGET ${_target})
    foreach(_size IN LISTS PMD85_ICON_SIZES)
      install(FILES data/icons/hicolor/${_size}x${_size}/apps/fujinet-go-pmd85.png
              DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps
              RENAME ${_id}.png)
    endforeach()
  endif()
endforeach()

# ---- packaging ------------------------------------------------------------
#
# .deb, .rpm and .tar.gz through CPack (.github/workflows/packages.yml builds
# them, SDL3 linked statically). One package per frontend, as in the
# family's fujinet-go-atari800-desktop: GNOME (GTK4/libadwaita) and KDE
# (Qt6) need entirely different runtime libraries.
if(FRONTEND STREQUAL "gnome")
  set(CPACK_PACKAGE_NAME "fujinet-go-pmd85-gnome")
elseif(FRONTEND STREQUAL "kde")
  set(CPACK_PACKAGE_NAME "fujinet-go-pmd85-kde")
else()
  set(CPACK_PACKAGE_NAME "fujinet-go-pmd85")
endif()

set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_VENDOR "FujiNet")
set(CPACK_PACKAGE_CONTACT "https://github.com/a8jan/fujinet-go-pmd85-desktop/issues")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://fujinet.online/")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "The Tesla PMD 85 computers with a built-in FujiNet")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
# The app has its install paths compiled in (PMD85_INSTALL_LIBDIR and
# _DATADIR, core/CMakeLists.txt), so the package must go where the build was
# configured for: configure with -DCMAKE_INSTALL_PREFIX=/usr for a package.
set(CPACK_PACKAGING_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")
set(CPACK_STRIP_FILES ON)

if(UNIX AND NOT APPLE)
  set(CPACK_GENERATOR "DEB;RPM;TGZ")

  # The dependencies come from what is actually linked (dpkg-shlibdeps,
  # rpmbuild's own generator), not a hand-kept list.
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  set(CPACK_DEBIAN_PACKAGE_SECTION "games")
  set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "${CPACK_PACKAGE_HOMEPAGE_URL}")
  # libfujinet sits in a private directory the app finds by itself; its
  # own libraries (OpenSSL, expat, zlib) become the package's dependencies
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS
      "${CMAKE_INSTALL_FULL_LIBDIR}/fujinet-go-pmd85")
  # the distro's names: fujinet-go-pmd85-gnome_0.1.0_amd64.deb
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

  set(CPACK_RPM_PACKAGE_AUTOREQPROV ON)
  set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-or-later")
  set(CPACK_RPM_PACKAGE_GROUP "Amusements/Games")
  set(CPACK_RPM_PACKAGE_URL "${CPACK_PACKAGE_HOMEPAGE_URL}")
  # fujinet-go-pmd85-gnome-0.1.0-1.x86_64.rpm
  set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
  # fujinet-go-pmd85-gnome-0.1.0-linux-x86_64.tar.gz (not CPack's "-Linux")
  set(CPACK_ARCHIVE_FILE_NAME
      "${CPACK_PACKAGE_NAME}-${PROJECT_VERSION}-linux-${CMAKE_SYSTEM_PROCESSOR}")
endif()

include(CPack)
