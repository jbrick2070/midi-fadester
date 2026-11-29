# Midi Fadester
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# A negative test of check-obs-labels.cmake: runs it on LOCALE_DIR (ONLY_PRESENT, with EXTRA_INFLECTED when given) and
# passes only when it fails, with a non-zero exit, and its report holds EXPECT. Run with:
#   cmake -DSCRIPT=<check-obs-labels.cmake> -DLOCALE_DIR=<dir> -DLABELS_FILE=<json> -DEXPECT=<text>
#         [-DEXTRA_INFLECTED=<entry>] [-DMAKE_DIR=ON] -P check-obs-labels-fails.cmake

cmake_minimum_required(VERSION 3.28)

foreach(_required IN ITEMS SCRIPT LOCALE_DIR LABELS_FILE EXPECT)
  if(NOT ${_required})
    message(FATAL_ERROR "${_required} is required")
  endif()
endforeach()

# MAKE_DIR: LOCALE_DIR is made (empty) first, for the "no language file" case
if(MAKE_DIR)
  file(REMOVE_RECURSE "${LOCALE_DIR}")
  file(MAKE_DIRECTORY "${LOCALE_DIR}")
endif()
set(_extra "")
if(EXTRA_INFLECTED)
  set(_extra "-DEXTRA_INFLECTED=${EXTRA_INFLECTED}")
endif()
execute_process(
  COMMAND
    "${CMAKE_COMMAND}" "-DLOCALE_DIR=${LOCALE_DIR}" "-DLABELS_FILE=${LABELS_FILE}" -DONLY_PRESENT=ON ${_extra} -P
    "${SCRIPT}"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _output
)
if(_result EQUAL 0)
  message(FATAL_ERROR "check-obs-labels passed on ${LOCALE_DIR}; it should have failed with: ${EXPECT}\n${_output}")
endif()
string(FIND "${_output}" "${EXPECT}" _at)
if(_at EQUAL -1)
  message(FATAL_ERROR "check-obs-labels failed, but without: ${EXPECT}\n${_output}")
endif()
message(STATUS "check-obs-labels failed as it should (exit ${_result}): ${EXPECT}")
