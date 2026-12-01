# Midi Fadester
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The installer's own language files and texts. Inno Setup ships no Chinese language file: zh-CN-pages.isl and
# zh-TW-pages.isl stand in for it on top of English, and ko-pages.isl does the same for an Inno Setup without
# Korean.isl (the other ten languages use Inno Setup's own files, which have every message). This fails when
#  - one of those three files lacks the UTF-8 byte order mark (without it Inno Setup reads it in the old Chinese or
#    Korean code page and shows garbled text, and still compiles);
#  - a message the installer can show is missing from one of the three files or is not in its language (no Chinese
#    character, no Hangul): every msgXxx its script names, the window's title, buttons and exit question, and the
#    messages of the pages and boxes it shows (Ready, Preparing, Installing, Finished with its restart question, the
#    uninstaller, Retry and file errors);
#  - one of the script's own [CustomMessages] is missing in one of its 13 languages.
# The same idea as streamdeck-fadester's suite-setup test. Run with:
#   cmake -DSCRIPT=<installer-Windows.iss.in> -DLANG_DIR=<dir> -P check-installer-zh.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT SCRIPT OR NOT LANG_DIR)
  message(FATAL_ERROR "SCRIPT and LANG_DIR are required")
endif()

set(
  _pages
  # the window, its buttons and the exit question
  SetupAppTitle
  SetupWindowTitle
  UninstallAppTitle
  UninstallAppFullTitle
  ButtonBack
  ButtonNext
  ButtonInstall
  ButtonOK
  ButtonCancel
  ButtonYes
  ButtonNo
  ButtonFinish
  ExitSetupTitle
  ExitSetupMessage
  # the pages
  WizardReady
  ReadyLabel1
  ReadyLabel2a
  ReadyLabel2b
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
  RetryCancelRetry
  RetryCancelCancel
  # the uninstaller
  ConfirmUninstall
  WizardUninstalling
  StatusUninstalling
  UninstalledAll
  UninstalledMost
  # restart, file and uninstall errors (the messages added to the two files for this installer)
  LastErrorMessage
  ErrorCreatingDir
  PrepareToInstallNeedsRestart
  ErrorFunctionFailedNoCode
  ErrorFunctionFailed
  ErrorFunctionFailedWithMessage
  FileAbortRetryIgnoreSkipNotRecommended
  FileAbortRetryIgnoreIgnoreNotRecommended
  ExistingFileReadOnly2
  ExistingFileReadOnlyRetry
  ExistingFileReadOnlyKeepExisting
  ErrorReadingExistingDest
  ErrorChangingAttr
  ErrorCreatingTemp
  ErrorCopying
  ErrorReplacingExistingFile
  ErrorRestartReplace
  ErrorRenamingTemp
  ErrorRestartingComputer
  UninstallNotFound
  UninstallOpenError
  UninstalledAndNeedsRestart
  UninstallDataCorrupted
  ConfirmDeleteSharedFileTitle
  ConfirmDeleteSharedFile2
  SharedFileNameLabel
  SharedFileLocationLabel
)
set(
  _languages
  en
  de
  es
  fr
  it
  ja
  ko
  nl
  ptbr
  ru
  tr
  zhcn
  zhtw
)

set(_failures "")

# 1. the byte order mark
foreach(_file IN ITEMS zh-CN-pages.isl zh-TW-pages.isl ko-pages.isl)
  file(READ "${LANG_DIR}/${_file}" _head LIMIT 3 HEX)
  if(NOT _head STREQUAL "efbbbf")
    list(APPEND _failures "${_file}: does not start with the UTF-8 byte order mark")
  endif()
endforeach()

# 2. Inno Setup's messages in the three page files
file(READ "${SCRIPT}" _script)
# ...which the script puts on top of English when Inno Setup has no file of its own for the language
foreach(_entry IN ITEMS "ko|ko-pages.isl" "zhcn|zh-CN-pages.isl" "zhtw|zh-TW-pages.isl")
  string(REPLACE "|" ";" _parts "${_entry}")
  list(GET _parts 0 _lang)
  list(GET _parts 1 _file)
  string(FIND "${_script}" "Name: \"${_lang}\"; MessagesFile: \"compiler:Default.isl,{#Res}\\lang\\${_file}\"" _wired)
  if(_wired EQUAL -1)
    list(APPEND _failures "${SCRIPT}: ${_lang} does not use lang\\${_file} on top of Default.isl")
  endif()
endforeach()
string(REGEX MATCHALL "msg[A-Z][A-Za-z0-9]+" _used "${_script}")
set(_wanted ${_pages})
foreach(_m IN LISTS _used)
  string(SUBSTRING "${_m}" 3 -1 _key)
  list(APPEND _wanted "${_key}")
endforeach()
list(REMOVE_DUPLICATES _wanted)
list(LENGTH _wanted _message_count)
# Chinese text: a character in U+4E00..U+9FFF is three UTF-8 bytes starting e4..e9. Korean: a Hangul syllable
# (U+AC00..U+D7A3) starts ea..ed.
foreach(_entry IN ITEMS "zh-CN|e[4-9]|Chinese" "zh-TW|e[4-9]|Chinese" "ko|e[a-d]|Korean")
  string(REPLACE "|" ";" _parts "${_entry}")
  list(GET _parts 0 _code)
  list(GET _parts 1 _lead)
  list(GET _parts 2 _language)
  file(READ "${LANG_DIR}/${_code}-pages.isl" _isl)
  string(REPLACE "\r" "" _isl "${_isl}")
  foreach(_key IN LISTS _wanted)
    if(NOT _isl MATCHES "\n${_key}=([^\n]*)")
      list(APPEND _failures "${_code}-pages.isl: no ${_key}")
      continue()
    endif()
    string(HEX "${CMAKE_MATCH_1}" _hex)
    if(NOT _hex MATCHES "^(..)*${_lead}")
      list(APPEND _failures "${_code}-pages.isl: ${_key} has no ${_language} text")
    endif()
  endforeach()
endforeach()

# 3. the script's own messages in all 13 languages
string(REPLACE "\r" "" _text "${_script}")
string(FIND "${_text}" "\n[CustomMessages]" _start)
if(_start EQUAL -1)
  message(FATAL_ERROR "${SCRIPT}: no [CustomMessages] section")
endif()
string(SUBSTRING "${_text}" ${_start} -1 _custom)
string(REGEX REPLACE "^\n\\[CustomMessages\\]\n" "" _custom "${_custom}")
string(REGEX REPLACE "\n\\[.*$" "" _custom "${_custom}")
string(REGEX MATCHALL "\n[a-z]+\\.[A-Za-z0-9]+=" _entries "\n${_custom}")
set(_custom_keys "")
foreach(_entry IN LISTS _entries)
  string(REGEX REPLACE "^\n[a-z]+\\.([A-Za-z0-9]+)=$" "\\1" _key "${_entry}")
  list(APPEND _custom_keys "${_key}")
endforeach()
list(REMOVE_DUPLICATES _custom_keys)
list(LENGTH _custom_keys _custom_count)
if(_custom_count EQUAL 0)
  list(APPEND _failures "${SCRIPT}: no messages found in [CustomMessages]")
endif()
foreach(_key IN LISTS _custom_keys)
  foreach(_lang IN LISTS _languages)
    if(NOT _custom MATCHES "(^|\n)${_lang}\\.${_key}=[^\n]")
      list(APPEND _failures "${SCRIPT}: ${_key} has no ${_lang} text")
    endif()
  endforeach()
endforeach()

if(_failures)
  list(JOIN _failures "\n  " _report)
  message(FATAL_ERROR "Installer languages: faults:\n  ${_report}")
endif()
message(
  STATUS
  "Installer languages: 3 files start with the byte order mark; ${_message_count} Inno Setup messages in the Chinese and Korean page files; ${_custom_count} own messages in all 13 languages"
)
