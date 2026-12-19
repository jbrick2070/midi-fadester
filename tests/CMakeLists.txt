# Midi Fadester CTest suite
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later

# H-04: the test programs can be built with AddressSanitizer (Clang and GCC). They run the engine, the parsers and the
# listener against stand-ins for OBS; under the sanitizer a use after free or an overrun in them fails the test instead
# of passing by luck. Only the tests are instrumented, never the plugin. macOS CI runs them this way in a job of its
# own, which fails the workflow like any other test (.github/workflows/build-project.yaml, macos-asan).
option(MIDI_FADESTER_SANITIZE "Build the test programs with AddressSanitizer" OFF)
if(MIDI_FADESTER_SANITIZE AND NOT MSVC)
  add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address)
endif()

if(OS_MACOS)
  # Test executables live outside OBS.app and need the development frameworks and dylibs.
  set(CMAKE_SKIP_RPATH FALSE)
  set(CMAKE_XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "")
  set(CMAKE_BUILD_RPATH "${CMAKE_SOURCE_DIR}/.deps/Frameworks;${CMAKE_SOURCE_DIR}/.deps/lib")
  foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
    list(APPEND CMAKE_BUILD_RPATH "${_prefix}/lib")
  endforeach()
endif()

set(_test_dll_dirs "")
foreach(_config IN ITEMS RELEASE RELWITHDEBINFO DEBUG NOCONFIG)
  get_target_property(_libobs_location OBS::libobs IMPORTED_LOCATION_${_config})
  if(_libobs_location)
    cmake_path(GET _libobs_location PARENT_PATH _libobs_dir)
    list(APPEND _test_dll_dirs "${_libobs_dir}")
    break()
  endif()
endforeach()

set(_qt_plugins_dir "")
foreach(_config IN ITEMS RELEASE RELWITHDEBINFO DEBUG NOCONFIG)
  get_target_property(_qtcore_location Qt6::Core IMPORTED_LOCATION_${_config})
  if(_qtcore_location)
    cmake_path(GET _qtcore_location PARENT_PATH _qt_bin_dir)
    list(APPEND _test_dll_dirs "${_qt_bin_dir}")
    cmake_path(GET _qt_bin_dir PARENT_PATH _qt_root_dir)
    if(EXISTS "${_qt_root_dir}/plugins/platforms/qwindows.dll")
      set(_qt_plugins_dir "${_qt_root_dir}/plugins")
    endif()
    break()
  endif()
endforeach()

foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
  if(EXISTS "${_prefix}/share/obs-deps/VERSION" AND EXISTS "${_prefix}/bin")
    list(APPEND _test_dll_dirs "${_prefix}/bin")
  endif()
  if(NOT _qt_plugins_dir AND EXISTS "${_prefix}/plugins/platforms/qwindows.dll")
    set(_qt_plugins_dir "${_prefix}/plugins")
  endif()
endforeach()
list(REMOVE_DUPLICATES _test_dll_dirs)

set(_test_environment "")
foreach(_dir IN LISTS _test_dll_dirs)
  cmake_path(NATIVE_PATH _dir _native_dir)
  list(APPEND _test_environment "PATH=path_list_prepend:${_native_dir}")
endforeach()

set(_ui_test_environment ${_test_environment})
if(OS_MACOS)
  foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
    if(EXISTS "${_prefix}/plugins/platforms/libqcocoa.dylib")
      set(_qt_plugins_dir "${_prefix}/plugins")
      break()
    endif()
  endforeach()
endif()
if(_qt_plugins_dir)
  cmake_path(NATIVE_PATH _qt_plugins_dir _native_qt_plugins)
  list(APPEND _ui_test_environment "QT_PLUGIN_PATH=set:${_native_qt_plugins}")
  message(STATUS "midi-fadester tests: Qt6 plugins dir: ${_qt_plugins_dir}")
endif()
message(STATUS "midi-fadester tests: DLL search dirs: ${_test_dll_dirs}")

function(midi_fadester_add_test name)
  add_executable(${name} ${ARGN})
  target_include_directories(${name} PRIVATE "${CMAKE_SOURCE_DIR}/src")
  target_link_libraries(${name} PRIVATE OBS::libobs)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION "${_test_environment}")
endfunction()

set(_core "${CMAKE_SOURCE_DIR}/src/core")
midi_fadester_add_test(test-mfd-text test-mfd-text.c "${_core}/mfd-text.c" "${_core}/slot-messages.c")
midi_fadester_add_test(test-midi-queue test-midi-queue.c "${_core}/midi-queue.c")
midi_fadester_add_test(test-midi-parser test-midi-parser.c "${_core}/midi-parser.c" "${_core}/mfd-text.c")
midi_fadester_add_test(test-smoother test-smoother.c "${_core}/smoother.c")
midi_fadester_add_test(test-takeover test-takeover.c "${_core}/takeover.c")
midi_fadester_add_test(test-mixer-math test-mixer-math.c "${_core}/mixer-math.c")
midi_fadester_add_test(test-apc40-profile test-apc40-profile.c "${_core}/apc40-profile.c" "${_core}/mfd-text.c")
midi_fadester_add_test(test-tbar-logic test-tbar-logic.c "${_core}/tbar-logic.c")
midi_fadester_add_test(test-vj-pads test-vj-pads.c "${_core}/vj-pads.c")
midi_fadester_add_test(test-presence test-presence.c "${_core}/presence.c" "${_core}/help-url.c")
midi_fadester_add_test(test-call-gate test-call-gate.c "${CMAKE_SOURCE_DIR}/src/obs/mfd-call-gate.c")
# The update check's pure parts and loopback fetch test (R-ID-5)
midi_fadester_add_test(test-version test-version.c "${_core}/version.c")
midi_fadester_add_test(
  test-update-check
  test-update-check.c
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-update-check.c"
  "${_core}/version.c"
)
target_compile_definitions(
  test-update-check
  PRIVATE "MFD_TEST_STORE_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/update-check-store\""
)
midi_fadester_add_test(test-fetch test-fetch.c "${_update_fetch_backend}")
target_link_libraries(test-fetch PRIVATE ${_update_fetch_libraries})
if(OS_WINDOWS)
  target_link_libraries(test-fetch PRIVATE ws2_32)
endif()
midi_fadester_add_test(
  test-updater
  test-updater.c
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-updater.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-update-check.c"
  "${_core}/version.c"
  "${_update_fetch_backend}"
)
target_compile_definitions(
  test-updater
  PRIVATE MFD_ENGINE_TEST_HOOKS "MFD_TEST_STORE_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/updater-store\""
)
target_link_libraries(test-updater PRIVATE plugin-support ${_update_fetch_libraries})
# OBS's T-bar for Fadester's apps (T-bar design v7): the parameters and the fence, the work on OBS's thread against a
# stand-in, the door and its jobs, and the slider rule against Qt widgets of the test's own
midi_fadester_add_test(test-tbar-client test-tbar-client.c "${_core}/tbar-client.c")
midi_fadester_add_test(test-tbar-work test-tbar-work.c "${_core}/tbar-work.c" "${_core}/tbar-client.c")
# the same work with a list of used names of 128 (a full list reached through remember_name, then a reset)
midi_fadester_add_test(test-tbar-work-small-list test-tbar-work.c "${_core}/tbar-work.c" "${_core}/tbar-client.c")
target_compile_definitions(test-tbar-work-small-list PRIVATE MFD_TBAR_USED_MAX=128u MFD_TEST_SMALL_LIST)
# the MIDI T-bar path's decisions on OBS's thread (obs/mfd-tbar.cpp): stale, no slider, disabled, the slider after the set
midi_fadester_add_test(test-tbar-midi test-tbar-midi.c "${_core}/tbar-midi.c")
midi_fadester_add_test(
  test-tbar-jobs
  test-tbar-jobs.cpp
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-tbar-jobs.cpp"
  "${_core}/tbar-work.c"
  "${_core}/tbar-client.c"
)
target_compile_definitions(test-tbar-jobs PRIVATE MFD_ENGINE_TEST_HOOKS)
add_executable(test-tbar-slider test-tbar-slider.cpp "${CMAKE_SOURCE_DIR}/src/obs/mfd-tbar-slider.cpp")
set_target_properties(test-tbar-slider PROPERTIES AUTOMOC ON)
target_include_directories(test-tbar-slider PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(test-tbar-slider PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
add_test(NAME test-tbar-slider COMMAND test-tbar-slider)
set_tests_properties(test-tbar-slider PROPERTIES ENVIRONMENT_MODIFICATION "${_ui_test_environment}")
midi_fadester_add_test(test-desk-hotkeys test-desk-hotkeys.c "${_core}/desk-hotkeys.c" "${_core}/mfd-text.c")
target_compile_definitions(test-desk-hotkeys PRIVATE "MFD_TEST_LOCALE_DIR=\"${CMAKE_SOURCE_DIR}/data/locale\"")
# Fadester Help from the filters: the suite's shared language vectors, the topic URL, the opener hook and the fade
# filter's Help button (headless libobs)
add_executable(
  test-help-url
  test-help-url.c
  "${_core}/help-url.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-help-open.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-layer-filter.c"
  "${_core}/mfd-text.c"
)
target_include_directories(test-help-url PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(
  test-help-url
  PRIVATE "MFD_HELP_VECTORS_FILE=\"${CMAKE_SOURCE_DIR}/tests/vectors/help-lang.tsv\""
)
target_link_libraries(test-help-url PRIVATE OBS::libobs plugin-support)
add_test(NAME test-help-url COMMAND test-help-url)
set_tests_properties(test-help-url PROPERTIES ENVIRONMENT_MODIFICATION "${_test_environment}")
# the vector file is the suite's shared copy (its SHA-256), and a changed copy is caught
add_test(
  NAME check-help-vectors
  COMMAND
    "${CMAKE_COMMAND}" "-DVECTORS_FILE=${CMAKE_SOURCE_DIR}/tests/vectors/help-lang.tsv" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-help-vectors.cmake"
)
# a changed copy fails with a non-zero exit and the mismatch itself reported (expect-failure.cmake)
add_test(
  NAME check-help-vectors-catches-a-change
  COMMAND
    "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-help-vectors.cmake"
    "-DSCRIPT_ARGS=-DVECTORS_FILE=${CMAKE_SOURCE_DIR}/tests/vectors/help-lang.tsv|||-DEXPECTED_SHA256=0000000000000000000000000000000000000000000000000000000000000000"
    "-DEXPECT=help-lang.tsv has SHA-256 2cc378cd|||the suite's copies have 0000" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
)

target_compile_definitions(
  test-tbar-logic
  PRIVATE "MFD_TBAR_VECTORS_FILE=\"${CMAKE_SOURCE_DIR}/tests/vectors/tbar-safety.json\""
)
midi_fadester_add_test(test-filter-mod test-filter-mod.c "${_core}/filter-math.c" "${_core}/mfd-text.c")
midi_fadester_add_test(
  test-ui-sentences
  test-ui-sentences.c
  "${_core}/ui-sentences.c"
  "${_core}/slot-messages.c"
  "${_core}/mfd-text.c"
  "${_core}/apc40-profile.c"
  "${_core}/takeover.c"
  "${_core}/filter-math.c"
  "${_core}/midi-parser.c"
)
target_compile_definitions(
  test-ui-sentences
  PRIVATE "MFD_TEST_LOCALE_FILE=\"${CMAKE_SOURCE_DIR}/data/locale/en-US.ini\""
)

add_executable(
  test-vendor-api
  test-vendor-api.c
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-vendor-api.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-engine.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-blackout.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-layer-filter.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-help-open.c"
  "${_midi_backend}"
  "${_core}/midi-queue.c"
  "${_core}/midi-parser.c"
  "${_core}/smoother.c"
  "${_core}/takeover.c"
  "${_core}/mixer-math.c"
  "${_core}/apc40-profile.c"
  "${_core}/tbar-logic.c"
  "${_core}/vj-pads.c"
  "${_core}/apc40-palette.c"
  "${_core}/filter-math.c"
  "${_core}/ui-sentences.c"
  "${_core}/slot-messages.c"
  "${_core}/mfd-text.c"
  "${_core}/presence.c"
  "${_core}/help-url.c"
  "${_core}/tbar-client.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-call-gate.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-module-pin.c"
)
target_include_directories(test-vendor-api PRIVATE "${CMAKE_SOURCE_DIR}/src")
# the engine's *_for_test hooks exist only in the test programs, never in the plugin
target_compile_definitions(test-vendor-api PRIVATE MFD_ENGINE_TEST_HOOKS)
target_compile_definitions(test-vendor-api PRIVATE "MFD_TEST_LOCALE_FILE=\"${CMAKE_SOURCE_DIR}/data/locale/en-US.ini\"")
target_compile_definitions(
  test-vendor-api
  PRIVATE "MFD_TBAR_VECTORS_FILE=\"${CMAKE_SOURCE_DIR}/tests/vectors/tbar-safety.json\""
)
target_link_libraries(test-vendor-api PRIVATE OBS::libobs OBS::obs-frontend-api plugin-support ${_midi_libraries})
add_test(NAME test-vendor-api COMMAND test-vendor-api)
set_tests_properties(test-vendor-api PROPERTIES ENVIRONMENT_MODIFICATION "${_test_environment}")

add_executable(
  test-ui-dialog
  test-ui-dialog.cpp
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-text-qt.hpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-text-qt.cpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-svg-canvas.hpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-controller-svg.hpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-controller-svg.cpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-setup-sheet.hpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-setup-sheet.cpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-settings-dialog.hpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-settings-dialog.cpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-desk-dock.hpp"
  "${CMAKE_SOURCE_DIR}/src/ui/mfd-desk-dock.cpp"
  "${CMAKE_SOURCE_DIR}/src/vs/vs-conflict.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-vendor-api.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-engine.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-blackout.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-layer-filter.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-help-open.c"
  "${_midi_backend}"
  "${_core}/midi-queue.c"
  "${_core}/midi-parser.c"
  "${_core}/smoother.c"
  "${_core}/takeover.c"
  "${_core}/mixer-math.c"
  "${_core}/apc40-profile.c"
  "${_core}/tbar-logic.c"
  "${_core}/vj-pads.c"
  "${_core}/apc40-palette.c"
  "${_core}/filter-math.c"
  "${_core}/ui-sentences.c"
  "${_core}/slot-messages.c"
  "${_core}/mfd-text.c"
  "${_core}/presence.c"
  "${_core}/help-url.c"
  "${_core}/tbar-client.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-call-gate.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-module-pin.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-hotkeys.cpp"
  "${_core}/desk-hotkeys.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-updater.c"
  "${CMAKE_SOURCE_DIR}/src/obs/mfd-update-check.c"
  "${_core}/version.c"
  "${_update_fetch_backend}"
)
set_target_properties(test-ui-dialog PROPERTIES AUTOMOC ON)
target_compile_definitions(
  test-ui-dialog
  PRIVATE QT_NO_KEYWORDS "MFD_TEST_LOCALE_FILE=\"${CMAKE_SOURCE_DIR}/data/locale/en-US.ini\""
)
# the dock's and the engine's *_for_test hooks (the "?" button's locale and browser), never in the plugin
target_compile_definitions(
  test-ui-dialog
  PRIVATE MFD_ENGINE_TEST_HOOKS "MFD_TEST_STORE_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/ui-updater-store\""
)
target_include_directories(test-ui-dialog PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(
  test-ui-dialog
  PRIVATE
    OBS::libobs
    OBS::obs-frontend-api
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Svg
    plugin-support
    ${_midi_libraries}
    ${_update_fetch_libraries}
)
add_test(NAME test-ui-dialog COMMAND test-ui-dialog)
set_tests_properties(test-ui-dialog PROPERTIES ENVIRONMENT_MODIFICATION "${_ui_test_environment}")

add_executable(midi-send midi-send.c)
if(OS_WINDOWS)
  target_link_libraries(midi-send PRIVATE winmm)
endif()
add_test(NAME test-midi-send COMMAND midi-send --self-test)
set_tests_properties(test-midi-send PROPERTIES ENVIRONMENT_MODIFICATION "${_test_environment}")

# The T-bar requests' wiring in obs/mfd-tbar.cpp (the hooks that feed core/tbar-work.c from OBS), and each hook taken
# away is caught
add_test(
  NAME check-tbar-wiring
  COMMAND
    "${CMAKE_COMMAND}" "-DSOURCE=${CMAKE_SOURCE_DIR}/src/obs/mfd-tbar.cpp" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-tbar-wiring.cmake"
)
foreach(
  _case
  IN
  ITEMS
    "midi|mfd_tbar_record_on_midi_write(&g_tbar_record, tbar_host())|the MIDI path"
    "value|mfd_tbar_record_on_value_changed(&g_tbar_record, tbar_host(), value)|the slider's signals"
    "start|on_watched_transition_start, nullptr)|the transition's signals"
    "first|obs_frontend_get_transitions(&list)|the first write's watch"
    "stopped|mfd_tbar_record_on_transition_stopped(&g_tbar_record, tbar_host())|OBS's transition stopped"
    "exit|g_tbar_desk.close()|collection change and exit"
    "ops|mfd_vendor_set_tbar_ops(&g_tbar_ops)|module load"
    "disabled|midi_throw_left_to_operator_on_ui_thread(epoch)|the MIDI path's decision"
    "hand-off|if (decision.hand_off) {|the MIDI path's decision"
    "drivable-before|before.slider_drivable = before.slider_present && mfd_tbar_slider_drivable|the MIDI path's decision"
    "set-release|if (do_set && !slider_still_ours()) {|the MIDI path's decision"
    "same-slider|written.data() == g_tbar_slider.data()|the slider after the set"
    "studio-after|after.studio_mode = obs_frontend_preview_program_mode_active()|the slider after the set"
    "reset-guard|mfd_tbar_midi_engine_reset_applies(|a disabled slider on the MIDI path"
    "midi-scan|mfd_tbar_slider_refresh(g_tbar_slider.data(), tbar_main_window(), true)|the MIDI path's decision"
    "look-again|request_slider_reresolve(epoch)|the look again"
    "refusal-hand-off|mfd_tbar_midi_refusal_hands_off(|the look again"
    "survives|mfd_tbar_slider_survives(slider|the record's slider"
    "found-again|mfd_engine_clear_tbar_error(mfd_engine_get())|the slider found again"
    "relook|request_slider_reresolve(g_tbar_throw_epoch.load(std::memory_order_acquire))|the look while missing"
    "refused-hand-off|post_refusal_hand_off(epoch)|the look again"
    "refused-left|mfd_tbar_midi_refused_throw_left(|the refused throw"
    "connect-seq|if (seq != g_record_connect_seq) {|the record's slider"
    "connect-revalidate|!mfd_tbar_slider_passes(slider, tbar_main_window())|the record's slider"
    "unwatch-local|obs_source_t *src = g_watch_source|the record's watch"
    "out0-release-first|obs_source_release(out0_now)|the slider after the set"
    "ui-throw-epoch|g_tbar_ui_throw_epoch = epoch|the MIDI path's decision"
    "inner-revalidate|!mfd_tbar_slider_passes(inner, tbar_main_window())|the record's slider"
    "relook-claim|!g_reresolve_state.compare_exchange_strong(seen, mfd_tbar_midi_reresolve_pack(now, true),|the look while missing"
    "record-slider|mfd_tbar_record_end(&g_tbar_record, tbar_host())|the record's slider"
    "output0-after|after.output0 = out0_now != nullptr|the slider after the set"
    "released|mfd_tbar_midi_mark_released(&st, epoch)|the MIDI path's decision"
    "leave-state|mfd_tbar_midi_leave_to_operator(&st, epoch)|a disabled slider on the MIDI path"
    "host-generation|host_slider_generation,|the T-bar host"
    "host-names|host_names_forgotten,|the T-bar host"
    "host-fenced|host_job_fenced_out,|the T-bar host"
    "find-drivable|mfd_tbar_slider_drivable(g_job_slider.data())|the slider rule in a job"
    "find-shape|mfd_tbar_slider_shape_passes(g_job_slider.data(), main_win)|the slider rule in a job"
    "still-drivable|mfd_tbar_slider_drivable(slider)|the slider rule in a job"
    "after-exit|g_tbar_after_exit.store(true, std::memory_order_release)|the T-bar's exit guard"
)
  string(REPLACE "|" ";" _parts "${_case}")
  list(GET _parts 0 _name)
  list(GET _parts 1 _remove)
  list(GET _parts 2 _expected)
  add_test(
    NAME check-tbar-wiring-catches-${_name}
    COMMAND
      "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-tbar-wiring.cmake"
      "-DSCRIPT_ARGS=-DSOURCE=${CMAKE_SOURCE_DIR}/src/obs/mfd-tbar.cpp|||-DREMOVE=${_remove}" "-DEXPECT=${_expected}" -P
      "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
  )
endforeach()
add_test(
  NAME check-tbar-wiring-catches-main-win-on-tick
  COMMAND
    "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-tbar-wiring.cmake"
    "-DSCRIPT_ARGS=-DSOURCE=${CMAKE_SOURCE_DIR}/src/obs/mfd-tbar.cpp|||-DSWAP_FROM=QThread::currentThread() == app->thread()|||-DSWAP_TO=QThread::currentThread() == g_main_win.data()->thread()"
    "-DEXPECT=reads g_main_win off OBS's thread" -P "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
)

add_test(
  NAME check-thread-rules
  COMMAND
    "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-thread-rules.cmake"
)
foreach(
  _case
  IN
  ITEMS
    "led-send|vj_send_leds_unlocked(eng,|the LED send after the unlock"
    "out-lock|pthread_mutex_lock(&g_midi_out_mutex)|the MIDI Out lock"
    "tap-live|tap_live_remove_locked(tap)|the audio tap's live list"
    "blackout-wake|if (mfd_blackout_tick(seconds)) {|the Blackout release wake"
    "tap-ready|tap->analysis_ready = true|the audio tap's ready guard"
)
  string(REPLACE "|" ";" _parts "${_case}")
  list(GET _parts 0 _name)
  list(GET _parts 1 _remove)
  list(GET _parts 2 _expected)
  add_test(
    NAME check-thread-rules-catches-${_name}
    COMMAND
      "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-thread-rules.cmake"
      "-DSCRIPT_ARGS=-DSOURCE_DIR=${CMAKE_SOURCE_DIR}|||-DREMOVE=${_remove}" "-DEXPECT=${_expected}" -P
      "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
  )
endforeach()

add_test(
  NAME check-update-wiring
  COMMAND
    "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-update-wiring.cmake"
)

# Every source file of the plugin, by pattern, so that a new file is covered without anyone adding it here (H-11): the
# hand-kept list had left out mfd-tbar.cpp, the one file that used a timer, and nearly all of src/vs. The live
# self-test harness inside "#ifdef MFD_ENABLE_SELF_TEST" is the test's only exception, and it skips just that text.
file(
  GLOB_RECURSE _production_guard_files
  CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/src/*.c"
  "${CMAKE_SOURCE_DIR}/src/*.h"
  "${CMAKE_SOURCE_DIR}/src/*.cpp"
  "${CMAKE_SOURCE_DIR}/src/*.hpp"
)

add_executable(test-shader-syntax test-shader-syntax.c)
add_test(
  NAME test-shader-syntax
  COMMAND test-shader-syntax "${CMAKE_SOURCE_DIR}/data/effects/mfd_layer_mixer.effect" ${_production_guard_files}
)
set_tests_properties(test-shader-syntax PROPERTIES ENVIRONMENT_MODIFICATION "${_test_environment}")

# The guard's one exception, the self-test block, is blanked exactly: a timer inside it passes, a timer outside it fails,
# and the directive's words in a comment open no block.
add_test(
  NAME test-shader-syntax-guard-inside
  COMMAND
    test-shader-syntax "${CMAKE_SOURCE_DIR}/data/effects/mfd_layer_mixer.effect"
    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/guard-timer-inside.c"
)
foreach(_fixture IN ITEMS guard-timer-outside guard-comment-trap)
  add_test(
    NAME test-shader-syntax-${_fixture}
    COMMAND
      test-shader-syntax "${CMAKE_SOURCE_DIR}/data/effects/mfd_layer_mixer.effect"
      "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${_fixture}.c"
  )
  set_tests_properties(
    test-shader-syntax-${_fixture}
    PROPERTIES PASS_REGULAR_EXPRESSION "forbidden token 'QTimer' found in .*${_fixture}\\.c"
  )
endforeach()
add_test(
  NAME test-shader-syntax-guard-sleep-outside
  COMMAND
    test-shader-syntax "${CMAKE_SOURCE_DIR}/data/effects/mfd_layer_mixer.effect"
    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/guard-sleep-outside.c"
)
set_tests_properties(
  test-shader-syntax-guard-sleep-outside
  PROPERTIES PASS_REGULAR_EXPRESSION "forbidden token 'os_sleep_ms\\(' found in .*guard-sleep-outside\\.c"
)

add_test(
  NAME check-locale-keys
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-locale-keys.cmake"
)
add_test(
  NAME check-locale-keys-fails-on-missing-key
  COMMAND
    "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
    "-DEXTRA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/locale-missing-key.c" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-locale-keys.cmake"
)
set_tests_properties(
  check-locale-keys-fails-on-missing-key
  PROPERTIES PASS_REGULAR_EXPRESSION "LocaleKeyThatIsNotInTheLocaleFile \\(.*locale-missing-key\\.c\\)"
)
# the key check reads calls wrapped over lines; it fails on English that differs from en-US.ini and on a key built at
# run time
foreach(
  _case
  IN
  ITEMS
    "reads-multi-line-calls|locale-multi-line.c|locale keys: every key used"
    "fails-on-changed-english|locale-changed-english.c|English in the code differs.*PluginDisplayName.*locale-changed-english\\.c"
    "fails-on-changed-wrapped-english|locale-multi-line-changed.c|English in the code differs.*PluginDisplayName.*locale-multi-line-changed\\.c"
    "fails-on-runtime-key|locale-runtime-key.c|built at run time.*key_from_somewhere"
)
  string(REPLACE "|" ";" _parts "${_case}")
  list(GET _parts 0 _name)
  list(GET _parts 1 _fixture)
  list(GET _parts 2 _expected)
  add_test(
    NAME check-locale-keys-${_name}
    COMMAND
      "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
      "-DEXTRA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${_fixture}" -P
      "${CMAKE_CURRENT_SOURCE_DIR}/check-locale-keys.cmake"
  )
  set_tests_properties(check-locale-keys-${_name} PROPERTIES PASS_REGULAR_EXPRESSION "${_expected}")
endforeach()

# every translation matches en-US.ini (R-I18N-5), and the twelve languages of R-I18N-4 are all there. A good file with
# awkward characters must pass, and each kind of fault must be caught (check-locale-files-bad.cmake)
add_test(
  NAME check-locale-files
  COMMAND
    "${CMAKE_COMMAND}" "-DLOCALE_DIR=${CMAKE_SOURCE_DIR}/data/locale"
    "-DREQUIRED_LOCALES=zh-CN,es-ES,pt-BR,ru-RU,ja-JP,de-DE,fr-FR,ko-KR,zh-TW,tr-TR,nl-NL,it-IT" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-locale-files.cmake"
)
add_test(
  NAME check-locale-files-passes-a-good-file
  COMMAND
    "${CMAKE_COMMAND}" "-DLOCALE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/locale-good" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-locale-files.cmake"
)
set_tests_properties(
  check-locale-files-passes-a-good-file
  PROPERTIES PASS_REGULAR_EXPRESSION "1 translations checked" FAIL_REGULAR_EXPRESSION "CMake Error"
)
foreach(
  _case
  IN
  ITEMS
    "missing-key|de-DE.ini: missing key Gone"
    "extra-key|de-DE.ini: extra key Extra"
    "repeated-key|de-DE.ini: key Extra appears more than once"
    "placeholder|de-DE.ini: Greeting has placeholders"
    "stray-quote|de-DE.ini: Plain has a quote that is not escaped"
    "printf|de-DE.ini: Printf has a printf conversion"
    "mnemonic|de-DE.ini: Mnemonic has 0 Qt mnemonic"
    "bom|fr-FR.ini: starts with a BOM"
    "invalid-utf8|fr-FR.ini: not valid UTF-8"
    "file-name|german.ini: not named like de-DE.ini"
)
  string(REPLACE "|" ";" _parts "${_case}")
  list(GET _parts 0 _name)
  list(GET _parts 1 _expected)
  add_test(
    NAME check-locale-files-catches-${_name}
    COMMAND
      "${CMAKE_COMMAND}" "-DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/locale-bad"
      "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/locale-bad-${_name}" -P
      "${CMAKE_CURRENT_SOURCE_DIR}/check-locale-files-bad.cmake"
  )
  set_tests_properties(check-locale-files-catches-${_name} PROPERTIES PASS_REGULAR_EXPRESSION "${_expected}")
endforeach()

# the texts that name an OBS label use OBS's own words in all 13 languages, and no translation keeps English button
# names or "on air" (tests/fixtures/obs-labels.json is the suite's OBS 33 snapshot). Each kind of fault must be caught.
add_test(
  NAME check-obs-labels
  COMMAND
    "${CMAKE_COMMAND}" "-DLOCALE_DIR=${CMAKE_SOURCE_DIR}/data/locale"
    "-DLABELS_FILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/obs-labels.json" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-obs-labels.cmake"
)
# Each kind of fault fails the check with a non-zero exit and says so (check-obs-labels-fails.cmake checks both). The
# fourth part, when there is one, is a Russian form added to the check's list for that case.
foreach(
  _case
  IN
  ITEMS
    "wrong-label|obs-labels-bad|it-IT.ini: Desk.VsNoAnswer does not say OBSWebSocket.Settings.DialogTitle as OBS does"
    "english-on-air|obs-labels-bad|nl-NL.ini: Desk.BlackoutNoSource keeps the English \"on air\""
    "english-button|obs-labels-bad|nl-NL.ini: Desk.WhyLearn keeps the English \"set up\""
    "own-button|obs-labels-bad|nl-NL.ini: Desk.WhyLearn does not name its own Learn.Button"
    "missing-own-key|obs-labels-bad|tr-TR.ini: no Learn.Button, which Desk.WhyLearn must name"
    "russian-form|obs-labels-bad|ru-RU.ini: Setup.StudioModeOn does not say StudioMode.Program as the listed form"
    "russian-not-a-form|obs-labels-bad|(listed for Setup.StudioModeOn) is not a form of|Setup.StudioModeOn|ru|StudioMode.Program|Программу"
    "help-not-exact|obs-labels-bad|it-IT.ini: Dialog.Help is not exactly Basic.MainMenu.Help: \"Aiuto\""
)
  string(REPLACE "|" ";" _parts "${_case}")
  list(GET _parts 0 _name)
  list(GET _parts 1 _dir)
  list(GET _parts 2 _expected)
  list(LENGTH _parts _count)
  set(_extra "")
  if(_count GREATER 3)
    list(SUBLIST _parts 3 -1 _inflected)
    list(JOIN _inflected "|" _inflected)
    set(_extra "-DEXTRA_INFLECTED=${_inflected}")
  endif()
  add_test(
    NAME check-obs-labels-catches-${_name}
    COMMAND
      "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-obs-labels.cmake"
      "-DLOCALE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${_dir}"
      "-DLABELS_FILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/obs-labels.json" "-DEXPECT=${_expected}" ${_extra} -P
      "${CMAKE_CURRENT_SOURCE_DIR}/check-obs-labels-fails.cmake"
  )
endforeach()
# a real, empty folder (made at test time in the build folder): no language file is a fault, not a pass
add_test(
  NAME check-obs-labels-catches-no-files
  COMMAND
    "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-obs-labels.cmake"
    "-DLOCALE_DIR=${CMAKE_CURRENT_BINARY_DIR}/obs-labels-empty"
    "-DLABELS_FILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/obs-labels.json"
    "-DEXPECT=obs-labels-empty: no language file to check" -DMAKE_DIR=ON -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-obs-labels-fails.cmake"
)

# the installer's Chinese page files hold every Inno Setup message its pages and boxes can show
add_test(
  NAME check-installer-zh
  COMMAND
    "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_SOURCE_DIR}/cmake/windows/resources/installer-Windows.iss.in"
    "-DLANG_DIR=${CMAKE_SOURCE_DIR}/cmake/windows/resources/installer/lang" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-installer-zh.cmake"
)

# Visual Sidechain's suite (part of Midi Fadester since 0.9.0)
add_subdirectory(vs)

# OBS's Plugin Manager metadata the build made (manifest.json), with this platform's os_arch; and the check catches an
# unfilled variable and missing keys
if(OS_WINDOWS)
  set(_manifest_os_arch "^windows-x64$")
elseif(OS_MACOS)
  set(_manifest_os_arch "^macos-(universal|arm64|x86_64)$")
else()
  set(_manifest_os_arch "^linux-[a-z0-9_]+$")
endif()
add_test(
  NAME check-manifest
  COMMAND
    "${CMAKE_COMMAND}" "-DMANIFEST=${CMAKE_BINARY_DIR}/manifest.json" "-DEXPECT_VERSION=${PLUGIN_VERSION}"
    "-DEXPECT_OS_ARCH_REGEX=${_manifest_os_arch}" "-DREADME=${CMAKE_SOURCE_DIR}/README.md" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/check-manifest.cmake"
)
add_test(
  NAME check-manifest-catches-unfilled
  COMMAND
    "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-manifest.cmake"
    "-DSCRIPT_ARGS=-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/manifest-unfilled.json|||-DEXPECT_VERSION=0.0.1|||-DEXPECT_OS_ARCH_REGEX=."
    "-DEXPECT=@PLUGIN_VERSION@ was not filled in" -P "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
)
add_test(
  NAME check-manifest-catches-missing-keys
  COMMAND
    "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-manifest.cmake"
    "-DSCRIPT_ARGS=-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/manifest-incomplete.json|||-DEXPECT_VERSION=0.0.2|||-DEXPECT_OS_ARCH_REGEX=^macos-"
    "-DEXPECT=urls.support is missing|||has_icon is not true or false|||version is 0.0.1, expected 0.0.2|||os_arch is windows-x64"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
)
foreach(
  _readme_bad
  IN
  ITEMS
    readme-duplicate-current.md
    readme-bold-current.md
    readme-italic-release.md
    readme-paren-link-current.md
    readme-shortcut-entity-current.md
    readme-nbsp-current.md
    readme-apostrophe-url-current.md
)
  add_test(
    NAME check-manifest-catches-${_readme_bad}
    COMMAND
      "${CMAKE_COMMAND}" "-DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check-manifest.cmake"
      "-DSCRIPT_ARGS=-DMANIFEST=${CMAKE_BINARY_DIR}/manifest.json|||-DEXPECT_VERSION=${PLUGIN_VERSION}|||-DEXPECT_OS_ARCH_REGEX=${_manifest_os_arch}|||-DREADME=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/${_readme_bad}"
      "-DEXPECT=README must declare 'current release' exactly once" -P
      "${CMAKE_CURRENT_SOURCE_DIR}/expect-failure.cmake"
  )
endforeach()
