# Midi Fadester: update check lifecycle wiring and task-queue rules (R-ID-5, R-THR-1)
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Checks that plugin-main.c opens the updater, wires OBS_FRONTEND_EVENT_FINISHED_LOADING and OBS_FRONTEND_EVENT_EXIT,
# and closes the updater before mfd_engine_shutdown in obs_module_unload; and that mfd-updater.c uses libobs's task
# queue without locale lookups, sleeps or raw threads. Run with -DSOURCE_DIR=<repo>.

file(READ "${SOURCE_DIR}/src/plugin-main.c" _main)
string(REPLACE "\r" "" _main "${_main}")

foreach(
  _needed
  IN
  ITEMS
    "OBS_FRONTEND_EVENT_FINISHED_LOADING"
    "mfd_updater_moment();"
    "OBS_FRONTEND_EVENT_EXIT"
    "obs_module_config_path(MFD_UPDATE_STORE_FILE)"
)
  string(FIND "${_main}" "${_needed}" _at)
  if(_at LESS 0)
    message(FATAL_ERROR "update wiring: src/plugin-main.c has no ${_needed}")
  endif()
endforeach()

string(FIND "${_main}" "void obs_module_unload(void)\n{" _unload)
if(_unload LESS 0)
  message(FATAL_ERROR "update wiring: obs_module_unload not found in src/plugin-main.c")
endif()
string(SUBSTRING "${_main}" ${_unload} -1 _unload_body)
string(FIND "${_unload_body}" "\n}\n" _unload_end)
if(_unload_end LESS 0)
  string(FIND "${_unload_body}" "\n}" _unload_end)
endif()
string(SUBSTRING "${_unload_body}" 0 ${_unload_end} _unload_body)
string(FIND "${_unload_body}" "mfd_updater_close();" _close_at)
string(FIND "${_unload_body}" "mfd_engine_shutdown();" _engine_at)
if(_close_at LESS 0)
  message(FATAL_ERROR "update wiring: obs_module_unload has no mfd_updater_close();")
endif()
if(_engine_at LESS 0 OR NOT _close_at LESS _engine_at)
  message(
    FATAL_ERROR
    "update wiring: mfd_updater_close(); must come before mfd_engine_shutdown(); in obs_module_unload"
  )
endif()

file(READ "${SOURCE_DIR}/src/obs/mfd-updater.c" _updater)
string(REPLACE "\r" "" _updater "${_updater}")

foreach(_needed IN ITEMS "os_task_queue_create(" "os_task_queue_destroy(")
  string(FIND "${_updater}" "${_needed}" _at)
  if(_at LESS 0)
    message(FATAL_ERROR "update wiring: src/obs/mfd-updater.c has no ${_needed}")
  endif()
endforeach()

foreach(
  _forbidden
  IN
  ITEMS "mfd_text(" "obs_module_text(" "os_sleep" "Sleep(" "pthread_create("
)
  string(FIND "${_updater}" "${_forbidden}" _at)
  if(_at GREATER_EQUAL 0)
    message(FATAL_ERROR "update wiring: src/obs/mfd-updater.c must not use ${_forbidden}")
  endif()
endforeach()

message(STATUS "update wiring: lifecycle hooks and task-queue rules verified")
