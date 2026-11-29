# Midi Fadester
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Every Midi Fadester text below that names an OBS Studio or obs-websocket on-screen label names it in OBS's own words,
# in each of the 13 languages (owner rules 4 and 5). OBS's words are tests/fixtures/obs-labels.json, a copy of the
# suite's snapshot (OBS 33.0.1, obs-websocket; streamdeck-fadester tests/fixtures/obs-labels.json). Letters A-Z match
# in any case, because a sentence may lower a label's first letter ("Le mode studio"); every other letter must match.
# Translations must also not keep the English button names or "on air". Run with:
#   cmake -DLOCALE_DIR=<dir> -DLABELS_FILE=<json> [-DONLY_PRESENT=ON] -P check-obs-labels.cmake
# ONLY_PRESENT checks just the files and keys that are there; the negative ctests use it on a small faulty fixture.

cmake_minimum_required(VERSION 3.28)

if(NOT LOCALE_DIR OR NOT LABELS_FILE)
  message(FATAL_ERROR "LOCALE_DIR and LABELS_FILE are required")
endif()

set(
  _languages
  "en|en-US"
  "de|de-DE"
  "es|es-ES"
  "fr|fr-FR"
  "it|it-IT"
  "ja|ja-JP"
  "ko|ko-KR"
  "nl|nl-NL"
  "pt-BR|pt-BR"
  "ru|ru-RU"
  "tr|tr-TR"
  "zh-CN|zh-CN"
  "zh-TW|zh-TW"
)

# "<key>|<label>,<label>...": each language's text for the key holds each label in OBS's words for that language.
# "=<key>" instead of a label means the same file's own text for that key (the button names the text refers to).
set(
  _checks
  "Desk.VsNoAnswer|Basic.MainMenu.Tools,OBSWebSocket.Settings.DialogTitle"
  "Desk.Help.Scenes|Basic.Main.Scenes"
  "Desk.Timing|Transition"
  "Desk.Tip.Owned|Basic.MainMenu.Tools"
  "Desk.WhyProfile|Basic.MainMenu.Tools"
  "Dialog.ShowDesk.Tip|Basic.MainMenu.Docks"
  "Shader.PanicHint|Settings,Basic.Settings.Hotkeys"
  "AudioTap.Status.ListensTo|Mixer,Basic.AdvAudio,Basic.AdvAudio.AudioTracks"
  "Tubester.Status.TakesOver|BrowserSource"
  "Tubester.Status.WrongParent|BrowserSource"
  "Tubester.Status.Waiting|BrowserSource"
  "Msg.StudioModeOff|Basic.TogglePreviewProgramMode"
  "Strip.TurnOnStudioMode|Basic.TogglePreviewProgramMode"
  "Setup.TurnOnStudioMode|Basic.TogglePreviewProgramMode"
  "Dialog.StudioNote.Text|Basic.TogglePreviewProgramMode"
  "Dialog.StudioModeOn|Basic.TogglePreviewProgramMode,StudioMode.Preview,StudioMode.Program"
  "Zone3.StudioOn|Basic.TogglePreviewProgramMode,StudioMode.Preview,StudioMode.Program"
  "Zone3.StudioOff|Basic.TogglePreviewProgramMode,StudioMode.Program"
  "Setup.Card.Tbar.Description|StudioMode.Preview,StudioMode.Program"
  "Setup.StudioModeOn|Basic.TogglePreviewProgramMode,StudioMode.Preview,StudioMode.Program"
  "Desk.WhyLearn|=Learn.Button,=Strip.SetUp"
)

# "<key>|<lang>|<label>": Russian bends the label's words in a sentence, which a plain match cannot see. Each one says
# OBS's words, lowered at the start of the phrase (Включить режим студии) or with a case ending (в «Передачу»).
set(
  _inflected
  "Strip.TurnOnStudioMode|ru|Basic.TogglePreviewProgramMode"
  "Setup.TurnOnStudioMode|ru|Basic.TogglePreviewProgramMode"
  "Setup.Card.Tbar.Description|ru|StudioMode.Program"
  "Setup.StudioModeOn|ru|StudioMode.Program"
)

# English that a translation must not keep: the button names (each file has its own) and "on air".
set(_english_leftovers "on air" "Set up" "MIDI Learn")

file(READ "${LABELS_FILE}" _json)

set(_failures "")
set(_checked 0)
foreach(_language IN LISTS _languages)
  string(REPLACE "|" ";" _parts "${_language}")
  list(GET _parts 0 _lang)
  list(GET _parts 1 _file_lang)
  set(_file "${LOCALE_DIR}/${_file_lang}.ini")
  if(NOT EXISTS "${_file}")
    if(NOT ONLY_PRESENT)
      list(APPEND _failures "${_file_lang}.ini: missing")
    endif()
    continue()
  endif()
  math(EXPR _checked "${_checked} + 1")

  # the file as OBS reads it: key="text"; ";" and brackets are hidden so that each line stays one list item
  file(READ "${_file}" _ini)
  string(REPLACE "\r" "" _ini "${_ini}")
  string(REPLACE ";" "\\x3b" _ini "${_ini}")
  string(REPLACE "[" "\\x5b" _ini "${_ini}")
  string(REPLACE "]" "\\x5d" _ini "${_ini}")
  string(REPLACE "\n" ";" _lines "${_ini}")
  set(_keys "")
  foreach(_line IN LISTS _lines)
    if(_line MATCHES "^([^#=][^=]*)=\"(.*)\"$")
      set(_text_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
      list(APPEND _keys "${CMAKE_MATCH_1}")
    endif()
  endforeach()

  foreach(_check IN LISTS _checks)
    string(REPLACE "|" ";" _parts "${_check}")
    list(GET _parts 0 _key)
    list(GET _parts 1 _wanted)
    if(NOT DEFINED _text_${_key})
      if(NOT ONLY_PRESENT)
        list(APPEND _failures "${_file_lang}.ini: no ${_key}")
      endif()
      continue()
    endif()
    string(TOLOWER "${_text_${_key}}" _text_lower)
    string(REPLACE "," ";" _wanted "${_wanted}")
    foreach(_label IN LISTS _wanted)
      if(_label MATCHES "^=(.*)$")
        set(_own_key "${CMAKE_MATCH_1}")
        if(NOT DEFINED _text_${_own_key})
          continue()
        endif()
        set(_word "${_text_${_own_key}}")
        set(_says "does not name its own ${_own_key}")
      else()
        if("${_key}|${_lang}|${_label}" IN_LIST _inflected)
          continue()
        endif()
        set(_says "does not say ${_label} as OBS does")
        string(JSON _word ERROR_VARIABLE _json_error GET "${_json}" labels "${_label}" "${_lang}")
        if(_json_error)
          message(FATAL_ERROR "${LABELS_FILE}: no ${_label} for ${_lang}")
        endif()
      endif()
      string(TOLOWER "${_word}" _word_lower)
      string(FIND "${_text_lower}" "${_word_lower}" _at)
      if(_at EQUAL -1)
        list(APPEND _failures "${_file_lang}.ini: ${_key} ${_says}: \"${_word}\"")
      endif()
    endforeach()
  endforeach()

  if(NOT _lang STREQUAL "en")
    foreach(_key IN LISTS _keys)
      foreach(_english IN LISTS _english_leftovers)
        string(FIND "${_text_${_key}}" "${_english}" _at)
        if(NOT _at EQUAL -1)
          list(APPEND _failures "${_file_lang}.ini: ${_key} keeps the English \"${_english}\"")
        endif()
      endforeach()
    endforeach()
  endif()

  foreach(_key IN LISTS _keys)
    unset(_text_${_key})
  endforeach()
endforeach()

if(_failures)
  list(JOIN _failures "\n  " _report)
  message(FATAL_ERROR "OBS labels: Midi Fadester's texts must use OBS's own words:\n  ${_report}")
endif()
message(STATUS "OBS labels: ${_checked} languages checked")
