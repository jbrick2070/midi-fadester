# Midi Fadester: a negative test of a check script
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Runs SCRIPT (cmake -P) with SCRIPT_ARGS and passes only when it fails with a non-zero exit, its report holds every
# EXPECT text and none of the FORBID texts. Runs of spaces and line breaks count as one space in the report and in every
# EXPECT and FORBID text, as CMake wraps an error message at any space. Several values are separated by "|||", which no
# check's message holds (a single "|" or ";" may appear in a text). Run with:
#   cmake -DSCRIPT=<check.cmake> "-DSCRIPT_ARGS=-DA=1|||-DB=2" "-DEXPECT=<text>|||<text>" ["-DFORBID=<text>"]
#         -P expect-failure.cmake

cmake_minimum_required(VERSION 3.28)

foreach(_required IN ITEMS SCRIPT EXPECT)
  if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
    message(FATAL_ERROR "${_required} is required")
  endif()
endforeach()

# Calls body(<value>) for each "|||"-separated value of text, without CMake's list splitting (a value may hold ";")
macro(for_each_value text body)
  set(_rest "${text}")
  while(NOT "${_rest}" STREQUAL "")
    string(FIND "${_rest}" "|||" _sep)
    if(_sep EQUAL -1)
      set(_value "${_rest}")
      set(_rest "")
    else()
      string(SUBSTRING "${_rest}" 0 ${_sep} _value)
      math(EXPR _next "${_sep} + 3")
      string(SUBSTRING "${_rest}" ${_next} -1 _rest)
    endif()
    cmake_language(CALL ${body} "${_value}")
  endwhile()
endmacro()

set(_args "")
function(add_arg value)
  set(_args ${_args} "${value}" PARENT_SCOPE)
endfunction()
for_each_value("${SCRIPT_ARGS}" add_arg)

execute_process(
  COMMAND "${CMAKE_COMMAND}" ${_args} -P "${SCRIPT}"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _output
)
if(_result EQUAL 0)
  message(FATAL_ERROR "${SCRIPT} passed; it should have failed\n${_output}")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_output}")

function(expect_text value)
  string(REGEX REPLACE "[ \t\r\n]+" " " _text "${value}")
  string(FIND "${_flat}" "${_text}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "${SCRIPT} failed, but without: ${_text}\n${_output}")
  endif()
endfunction()
for_each_value("${EXPECT}" expect_text)

function(forbid_text value)
  string(REGEX REPLACE "[ \t\r\n]+" " " _text "${value}")
  string(FIND "${_flat}" "${_text}" _at)
  if(NOT _at EQUAL -1)
    message(FATAL_ERROR "${SCRIPT} reported what it should not: ${_text}\n${_output}")
  endif()
endfunction()
if(DEFINED FORBID)
  for_each_value("${FORBID}" forbid_text)
endif()
message(STATUS "${SCRIPT} failed as expected")
