# Midi Fadester: a negative test of a check script
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Runs SCRIPT (cmake -P) with SCRIPT_ARGS and passes only when it fails with a non-zero exit, its report holds every
# EXPECT text and none of the FORBID texts. Runs of spaces and line breaks count as one space on both sides, as CMake
# wraps an error message at any space. Lists are separated by "|". Run with:
#   cmake -DSCRIPT=<check.cmake> "-DSCRIPT_ARGS=-DA=1|-DB=2" "-DEXPECT=<text>|<text>" ["-DFORBID=<text>"]
#         -P expect-failure.cmake

cmake_minimum_required(VERSION 3.28)

foreach(_required IN ITEMS SCRIPT EXPECT)
  if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
    message(FATAL_ERROR "${_required} is required")
  endif()
endforeach()

string(REPLACE "|" ";" _args "${SCRIPT_ARGS}")
execute_process(
  COMMAND "${CMAKE_COMMAND}" ${_args} -P "${SCRIPT}"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _output
)
string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_output}")
if(_result EQUAL 0)
  message(FATAL_ERROR "${SCRIPT} passed; it should have failed\n${_output}")
endif()
string(REPLACE "|" ";" _expect "${EXPECT}")
foreach(_text IN LISTS _expect)
  string(REGEX REPLACE "[ \t\r\n]+" " " _text "${_text}")
  string(FIND "${_flat}" "${_text}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "${SCRIPT} failed, but without: ${_text}\n${_output}")
  endif()
endforeach()
if(DEFINED FORBID AND NOT FORBID STREQUAL "")
  string(REPLACE "|" ";" _forbid "${FORBID}")
  foreach(_text IN LISTS _forbid)
    string(FIND "${_flat}" "${_text}" _at)
    if(NOT _at EQUAL -1)
      message(FATAL_ERROR "${SCRIPT} reported what it should not: ${_text}\n${_output}")
    endif()
  endforeach()
endif()
message(STATUS "${SCRIPT} failed as expected")
