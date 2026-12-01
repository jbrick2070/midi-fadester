# Visual Sidechain: the hotkeys' wiring in vs-module.c
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# vs-module.c needs a running OBS; this source check fails when its use of the hotkeys' gate (vs-hotkey-gate.h) is
# taken away: the five hotkeys are registered only inside "if (vs_hotkey_gate_open_if_pinned())", every hotkey callback
# and every task it queues enters the gate and leaves it, OBS's EXIT closes it, and unload drains it. test-hotkey-gate
# tests the gate itself. Run with:
#   cmake -DSOURCE=<vs-module.c> [-DREMOVE=<text>] -P check-hotkeys-wiring.cmake
# REMOVE takes a text out of the file first (the negative tests: each removal must be caught).

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE OR NOT EXISTS "${SOURCE}")
  message(FATAL_ERROR "SOURCE is required and must exist")
endif()
file(READ "${SOURCE}" _src)
string(REPLACE "\r\n" "\n" _src "${_src}")
if(DEFINED REMOVE AND NOT "${REMOVE}" STREQUAL "")
  string(REPLACE "${REMOVE}" "" _src "${_src}")
endif()

set(_faults "")

# The text of one function: from its definition line to the first "\n}\n" after it.
function(function_body name out)
  string(FIND "${_src}" "\n${name}\n{" _at)
  if(_at EQUAL -1)
    set(${out} "" PARENT_SCOPE)
    return()
  endif()
  string(SUBSTRING "${_src}" ${_at} -1 _rest)
  string(FIND "${_rest}" "\n}\n" _end)
  string(SUBSTRING "${_rest}" 0 ${_end} _body)
  set(${out} "${_body}" PARENT_SCOPE)
endfunction()

foreach(
  _fn
  IN
  ITEMS
    "static void on_panic_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)"
    "static void on_restore_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)"
    "static void on_tap_tempo_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)"
    "static void on_lock_bpm_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)"
    "static void on_resync_downbeat_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)"
    "static void panic_walk_task(void *param)"
    "static void restore_walk_task(void *param)"
    "static void tempo_emit_task(void *param)"
)
  function_body("${_fn}" _body)
  string(FIND "${_body}" "if (!vs_hotkey_gate_enter())" _enter)
  string(FIND "${_body}" "vs_hotkey_gate_leave();" _leave)
  if(_enter EQUAL -1 OR _leave EQUAL -1 OR _leave LESS _enter)
    string(APPEND _faults "\n  the gate: '${_fn}' does not enter and leave it")
  endif()
endforeach()

function_body("bool vs_module_load(void)" _load)
string(FIND "${_load}" "if (vs_hotkey_gate_open_if_pinned()) {" _pinned)
string(FIND "${_load}" "obs_hotkey_register_frontend(" _first_register)
if(_pinned EQUAL -1 OR _first_register EQUAL -1 OR _first_register LESS _pinned)
  string(APPEND _faults "\n  the pin: the hotkeys are registered outside 'if (vs_hotkey_gate_open_if_pinned())'")
endif()

function_body("static void on_frontend_event(enum obs_frontend_event event, void *data)" _events)
string(FIND "${_events}" "vs_hotkey_gate_close();" _exit)
if(_exit EQUAL -1)
  string(APPEND _faults "\n  OBS's exit: the gate is not closed")
endif()

function_body("void vs_module_unload(void)" _unload)
string(FIND "${_unload}" "vs_hotkey_gate_close_and_drain();" _drain)
if(_drain EQUAL -1)
  string(APPEND _faults "\n  unload: the gate is not drained")
endif()

if(NOT "${_faults}" STREQUAL "")
  message(FATAL_ERROR "Visual Sidechain hotkeys wiring in ${SOURCE}:${_faults}")
endif()
message(STATUS "Visual Sidechain hotkeys wiring: every hook is in place")
