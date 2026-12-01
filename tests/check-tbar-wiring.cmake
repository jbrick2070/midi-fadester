# Midi Fadester: the T-bar requests' wiring in obs/mfd-tbar.cpp
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# core/tbar-work.c is tested against a stand-in for OBS (test-tbar-work); the calls that feed it from OBS live in
# obs/mfd-tbar.cpp, which needs a running OBS. This source check fails when one of them is taken away (T-bar design v7,
# 3.3, M21 and M25): the MIDI path tells the record before it writes; the slider's valueChanged and sliderReleased reach
# the record, directly; the record's transition is watched for transition_start and transition_stop; a first move's
# write watches every transition OBS could put on output 0; the frontend events end the record (Studio Mode, collection, exit) or hand OBS's stop to the record's own rule; exit closes the
# door; a job releases its output-0 references; module load hands the functions to the vendor file. The live checks
# L3, L4 and L6 (TESTING.md) show that OBS really calls them. Run with:
#   cmake -DSOURCE=<mfd-tbar.cpp> [-DREMOVE=<text>] -P check-tbar-wiring.cmake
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

function_body("static void execute_tbar_on_ui_thread(int pos_1024, bool do_set, bool do_release, uint64_t epoch)" _exec)
require_in_order(
  "the MIDI path"
  "${_exec}"
  "if (do_set || do_release) {"
  "mfd_tbar_record_on_midi_write(&g_tbar_record, tbar_host());"
  "if (do_set) {"
)

# A disabled slider on the MIDI path (Codex round 1 on 6f9f391): nothing is written, and a throw under way ends
# cleanly, its T-bar left to the operator: Midi Fadester's throw state cleared (the T-bar requests not kept busy), the
# epoch counted as released (no later command of it writes), and the engine told, so its latch is let go.
require_in_order(
  "a disabled slider on the MIDI path"
  "${_exec}"
  "if (epoch <= g_tbar_ui_last_released_epoch) {"
  "if (!mfd_tbar_slider_drivable(g_tbar_slider.data())) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch);"
  "return;"
  "mfd_tbar_record_on_midi_write(&g_tbar_record, tbar_host());"
  "g_tbar_slider->setValue(pos_1024);"
  "obs_frontend_release_tbar();"
)
# No slider recognised before a write or release (agy round 3): after the stale-epoch guards and before the enabled
# check, a throw under way is left to the operator, so it does not keep the T-bar requests busy
require_in_order(
  "a missing slider on the MIDI path"
  "${_exec}"
  "if (epoch <= g_tbar_ui_last_released_epoch) {"
  "if (g_tbar_slider.isNull()) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch); /* slider missing */"
  "return;"
  "if (!mfd_tbar_slider_drivable(g_tbar_slider.data())) {"
)
# obs_frontend_set_tbar_position tells other plugins at once: after any set the slider is looked at again, before a
# release (Codex round 2 on c348cf5, agy round 3)
require_in_order(
  "the release after a set"
  "${_exec}"
  "obs_frontend_set_tbar_position(pos_1024);"
  "if (do_set && (g_tbar_slider.isNull() || !mfd_tbar_slider_drivable(g_tbar_slider.data()))) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch);"
  "return;"
  "obs_frontend_release_tbar();"
)
function_body("static void midi_throw_left_to_operator_on_ui_thread(uint64_t epoch)" _left)
require_in_order(
  "a disabled slider on the MIDI path"
  "${_left}"
  "g_tbar_ui_throw_active = false;"
  "g_tbar_awaiting_transition_stop = false;"
  "g_pending_deferred_tbar.active = false;"
  "g_tbar_ui_last_released_epoch = epoch;"
  "Qt::QueuedConnection"
)
require_in_order(
  "a disabled slider on the MIDI path"
  "${_left}"
  "g_tbar_throw_epoch.load(std::memory_order_acquire) <= epoch"
  "mfd_engine_on_external_tbar_reset(mfd_engine_get());"
)
string(FIND "${_left}" "setValue" _left_writes)
string(FIND "${_left}" "release_tbar" _left_releases)
if(NOT _left_writes EQUAL -1 OR NOT _left_releases EQUAL -1)
  set(
    _faults
    "${_faults}\n  a disabled slider on the MIDI path: the throw left to the operator must not write or release"
  )
endif()

# The T-bar host hands the work the list-start-over and the fence-out hooks, and the slider rule's "enabled" part is
# applied in a job (round 3)
function_body("static const mfd_tbar_host *tbar_host(void)" _host)
require_in_order("the T-bar host" "${_host}" "host_first_watch_no_start," "host_names_forgotten," "host_job_fenced_out,")
function_body("static bool host_slider_find(void *)" _find)
require_in_order(
  "the slider rule in a job"
  "${_find}"
  "mfd_tbar_find_slider(main_win)"
  "return !g_job_slider.isNull() && mfd_tbar_slider_drivable(g_job_slider.data())"
)
function_body("static bool host_slider_still_ok(void *)" _still)
require_in_order(
  "the slider rule in a job"
  "${_still}"
  "mfd_tbar_slider_shape_passes(slider, g_main_win.data())"
  "mfd_tbar_slider_drivable(slider)"
)

function_body("static void connect_record_signals(QSlider *slider)" _conn)
require_in_order(
  "the slider's signals"
  "${_conn}"
  "&QSlider::valueChanged"
  "mfd_tbar_record_on_value_changed(&g_tbar_record, tbar_host(), value)"
  "Qt::DirectConnection"
  "&QSlider::sliderReleased"
  "mfd_tbar_record_on_slider_released(&g_tbar_record, tbar_host())"
  "Qt::DirectConnection"
)

function_body("static void host_watch(void *ctx, const void *source)" _watch)
require_in_order(
  "the transition's signals"
  "${_watch}"
  "signal_handler_connect(sh, \"transition_start\", on_watched_transition_start"
  "signal_handler_connect(sh, \"transition_stop\", on_watched_transition_stop"
  "signal_handler_connect(sh, \"transition_video_stop\", on_watched_transition_stop"
)

function_body("static void first_watch_add(obs_source_t *src)" _first)
require_in_order(
  "the first write's watch"
  "${_first}"
  "signal_handler_connect(sh, \"transition_start\", on_first_watch_start"
  "signal_handler_connect(sh, \"transition_stop\", on_first_watch_stop"
  "signal_handler_connect(sh, \"transition_video_stop\", on_first_watch_stop"
)
function_body("static void host_first_watch_begin(void *ctx)" _first_begin)
require_in_order(
  "the first write's watch"
  "${_first_begin}"
  "first_watch_add(out0);"
  "obs_frontend_get_transitions(&list);"
  "first_watch_add(list.sources.array[i]);"
)

function_body("static void on_tbar_frontend_event(enum obs_frontend_event event, void *unused)" _events)
require_in_order(
  "Studio Mode on or off"
  "${_events}"
  "case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:"
  "mfd_tbar_record_end(&g_tbar_record, tbar_host());"
)
require_in_order(
  "collection change and exit"
  "${_events}"
  "case OBS_FRONTEND_EVENT_EXIT: {"
  "mfd_tbar_record_end(&g_tbar_record, tbar_host());"
  "if (event == OBS_FRONTEND_EVENT_EXIT) {"
  "g_tbar_desk.close();"
)
require_in_order(
  "OBS's transition stopped"
  "${_events}"
  "case OBS_FRONTEND_EVENT_TRANSITION_STOPPED: {"
  "const size_t refs_mark = g_job_refs.mark();"
  "mfd_tbar_record_on_transition_stopped(&g_tbar_record, tbar_host());"
  "g_job_refs.release_since(refs_mark);"
)

function_body("static void tbar_ops_call(const mfd_tbar_request *req, mfd_tbar_answer *answer)" _call)
require_in_order(
  "a job's references"
  "${_call}"
  "const size_t refs_mark = g_job_refs.mark();"
  "mfd_tbar_work(tbar_host(), &g_tbar_record, &request, &a);"
  "g_job_refs.release_since(refs_mark);"
)

function_body("void mfd_tbar_init(void)" _init)
require_in_order("module load" "${_init}" "g_tbar_desk.open(" "mfd_vendor_set_tbar_ops(&g_tbar_ops);")

if(NOT "${_faults}" STREQUAL "")
  message(FATAL_ERROR "T-bar wiring in ${SOURCE}:${_faults}")
endif()
message(STATUS "T-bar wiring: every hook is in place")
