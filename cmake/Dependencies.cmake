# External source dependencies.
#
# Standard practice for every target: the build provides each dependency for
# itself. A plain `git clone` of this repository (no --recurse-submodules),
# GNOME Builder, a flatpak build or a source tarball all end up with a usable
# checkout without the developer having to know the dependency exists.
#
# Two dependencies, both pinned git submodules under third_party/:
#
#   GPMD85Emulator    Martin and Roman Borik's Tesla PMD 85 emulator (MIT).
#                     Only its machine sources are built -- see
#                     cmake/StageGPMD85.cmake -- so its own Dear ImGui
#                     submodule is never needed and never fetched.
#   fujinet-firmware  the FujiNet PC build, COCO (DriveWire) target. The PMD 85
#                     speaks DriveWire through its Becker port exactly like the
#                     CoCo does; the firmware's MRM media type (since 9108b445a,
#                     "[drivewire] Add MRM media type (PMD85 ROM module)")
#                     serves the ROM-module images the Becker device
#                     downloads.
#
# Resolution order for each dependency:
#   1. <NAME>_SRC (cache variable or environment) -- an out-of-tree working
#      checkout, which is how the dependencies are developed in tandem, e.g.
#      cmake -B build -DGPMD85_SRC=~/Workspace/GPMD85Emulator
#   2. third_party/<name>, initialising the submodule when this tree is a git
#      checkout.
#   3. With no git metadata to work from (release tarballs, some IDE source
#      copies): a direct clone of the pinned commit.

find_package(Git QUIET)

# GPMD85Emulator main, "config version moved to CMakeLists + small refactor of
# trace msgs" (2026-11-09).
set(GPMD85_COMMIT "10c6ad7f62a20efee1228bb1cf2abcb702c6bfde")
set(GPMD85_URL "https://github.com/mborik/GPMD85Emulator.git")

# fujinet-firmware master (511dfeebe, 2026-12-10): the first with the PMD 85
# ROM push, #2660 (DBC frames over Bus-over-IP too) and #2661 (.rmm/.mrm
# pushed to the cartridge, no longer served as drive 3). Before it a60742caf,
# fujinet-go-coco-desktop's pin. Pin a commit on master, never a PR's head:
# a head on a deleted branch can't be fetched by flatpak-builder (0c9f00c16).
set(FUJINET_COMMIT "511dfeebe428ed8401e3aee2aca3a30d572b7b0e")
set(FUJINET_URL "https://github.com/FujiNetWIFI/fujinet-firmware")

# pmd85_provide_dependency(NAME <n> PATH <p> SENTINEL <file> OVERRIDE <VAR>
#                         RESULT <out>
#                         [URL <u> COMMIT <sha>]        # git dependency
#                         [ARCHIVE <url> [FALLBACK <url>] SHA256 <hash> [STRIP <dir>]])
#
# SENTINEL is a path inside the checkout that only exists once the sources are
# really there -- an empty submodule directory is otherwise indistinguishable
# from a populated one, and a half-extracted archive from a complete one.
function(pmd85_provide_dependency)
  cmake_parse_arguments(DEP ""
    "NAME;PATH;URL;COMMIT;ARCHIVE;FALLBACK;SHA256;STRIP;SENTINEL;OVERRIDE;RESULT" ""
    ${ARGN})

  # 1. Explicit override: a checkout the developer maintains themselves.
  set(_override "")
  if(DEFINED ${DEP_OVERRIDE})
    set(_override "${${DEP_OVERRIDE}}")
  elseif(DEFINED ENV{${DEP_OVERRIDE}})
    set(_override "$ENV{${DEP_OVERRIDE}}")
  endif()
  if(_override)
    if(NOT EXISTS "${_override}/${DEP_SENTINEL}")
      message(FATAL_ERROR
        "${DEP_OVERRIDE}=${_override} does not look like a ${DEP_NAME} "
        "checkout (no ${DEP_SENTINEL}).")
    endif()
    message(STATUS "${DEP_NAME}: using ${_override} (${DEP_OVERRIDE})")
    set(${DEP_RESULT} "${_override}" PARENT_SCOPE)
    return()
  endif()

  set(_path "${CMAKE_SOURCE_DIR}/${DEP_PATH}")

  if(NOT EXISTS "${_path}/${DEP_SENTINEL}" AND DEP_ARCHIVE)
    # 2a. Archive dependency: download the pin and unpack it.
    #
    # Extract into a scratch directory first and move the result into place
    # only once it is complete, so an interrupted configure cannot leave a
    # partial tree that the sentinel test would go on to accept.
    set(_dl "${CMAKE_BINARY_DIR}/_deps/${DEP_NAME}.archive")
    set(_tmp "${CMAKE_BINARY_DIR}/_deps/${DEP_NAME}-extract")

    if(NOT EXISTS "${_dl}")
      message(STATUS "${DEP_NAME}: downloading ${DEP_ARCHIVE}")
      set(_dl_rc 1)
      set(_dl_msg "")
      foreach(_url IN ITEMS "${DEP_ARCHIVE}" "${DEP_FALLBACK}")
        if(NOT _url OR _dl_rc EQUAL 0)
          continue()
        endif()
        # No EXPECTED_HASH here: on a failed download it raises a CMake error
        # that fails the configure even with STATUS, and the fallback would
        # never run. The hash is checked by hand below instead.
        file(DOWNLOAD "${_url}" "${_dl}"
             TLS_VERIFY ON
             STATUS _dl_status)
        list(GET _dl_status 0 _dl_rc)
        list(GET _dl_status 1 _dl_msg)
        if(_dl_rc EQUAL 0)
          file(SHA256 "${_dl}" _dl_hash)
          if(NOT _dl_hash STREQUAL "${DEP_SHA256}")
            set(_dl_rc 1)
            set(_dl_msg "SHA256 ${_dl_hash} is not the pinned ${DEP_SHA256}")
          endif()
        endif()
        if(NOT _dl_rc EQUAL 0)
          file(REMOVE "${_dl}")
          message(STATUS "${DEP_NAME}: ${_url} failed: ${_dl_msg}")
        endif()
      endforeach()
      if(NOT _dl_rc EQUAL 0)
        message(FATAL_ERROR
          "Could not download ${DEP_NAME} from ${DEP_ARCHIVE} (or ${DEP_FALLBACK}): ${_dl_msg}\n"
          "Download it by hand and unpack it, then point ${DEP_OVERRIDE} at "
          "the result.")
      endif()
    endif()

    file(REMOVE_RECURSE "${_tmp}")
    file(MAKE_DIRECTORY "${_tmp}")
    file(ARCHIVE_EXTRACT INPUT "${_dl}" DESTINATION "${_tmp}")

    set(_extracted "${_tmp}")
    if(DEP_STRIP)
      set(_extracted "${_tmp}/${DEP_STRIP}")
    endif()
    if(NOT EXISTS "${_extracted}/${DEP_SENTINEL}")
      message(FATAL_ERROR
        "${DEP_NAME} archive did not contain ${DEP_STRIP}/${DEP_SENTINEL} "
        "(${DEP_ARCHIVE}).")
    endif()

    file(REMOVE_RECURSE "${_path}")
    get_filename_component(_parent "${_path}" DIRECTORY)
    file(MAKE_DIRECTORY "${_parent}")
    file(RENAME "${_extracted}" "${_path}")
    file(REMOVE_RECURSE "${_tmp}")

  elseif(NOT EXISTS "${_path}/${DEP_SENTINEL}")
    find_package(Git QUIET)
    if(NOT GIT_FOUND)
      message(FATAL_ERROR
        "${DEP_NAME} is missing and git is not installed. Either install git "
        "or unpack ${DEP_URL} (commit ${DEP_COMMIT}) into ${DEP_PATH}.")
    endif()

    if(EXISTS "${CMAKE_SOURCE_DIR}/.git")
      # 2b. Submodule checkout. --filter=blob:none keeps the fetch to the
      # history the build needs; fujinet-firmware is a large repository.
      message(STATUS "${DEP_NAME}: fetching submodule ${DEP_PATH}")
      execute_process(
        COMMAND ${GIT_EXECUTABLE} submodule update --init --filter=blob:none
                -- "${DEP_PATH}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE _rc)
      if(NOT _rc EQUAL 0)
        # Older servers/mirrors may refuse partial clones.
        execute_process(
          COMMAND ${GIT_EXECUTABLE} submodule update --init -- "${DEP_PATH}"
          WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
          RESULT_VARIABLE _rc)
      endif()
    endif()

    if(NOT EXISTS "${_path}/${DEP_SENTINEL}")
      # 3. No git metadata (tarball): clone the pin outright.
      message(STATUS "${DEP_NAME}: cloning ${DEP_URL} @ ${DEP_COMMIT}")
      file(REMOVE_RECURSE "${_path}")
      execute_process(
        COMMAND ${GIT_EXECUTABLE} clone --filter=blob:none "${DEP_URL}" "${_path}"
        RESULT_VARIABLE _rc)
      if(_rc EQUAL 0)
        execute_process(
          COMMAND ${GIT_EXECUTABLE} -c advice.detachedHead=false checkout
                  --quiet "${DEP_COMMIT}"
          WORKING_DIRECTORY "${_path}"
          RESULT_VARIABLE _rc)
      endif()
    endif()
  endif()

  if(NOT EXISTS "${_path}/${DEP_SENTINEL}")
    if(DEP_ARCHIVE)
      message(FATAL_ERROR
        "Could not provide ${DEP_NAME}. Unpack ${DEP_ARCHIVE} into "
        "${DEP_PATH}, or point ${DEP_OVERRIDE} at an existing checkout.")
    else()
      message(FATAL_ERROR
        "Could not provide ${DEP_NAME}. Fetch it manually with\n"
        "    git submodule update --init ${DEP_PATH}\n"
        "or point ${DEP_OVERRIDE} at an existing checkout.")
    endif()
  endif()

  # Warn when a git checkout has drifted from the pin recorded here -- the
  # FujiNet source patches are anchored to exact text and fail confusingly
  # against a drifted tree.
  if(DEP_COMMIT AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
    find_package(Git QUIET)
    if(GIT_FOUND)
      execute_process(
        COMMAND ${GIT_EXECUTABLE} -C "${_path}" rev-parse HEAD
        OUTPUT_VARIABLE _head OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET RESULT_VARIABLE _rc)
      if(_rc EQUAL 0 AND NOT _head STREQUAL DEP_COMMIT)
        message(STATUS
          "${DEP_NAME}: checkout is ${_head}, pinned ${DEP_COMMIT} "
          "(cmake/Dependencies.cmake)")
      endif()
    endif()
  endif()

  message(STATUS "${DEP_NAME}: ${_path}")
  set(${DEP_RESULT} "${_path}" PARENT_SCOPE)
endfunction()
