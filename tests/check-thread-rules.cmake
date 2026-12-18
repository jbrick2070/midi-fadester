# Midi Fadester: thread and locking rules across src/
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Checks structural thread and locking invariants in src/obs/mfd-engine.c (and other sources added in later sprints).
# Run with:
#   cmake -DSOURCE_DIR=<repo> [-DREMOVE=<text>] -P check-thread-rules.cmake
# REMOVE takes a text out of the read source first (the negative tests: each removal must be caught).

cmake_minimum_required(VERSION 3.28)

if(
  NOT DEFINED SOURCE_DIR
  OR NOT EXISTS "${SOURCE_DIR}/src/obs/mfd-engine.c"
  OR NOT EXISTS "${SOURCE_DIR}/src/obs/mfd-layer-filter.c"
  OR NOT EXISTS "${SOURCE_DIR}/src/vs/obs/audio-tap.c"
)
  message(
    FATAL_ERROR
    "SOURCE_DIR is required and must contain src/obs/mfd-engine.c, src/obs/mfd-layer-filter.c and src/vs/obs/audio-tap.c"
  )
endif()

file(READ "${SOURCE_DIR}/src/obs/mfd-engine.c" _engine)
string(REPLACE "\r\n" "\n" _engine "${_engine}")
file(READ "${SOURCE_DIR}/src/obs/mfd-layer-filter.c" _layer_filter)
string(REPLACE "\r\n" "\n" _layer_filter "${_layer_filter}")
file(READ "${SOURCE_DIR}/src/vs/obs/audio-tap.c" _tap)
string(REPLACE "\r\n" "\n" _tap "${_tap}")
if(DEFINED REMOVE AND NOT "${REMOVE}" STREQUAL "")
  string(REPLACE "${REMOVE}" "" _engine "${_engine}")
  string(REPLACE "${REMOVE}" "" _layer_filter "${_layer_filter}")
  string(REPLACE "${REMOVE}" "" _tap "${_tap}")
endif()

set(_faults "")

# The text of one function: from "\n<prefix>" to the first "\n}\n" after it (works for wrapped signatures).
function(function_body_from text prefix out)
  string(FIND "${text}" "\n${prefix}" _at)
  if(_at EQUAL -1)
    set(${out} "" PARENT_SCOPE)
    return()
  endif()
  string(SUBSTRING "${text}" ${_at} -1 _rest)
  string(FIND "${_rest}" "\n}\n" _end)
  if(_end EQUAL -1)
    set(${out} "${_rest}" PARENT_SCOPE)
    return()
  endif()
  string(SUBSTRING "${_rest}" 0 ${_end} _body)
  set(${out} "${_body}" PARENT_SCOPE)
endfunction()

# Fails unless every text is in body, in this order.
function(require_in_order what body)
  set(_pos 0)
  foreach(_text IN LISTS ARGN)
    string(SUBSTRING "${body}" ${_pos} -1 _tail)
    string(FIND "${_tail}" "${_text}" _found)
    if(_found EQUAL -1)
      set(_faults "${_faults}\n  ${what}: '${_text}' is missing (or out of order)" PARENT_SCOPE)
      return()
    endif()
    math(EXPR _pos "${_pos} + ${_found} + 1")
  endforeach()
endfunction()

function_body_from("${_engine}" "void mfd_engine_tick(struct mfd_engine *eng, float seconds)" _tick)
require_in_order(
  "the LED send after the unlock"
  "${_tick}"
  "vj_collect_leds_locked(eng,"
  "mfd_engine_unlock(eng);"
  "vj_send_leds_unlocked(eng,"
)
string(FIND "${_tick}" "mfd_winmm_send_short(" _tick_send)
if(NOT _tick_send EQUAL -1)
  set(_faults "${_faults}\n  mfd_engine_tick sends MIDI under the engine lock")
endif()
string(FIND "${_tick}" "mfd_vendor_send_mix_set(" _tick_mix)
if(NOT _tick_mix EQUAL -1)
  set(_faults "${_faults}\n  mfd_engine_tick sends a mix request")
endif()
require_in_order(
  "the Blackout release wake"
  "${_tick}"
  "if (mfd_blackout_tick(seconds)) {"
  "mfd_engine_lock(eng);"
  "eng->pending_ui_notify = true;"
  "mfd_engine_unlock(eng);"
)

function_body_from("${_engine}" "void mfd_engine_flush_pending_ui_work(struct mfd_engine *eng)" _flush)
require_in_order(
  "the mix requests on the UI thread"
  "${_flush}"
  "if (eng->mix_send_due) {"
  "mfd_engine_unlock(eng);"
  "mfd_vendor_send_mix_set(eng,"
)

function_body_from("${_engine}" "static void vj_send_leds_unlocked(" _send)
require_in_order(
  "the MIDI Out lock"
  "${_send}"
  "pthread_mutex_lock(&g_midi_out_mutex);"
  "mfd_winmm_send_short("
  "pthread_mutex_unlock(&g_midi_out_mutex);"
)

function_body_from("${_engine}" "static void midi_detach_handles_locked(" _detach)
require_in_order(
  "the MIDI Out lock"
  "${_detach}"
  "pthread_mutex_lock(&g_midi_out_mutex);"
  "eng->midi_dev.out_handle = NULL;"
  "pthread_mutex_unlock(&g_midi_out_mutex);"
)

function_body_from("${_engine}" "static void midi_install_device_locked(" _install)
require_in_order(
  "the MIDI Out lock"
  "${_install}"
  "pthread_mutex_lock(&g_midi_out_mutex);"
  "dst->out_handle = fresh->out_handle;"
  "pthread_mutex_unlock(&g_midi_out_mutex);"
)

function_body_from("${_engine}" "static void vj_leds_off_locked(" _off)
require_in_order(
  "the MIDI Out lock"
  "${_off}"
  "pthread_mutex_lock(&g_midi_out_mutex);"
  "++eng->vj_led_gen;"
  "pthread_mutex_unlock(&g_midi_out_mutex);"
)

function_body_from("${_layer_filter}" "obs_source_t *mfd_ensure_layer_opacity_filter(obs_source_t *target_source)" _ensure)
require_in_order(
  "the fade filter lock"
  "${_ensure}"
  "pthread_mutex_lock(&g_opacity_filter_mutex);"
  "obs_source_get_filter_by_name("
  "obs_source_filter_add(target_source, created);"
  "pthread_mutex_unlock(&g_opacity_filter_mutex);"
)

function_body_from("${_tap}" "void vs_audio_tap_destroy(struct vs_audio_tap *tap)" _tap_destroy)
require_in_order(
  "the audio tap's live list"
  "${_tap_destroy}"
  "pthread_mutex_lock(&g_tap_live_mutex);"
  "tap_live_remove_locked(tap);"
  "pthread_mutex_unlock(&g_tap_live_mutex);"
  "detach_tap_callbacks(tap);"
  "vs_analyzer_free(&tap->analyzer);"
)

function_body_from("${_tap}" "static void source_audio_capture_callback(" _tap_cb)
require_in_order(
  "the audio tap's live list"
  "${_tap_cb}"
  "pthread_mutex_lock(&g_tap_live_mutex);"
  "tap_live_contains_locked(tap)"
  "vs_analyzer_push_planar("
  "pthread_mutex_unlock(&g_tap_live_mutex);"
)

function_body_from("${_tap}" "bool vs_audio_tap_init(struct vs_audio_tap *tap, bool upload_gpu_textures)" _tap_init)
require_in_order(
  "the audio tap's live list"
  "${_tap_init}"
  "if (!vs_analyzer_init(&tap->analyzer, &cfg))"
  "tap_live_add(tap);"
)
require_in_order(
  "the audio tap's ready guard"
  "${_tap_init}"
  "if (!vs_analyzer_init(&tap->analyzer, &cfg))"
  "tap->analysis_ready = true;"
  "tap_live_add(tap);"
)
function_body_from("${_tap}" "void vs_audio_tap_configure(" _tap_cfg)
string(FIND "${_tap_cfg}" "if (!tap || !tap->analysis_ready)" _tap_cfg_ready)
if(_tap_cfg_ready EQUAL -1)
  set(_faults "${_faults}\n  the audio tap's ready guard: vs_audio_tap_configure missing ready check")
endif()
function_body_from("${_tap}" "static void tap_tick(" _tap_tick)
string(FIND "${_tap_tick}" "if (!tap || !tap->analysis_ready)" _tap_tick_ready)
if(_tap_tick_ready EQUAL -1)
  set(_faults "${_faults}\n  the audio tap's ready guard: tap_tick missing ready check")
endif()

if(NOT "${_faults}" STREQUAL "")
  message(FATAL_ERROR "Thread rules:${_faults}")
endif()
message(STATUS "Thread rules: every rule holds")
