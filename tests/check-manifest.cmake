# Midi Fadester
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The manifest.json the build made for OBS's Plugin Manager (OBS 32+; libobs obs_module_load_metadata reads it from the
# module's data folder): valid JSON, no @VARIABLE@ left by configure_file, every key OBS 33 reads, the version given, and
# an os_arch for this platform. Run with:
#   cmake -DMANIFEST=<manifest.json> -DEXPECT_VERSION=<x.y.z> -DEXPECT_OS_ARCH_REGEX=<regex> -P check-manifest.cmake

cmake_minimum_required(VERSION 3.28)

foreach(_required IN ITEMS MANIFEST EXPECT_VERSION EXPECT_OS_ARCH_REGEX)
  if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
    message(FATAL_ERROR "${_required} is required")
  endif()
endforeach()

if(NOT EXISTS "${MANIFEST}")
  message(FATAL_ERROR "manifest: ${MANIFEST} is missing")
endif()
file(READ "${MANIFEST}" _json)

if(_json MATCHES "@[A-Za-z_][A-Za-z0-9_]*@")
  message(FATAL_ERROR "manifest: ${CMAKE_MATCH_0} was not filled in")
endif()

string(JSON _type ERROR_VARIABLE _error TYPE "${_json}")
if(_error OR NOT _type STREQUAL "OBJECT")
  message(FATAL_ERROR "manifest: not a JSON object (${_error})")
endif()

set(_faults "")
set(
  _text_keys
  display_name
  id
  name
  version
  os_arch
  description
  long_description
)
foreach(_key IN LISTS _text_keys)
  string(JSON _value ERROR_VARIABLE _error GET "${_json}" ${_key})
  if(_error OR "${_value}" STREQUAL "")
    list(APPEND _faults "${_key} is missing or empty")
  endif()
endforeach()
foreach(_key IN ITEMS repository website support)
  string(JSON _value ERROR_VARIABLE _error GET "${_json}" urls ${_key})
  if(_error OR "${_value}" STREQUAL "")
    list(APPEND _faults "urls.${_key} is missing or empty")
  endif()
endforeach()
foreach(_key IN ITEMS has_banner has_icon)
  string(JSON _value ERROR_VARIABLE _error TYPE "${_json}" ${_key})
  if(_error OR NOT _value STREQUAL "BOOLEAN")
    list(APPEND _faults "${_key} is not true or false")
  endif()
endforeach()

string(JSON _version ERROR_VARIABLE _error GET "${_json}" version)
if(NOT _error AND NOT _version STREQUAL EXPECT_VERSION)
  list(APPEND _faults "version is ${_version}, expected ${EXPECT_VERSION}")
endif()
string(JSON _os_arch ERROR_VARIABLE _error GET "${_json}" os_arch)
if(NOT _error AND NOT _os_arch MATCHES "${EXPECT_OS_ARCH_REGEX}")
  list(APPEND _faults "os_arch is ${_os_arch}, expected ${EXPECT_OS_ARCH_REGEX}")
endif()

if(DEFINED README AND NOT "${README}" STREQUAL "")
  if(NOT EXISTS "${README}")
    list(APPEND _faults "README ${README} is missing")
  else()
    file(READ "${README}" _readme)
    string(REPLACE "." "\\." _expect_version_re "${EXPECT_VERSION}")
    if(NOT _readme MATCHES "(^|[^0-9.])Version ${_expect_version_re}[^0-9.]")
      list(APPEND _faults "README does not name Version ${EXPECT_VERSION}")
    endif()
    string(TOLOWER "${_readme}" _readme_norm)
    string(ASCII 194 160 _utf8_nbsp)
    string(REPLACE "${_utf8_nbsp}" " " _readme_norm "${_readme_norm}")
    string(REGEX REPLACE "(^|\n)[ \t]*\\[[^]\r\n]+\\]:[^\r\n]*" "\\1" _readme_norm "${_readme_norm}")
    string(REGEX REPLACE "\\[([^]\r\n]*)\\]\\(<[^>\r\n]*>[^)\r\n]*\\)" "\\1" _readme_norm "${_readme_norm}")
    set(_prev_readme_norm "")
    while(NOT "${_readme_norm}" STREQUAL "${_prev_readme_norm}")
      set(_prev_readme_norm "${_readme_norm}")
      string(REGEX REPLACE "(\\]\\([^()\r\n]*)\\([^()\r\n]*\\)" "\\1" _readme_norm "${_readme_norm}")
    endwhile()
    string(REGEX REPLACE "\\[([^]\r\n]*)\\]\\([^()\r\n]*\\)" "\\1" _readme_norm "${_readme_norm}")
    string(REGEX REPLACE "\\[([^]\r\n]*)\\]\\[[^]\r\n]*\\]" "\\1" _readme_norm "${_readme_norm}")
    string(REGEX REPLACE "\\[([^]\r\n]*)\\]" "\\1" _readme_norm "${_readme_norm}")
    string(REGEX REPLACE "<[^>]*>" "" _readme_norm "${_readme_norm}")
    string(
      REGEX REPLACE "&(nbsp|ensp|emsp|thinsp);|&#0*(9|10|13|32|160);|&#x0*(9|a|d|20|a0);"
      " "
      _readme_norm
      "${_readme_norm}"
    )
    string(REGEX REPLACE "[\\*_~`]" "" _readme_norm "${_readme_norm}")
    string(REGEX REPLACE "[ \t\r\n]+" " " _readme_norm "${_readme_norm}")
    string(REGEX MATCHALL "current release" _all_current_markers "${_readme_norm}")
    list(LENGTH _all_current_markers _all_current_count)
    if(NOT _all_current_count EQUAL 1)
      list(
        APPEND _faults
        "README must declare 'current release' exactly once across all Markdown/plain-text forms, found ${_all_current_count}"
      )
    endif()
    if(
      NOT
        _readme
          MATCHES
          "\\*\\*${_expect_version_re}\\*\\* \\([0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]\\) is the current release:"
    )
      list(
        APPEND _faults
        "README current release entry does not match **${EXPECT_VERSION}** (YYYY-MM-DD) is the current release:"
      )
    endif()
  endif()
endif()

if(_faults)
  list(JOIN _faults "; " _report)
  message(FATAL_ERROR "manifest: ${_report}")
endif()
message(STATUS "manifest: ${MANIFEST} is complete (version ${_version}, ${_os_arch})")
