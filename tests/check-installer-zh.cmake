# Midi Fadester
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Inno Setup ships no Chinese language file: the installer's zh-CN-pages.isl and zh-TW-pages.isl stand in for it on
# top of English (the other eleven languages use Inno Setup's own files, which have every message). This fails when a
# message the installer can show is missing from either file or has no Chinese in it: every msgXxx its script names,
# and the messages of the pages and boxes it shows (Ready, Preparing, Installing, Finished with its restart question,
# the uninstaller, Retry and file errors). The same idea as streamdeck-fadester's suite-setup test. Run with:
#   cmake -DSCRIPT=<installer-Windows.iss.in> -DLANG_DIR=<dir> -P check-installer-zh.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT SCRIPT OR NOT LANG_DIR)
  message(FATAL_ERROR "SCRIPT and LANG_DIR are required")
endif()

set(
  _pages
  WizardReady
  ReadyLabel1
  ReadyLabel2a
  ReadyMemoDir
  WizardPreparing
  PreparingDesc
  CannotContinue
  WizardInstalling
  InstallingLabel
  StatusExtractFiles
  StatusCreateIcons
  StatusSavingUninstall
  StatusRollback
  FinishedHeadingLabel
  FinishedLabelNoIcons
  FinishedLabel
  ClickFinish
  FinishedRestartLabel
  FinishedRestartMessage
  YesRadio
  NoRadio
  PrepareToInstallNeedsRestart
  ErrorRestartingComputer
  RetryCancelRetry
  RetryCancelCancel
  ErrorReplacingExistingFile
  FileAbortRetryIgnoreSkipNotRecommended
  FileAbortRetryIgnoreIgnoreNotRecommended
  ConfirmUninstall
  UninstallAppTitle
  UninstallAppFullTitle
  WizardUninstalling
  StatusUninstalling
  UninstalledAll
  UninstalledMost
  UninstalledAndNeedsRestart
)

file(READ "${SCRIPT}" _script)
string(REGEX MATCHALL "msg[A-Z][A-Za-z0-9]+" _used "${_script}")
set(_wanted ${_pages})
foreach(_m IN LISTS _used)
  string(SUBSTRING "${_m}" 3 -1 _key)
  list(APPEND _wanted "${_key}")
endforeach()
list(REMOVE_DUPLICATES _wanted)

set(_failures "")
foreach(_code IN ITEMS zh-CN zh-TW)
  file(READ "${LANG_DIR}/${_code}-pages.isl" _isl)
  string(REPLACE "\r" "" _isl "${_isl}")
  foreach(_key IN LISTS _wanted)
    if(NOT _isl MATCHES "\n${_key}=([^\n]*)")
      list(APPEND _failures "${_code}-pages.isl: no ${_key}")
      continue()
    endif()
    # Chinese text: a character in U+4E00..U+9FFF is three UTF-8 bytes starting e4..e9
    string(HEX "${CMAKE_MATCH_1}" _hex)
    if(NOT _hex MATCHES "^(..)*e[4-9]")
      list(APPEND _failures "${_code}-pages.isl: ${_key} has no Chinese text")
    endif()
  endforeach()
endforeach()

if(_failures)
  list(JOIN _failures "\n  " _report)
  message(FATAL_ERROR "Installer Chinese pages: messages the installer can show are missing:\n  ${_report}")
endif()
list(LENGTH _wanted _count)
message(STATUS "Installer Chinese pages: ${_count} messages in both files")
