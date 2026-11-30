# Midi Fadester: the suite's shared help language vectors (help everywhere, design v2 A0)
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# tests/vectors/help-lang.tsv is the same file in streamdeck-fadester, midi-fadester and obs-playlister. Its SHA-256
# (CRLF read as LF, so a Windows checkout gives the same) must be the constant below: an edit here fails this check
# until the constant is updated, and the same constant in the other two repos then shows the copies differ.
# Usage: cmake -DVECTORS_FILE=<path> [-DEXPECTED_SHA256=<hash>] -P check-help-vectors.cmake

set(_shared_sha256 "2cc378cdd0a7c7bd5ee7033a2d3b1cb48e689ab71c6f990640d0f007f2cf1736")
if(NOT DEFINED EXPECTED_SHA256)
  set(EXPECTED_SHA256 "${_shared_sha256}")
endif()
if(NOT EXISTS "${VECTORS_FILE}")
  message(FATAL_ERROR "help vectors: ${VECTORS_FILE} is missing")
endif()
file(READ "${VECTORS_FILE}" _text)
string(REPLACE "\r\n" "\n" _text "${_text}")
string(SHA256 _got "${_text}")
if(NOT _got STREQUAL EXPECTED_SHA256)
  message(FATAL_ERROR "help vectors: ${VECTORS_FILE} has SHA-256 ${_got}, the suite's copies have ${EXPECTED_SHA256}")
endif()
message(STATUS "help vectors: SHA-256 ${_got} matches the suite's copies")
