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
#   cmake -DSOURCE=<mfd-tbar.cpp> [-DREMOVE=<text>] [-DSWAP_FROM=<text> -DSWAP_TO=<text>] -P check-tbar-wiring.cmake
# REMOVE takes a text out of the file first; SWAP_FROM/SWAP_TO replaces text (the negative tests).

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE OR NOT EXISTS "${SOURCE}")
  message(FATAL_ERROR "SOURCE is required and must exist")
endif()
file(READ "${SOURCE}" _src)
string(REPLACE "\r\n" "\n" _src "${_src}")
if(DEFINED REMOVE AND NOT "${REMOVE}" STREQUAL "")
  string(REPLACE "${REMOVE}" "" _src "${_src}")
endif()
if(DEFINED SWAP_FROM AND NOT "${SWAP_FROM}" STREQUAL "")
  string(REPLACE "${SWAP_FROM}" "${SWAP_TO}" _src "${_src}")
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

# The MIDI path's decisions (core/tbar-midi.h, tested in test-tbar-midi) are made from what OBS's thread reads, and
# acted on (Codex rounds 1, 2 and 5, agy round 3): stale commands dropped first; no slider, or a disabled one, writes
# nothing and leaves a throw under way to the operator; the slider decided on is the one written to, and after the
# record's end and after the set it must still be that one (alive, still cached, shape, enabled, Studio Mode on) before
# anything more, the release included.
require_in_order(
  "the MIDI path's decision"
  "${_exec}"
  "QSlider *now = mfd_tbar_slider_refresh(g_tbar_slider.data(), tbar_main_window(), true);"
  "now = connect_record_signals(now);"
  "store_slider_found(now != nullptr);"
  "before.last_released_epoch = g_tbar_ui_last_released_epoch;"
  "before.throw_active = g_tbar_ui_throw_active;"
  "before.slider_present = !g_tbar_slider.isNull();"
  "before.slider_drivable = before.slider_present && mfd_tbar_slider_drivable(g_tbar_slider.data());"
  "mfd_tbar_midi_decide_before(&before, &decision);"
  "if (decision.hand_off) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch);"
  "if (decision.step != MFD_TBAR_MIDI_GO) {"
  "return;"
  "const QPointer<QSlider> written = g_tbar_slider;"
  "mfd_tbar_record_on_midi_write(&g_tbar_record, tbar_host());"
  "if (!slider_still_ours()) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch);"
  "return;"
  "g_tbar_ui_throw_active = true;"
  "g_tbar_ui_throw_epoch = epoch;"
  "QSlider *slider = written.data();"
  "slider->setValue(pos_1024);"
  "obs_frontend_set_tbar_position(pos_1024);"
  "if (do_set && !slider_still_ours()) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch);"
  "return;"
  "mfd_tbar_midi_mark_released(&st, epoch);"
  "obs_frontend_release_tbar();"
)
require_in_order(
  "the slider after the set"
  "${_exec}"
  "const auto slider_still_ours = [&written]() {"
  "obs_source_t *out0_now = obs_get_output_source(0);"
  "after.output0 = out0_now != nullptr;"
  "obs_source_release(out0_now);"
  "after.slider_alive = !written.isNull();"
  "after.same_slider = after.slider_alive && written.data() == g_tbar_slider.data();"
  "mfd_tbar_slider_shape_passes(written.data(), tbar_main_window());"
  "after.drivable = after.slider_alive && mfd_tbar_slider_drivable(written.data());"
  "after.studio_mode = obs_frontend_preview_program_mode_active();"
  "if (mfd_tbar_midi_may_go_on(&after)) {"
)
function_body("static void midi_throw_left_to_operator_on_ui_thread(uint64_t epoch)" _left)
require_in_order(
  "a disabled slider on the MIDI path"
  "${_left}"
  "mfd_tbar_midi_leave_to_operator(&st, epoch);"
  "set_midi_ui_state(st);"
  "Qt::QueuedConnection"
)
require_in_order(
  "a disabled slider on the MIDI path"
  "${_left}"
  "mfd_tbar_midi_engine_reset_applies("
  "g_tbar_throw_epoch.load(std::memory_order_acquire)"
  "mfd_engine_on_external_tbar_reset(mfd_engine_get());"
)
# the throw state passes through core/tbar-midi.h (tested in test-tbar-midi)
function_body("static void set_midi_ui_state(const struct mfd_tbar_midi_ui_state &st)" _set_state)
require_in_order(
  "the MIDI throw state"
  "${_set_state}"
  "g_tbar_ui_throw_active = st.throw_active;"
  "g_tbar_awaiting_transition_stop = st.awaiting_stop;"
  "g_pending_deferred_tbar.active = st.parked;"
  "g_tbar_ui_last_released_epoch = st.last_released_epoch;"
)
string(FIND "${_left}" "setValue" _left_writes)
string(FIND "${_left}" "release_tbar" _left_releases)
if(NOT _left_writes EQUAL -1 OR NOT _left_releases EQUAL -1)
  set(
    _faults
    "${_faults}\n  a disabled slider on the MIDI path: the throw left to the operator must not write or release"
  )
endif()

# The walk runs for every MIDI command, with nothing that can skip it (Codex round 7)
string(FIND "${_exec}" "mfd_tbar_slider_refresh(g_tbar_slider.data(), tbar_main_window(), true)" _scan_at)
string(FIND "${_exec}" "mfd_tbar_midi_decide_before(&before, &decision);" _decide_at)
string(SUBSTRING "${_exec}" 0 ${_scan_at} _before_scan)
if(_scan_at EQUAL -1 OR _decide_at LESS _scan_at OR _before_scan MATCHES "mfd_tbar_slider_refresh")
  set(_faults "${_faults}\n  the MIDI path's decision: the walk must come once, before the decision, for every command")
endif()
# A refused MIDI command asks OBS's thread to look for the slider again (Codex round 7)
string(FIND "${_src}" "\nbool mfd_tbar_driver_apply(" _drv_at)
set(_drv "")
if(NOT _drv_at EQUAL -1)
  string(SUBSTRING "${_src}" ${_drv_at} -1 _drv_rest)
  string(FIND "${_drv_rest}" "\n}\n" _drv_end)
  string(SUBSTRING "${_drv_rest}" 0 ${_drv_end} _drv)
endif()
require_in_order(
  "the look again"
  "${_drv}"
  "if (act.report_missing_slider_error) {"
  "request_slider_reresolve(epoch);"
  "post_refusal_hand_off(epoch);"
)
string(FIND "${_drv}" "g_main_win" _drv_main_win)
if(NOT _drv_main_win EQUAL -1)
  set(_faults "${_faults}\n  mfd_tbar_driver_apply reads g_main_win off OBS's thread")
endif()
function_body("bool mfd_tbar_is_studio_mode_active(void)" _studio)
if("${_studio}" STREQUAL "")
  set(_faults "${_faults}\n  mfd_tbar_is_studio_mode_active is missing")
else()
  string(FIND "${_studio}" "g_main_win" _studio_main_win)
  if(NOT _studio_main_win EQUAL -1)
    set(_faults "${_faults}\n  mfd_tbar_is_studio_mode_active reads g_main_win off OBS's thread")
  endif()
endif()
# A refusal lets the refused throw go on OBS's thread, once per epoch, whether or not the slider is back (agy round 9)
function_body("static void post_refusal_hand_off(uint64_t epoch)" _refused)
require_in_order(
  "the refused throw"
  "${_refused}"
  "g_refused_hand_off_epoch.exchange(epoch, std::memory_order_acq_rel) == epoch"
  "if (!g_tbar_receiver) {"
  "mfd_tbar_midi_refused_throw_left("
  "g_pending_deferred_tbar.epoch == epoch,"
  "g_tbar_ui_throw_epoch, epoch)) {"
  "midi_throw_left_to_operator_on_ui_thread(epoch);"
  "Qt::QueuedConnection"
)
# The record's watch is taken out before it is released (agy round 9)
function_body("static void host_unwatch(void *)" _unwatch)
require_in_order(
  "the record's watch"
  "${_unwatch}"
  "obs_source_t *src = g_watch_source;"
  "g_watch_source = nullptr;"
  "obs_source_release(src);"
)
function_body("static void request_slider_reresolve(uint64_t refused_epoch)" _rr)
require_in_order(
  "the look again"
  "${_rr}"
  "QCoreApplication *app = QCoreApplication::instance();"
  "mfd_tbar_midi_reresolve_due("
  "g_reresolve_state.compare_exchange_strong(seen, mfd_tbar_midi_reresolve_pack(now, true),"
  "if (!g_tbar_receiver) {"
  "refresh_studio_mode_state_on_ui_thread();"
  "mfd_tbar_midi_refusal_hands_off("
  "midi_throw_left_to_operator_on_ui_thread(refused_epoch);"
  "Qt::QueuedConnection"
)
# Another slider for the record's signals ends a throw open on the old one (agy round 7)
function_body("static QSlider *connect_record_signals(QSlider *slider)" _conn2)
require_in_order(
  "the record's slider"
  "${_conn2}"
  "if (slider && g_record_slider.data() == slider) {"
  "QObject::disconnect(g_record_value_conn);"
  "QObject::disconnect(g_record_release_conn);"
  "g_record_slider.clear();"
  "const uint64_t seq = ++g_record_connect_seq;"
  "slider = mfd_tbar_slider_survives(slider, []() { mfd_tbar_record_end(&g_tbar_record, tbar_host()); });"
  "if (seq != g_record_connect_seq) {"
  "QSlider *inner = g_record_slider.data();"
  "!mfd_tbar_slider_passes(inner, tbar_main_window())"
  "return inner;"
  "if (!slider || !g_tbar_receiver) {"
  "return nullptr;"
  "!mfd_tbar_slider_passes(slider, tbar_main_window())"
  "return nullptr;"
  "g_record_slider = slider;"
)
# While no slider is recognised in Studio Mode, the engine's tick keeps asking for a look (Sonnet round 9)
function_body("static bool mfd_tbar_deferred(bool run)" _deferred)
require_in_order(
  "the look while missing"
  "${_deferred}"
  "slider_relook_wanted();"
  "if (slider_relook_wanted()) {"
  "request_slider_reresolve(g_tbar_throw_epoch.load(std::memory_order_acquire));"
)
function_body("static bool slider_relook_wanted(void)" _relook)
require_in_order(
  "the look while missing"
  "${_relook}"
  "mfd_tbar_midi_relook_wanted("
  "g_studio_mode_active.load(std::memory_order_relaxed)"
  "g_slider_tbar_found.load(std::memory_order_relaxed)"
  "g_reresolve_state.load(std::memory_order_acquire)"
)
require_in_order(
  "the look while missing"
  "${_rr}"
  "!g_reresolve_state.compare_exchange_strong(seen, mfd_tbar_midi_reresolve_pack(now, true),"
)
# The slider found again clears the engine's T-bar error, so the strip is writable again (agy round 8)
function_body("static void store_slider_found(bool found)" _found)
require_in_order(
  "the slider found again"
  "${_found}"
  "g_slider_tbar_found.exchange(found, std::memory_order_relaxed);"
  "if (found && !was && app) {"
  "mfd_engine_clear_tbar_error(mfd_engine_get());"
  "Qt::QueuedConnection"
)

# The T-bar host hands the work the list-start-over and the fence-out hooks, and the slider rule's "enabled" part is
# applied in a job (round 3)
function_body("static const mfd_tbar_host *tbar_host(void)" _host)
require_in_order(
  "the T-bar host"
  "${_host}"
  "host_first_watch_no_start,"
  "host_names_forgotten,"
  "host_job_fenced_out,"
  "host_slider_generation,"
)
function_body("static bool host_slider_find(void *)" _find)
require_in_order(
  "the slider rule in a job"
  "${_find}"
  "mfd_tbar_find_slider(main_win)"
  "found = connect_record_signals(found);"
  "mfd_tbar_slider_shape_passes(g_job_slider.data(), main_win)"
  "mfd_tbar_slider_drivable(g_job_slider.data());"
)
function_body("static bool host_slider_still_ok(void *)" _still)
require_in_order(
  "the slider rule in a job"
  "${_still}"
  "mfd_tbar_slider_shape_passes(slider, g_main_win.data())"
  "mfd_tbar_slider_drivable(slider)"
)

function_body("static QSlider *connect_record_signals(QSlider *slider)" _conn)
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
require_in_order(
  "the T-bar's exit guard"
  "${_drv}"
  "QCoreApplication *app = QCoreApplication::instance();"
  "if (!app || g_tbar_after_exit.load(std::memory_order_acquire)) {"
  "if (QThread::currentThread() == app->thread()) {"
  "if (!g_tbar_receiver || g_tbar_after_exit.load(std::memory_order_acquire)) {"
  "Qt::QueuedConnection"
)
require_in_order(
  "the T-bar's exit guard"
  "${_events}"
  "if (event == OBS_FRONTEND_EVENT_EXIT) {"
  "g_tbar_after_exit.store(true, std::memory_order_release);"
  "g_tbar_desk.close();"
)
require_in_order(
  "the T-bar's exit guard"
  "${_refused}"
  "if (g_tbar_after_exit.load(std::memory_order_acquire)) {"
  "QMetaObject::invokeMethod("
  "if (!g_tbar_receiver) {"
  "if (g_tbar_after_exit.load(std::memory_order_acquire)) {"
)
require_in_order(
  "the T-bar's exit guard"
  "${_rr}"
  "if (g_tbar_after_exit.load(std::memory_order_acquire)) {"
  "QMetaObject::invokeMethod("
  "if (!g_tbar_receiver) {"
  "if (g_tbar_after_exit.load(std::memory_order_acquire)) {"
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
