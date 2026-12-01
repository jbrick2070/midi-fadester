# Midi Fadester
# Copyright (C) 2026 Jeffrey A. Brick
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Every Midi Fadester text below that names an OBS Studio or obs-websocket on-screen label names it in OBS's own words,
# in each of the 13 languages (owner rules 4 and 5). OBS's words are tests/fixtures/obs-labels.json, a subset of the
# suite's snapshot (OBS 33.0.1, obs-websocket; streamdeck-fadester tests/fixtures/obs-labels.json) with two more OBS
# labels. Letters A-Z match in any case, because a sentence may lower a label's first letter ("Le mode studio"); every
# other letter must match, except in the Russian forms listed in _inflected, which are checked as forms of OBS's word.
# Translations must also not keep the English button names or "on air", in any case. Run with:
#   cmake -DLOCALE_DIR=<dir> -DLABELS_FILE=<json> [-DONLY_PRESENT=ON] [-DEXTRA_INFLECTED=<entry>] -P check-obs-labels.cmake
# ONLY_PRESENT checks just the files and keys that are there (at least one file); the negative ctests use it on a small
# faulty fixture. Any fault ends in FATAL_ERROR, so the run exits non-zero.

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
  "Desk.Help.Scenes|Basic.Main.Scenes,StudioMode.Preview,StudioMode.Program"
  "Desk.Timing|Transition"
  "Desk.Tip.Owned|Basic.MainMenu.Tools"
  "Desk.WhyProfile|Basic.MainMenu.Tools"
  "Dialog.ShowDesk.Tip|Basic.MainMenu.Docks"
  "Shader.PanicHint|Settings,Basic.Settings.Hotkeys"
  "AudioTap.Status.ListensTo|Mixer,Basic.AdvAudio,Basic.AdvAudio.AudioTracks"
  "AudioTap.ReactWhenMuted.Tooltip|Mixer"
  "AudioTap.SyncOffsetMs.Tooltip|StudioMode.Program"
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
  "Dialog.Help|Basic.MainMenu.Help"
  "Dialog.HelpTip|Basic.MainMenu.Help"
  "Dialog.HelpNoBrowser|Basic.MainMenu.Help"
  "Filter.HelpTip|Basic.MainMenu.Help"
  "Desk.Help.Web|Basic.MainMenu.Help"
  "Desk.Help.WebTip|Basic.MainMenu.Help"
  "Dialog.FirstRun.ShowDeskTip|Basic.MainMenu.Help"
  # the Fadester Desk's scene fades and their OBS hotkeys (1.6.0): OBS's Preview and Program
  "Desk.Help.Pads|StudioMode.Preview,StudioMode.Program"
  "Desk.SceneTip.Program|StudioMode.Program"
  "Desk.Follows|StudioMode.Program"
  "Desk.SceneOnAir|StudioMode.Program"
  # the scene in Program, in the settings window and the strips too (1.6.0)
  "Assign.Follows|StudioMode.Program"
  "Note.LiveScene|StudioMode.Program"
  "Dialog.FirstRun.Text|StudioMode.Program"
  "Dialog.FirstRun.TextNoMaster|StudioMode.Program"
  "Dialog.FirstRun.ConfirmText|StudioMode.Program"
  "Dialog.VjFill|StudioMode.Program"
  "Dialog.VjFill.One|StudioMode.Program"
  "Dialog.VjFill.Many|StudioMode.Program"
  "Dialog.VjFill.NoScene|StudioMode.Program"
  "Desk.BlackoutNoChannel|StudioMode.Program"
  "Desk.BlackoutNoSource|StudioMode.Program"
  "Desk.Session|StudioMode.Preview,StudioMode.Program"
  "Desk.RowSceneFade|StudioMode.Preview,StudioMode.Program"
  "Desk.Tip.SceneFade|StudioMode.Preview,StudioMode.Program"
  "Desk.Tip.SceneFadeOne|StudioMode.Preview,StudioMode.Program"
  "Desk.Tip.SceneFadeHalf|StudioMode.Preview,StudioMode.Program"
  "Desk.Tip.SceneFadeCapped|StudioMode.Preview,StudioMode.Program"
  "Desk.Tip.SceneCut|StudioMode.Preview,StudioMode.Program"
  "Desk.Tip.SameScene|StudioMode.Preview,StudioMode.Program"
  "Desk.SceneTip.Studio|StudioMode.Preview,StudioMode.Program"
  "Desk.SceneTip.StudioMac|StudioMode.Preview,StudioMode.Program"
  "Hotkey.Desk.Fade|StudioMode.Preview,StudioMode.Program"
  "Hotkey.Desk.Scene|StudioMode.Preview,StudioMode.Program"
  "Hotkey.Desk.Cut|StudioMode.Preview,StudioMode.Program"
  "Hotkey.Desk.SceneFade|StudioMode.Preview,StudioMode.Program"
  "Hotkey.Desk.SceneFadeOne|StudioMode.Preview,StudioMode.Program"
  "Hotkey.Desk.SceneFadeHalf|StudioMode.Preview,StudioMode.Program"
)

# "<key>|<label>": the text is the label itself, exactly as OBS writes it (a button named like OBS's menu)
set(_exact "Dialog.Help|Basic.MainMenu.Help")

# "<key>|<lang>|<label>|<form>": Russian bends a label's words in a sentence (Передача → в «Передачу»; Микшер звука →
# в микшере звука; Режим студии → Включить режим студии). The text must hold <form>, and <form> must be OBS's words bent:
# as many words, each starting with OBS's word less its last letter, the first letter in either case.
set(
  _inflected
  "Strip.TurnOnStudioMode|ru|Basic.TogglePreviewProgramMode|режим студии"
  "Setup.TurnOnStudioMode|ru|Basic.TogglePreviewProgramMode|режим студии"
  "Setup.Card.Tbar.Description|ru|StudioMode.Program|Передачу"
  "Setup.StudioModeOn|ru|StudioMode.Program|Передачу"
  "AudioTap.ReactWhenMuted.Tooltip|ru|Mixer|микшере звука"
  "Dialog.HelpTip|ru|Basic.MainMenu.Help|справку"
  "Filter.HelpTip|ru|Basic.MainMenu.Help|справку"
  "Desk.Help.Web|ru|Basic.MainMenu.Help|справка"
  "Desk.Help.WebTip|ru|Basic.MainMenu.Help|справке"
  "Dialog.FirstRun.ShowDeskTip|ru|Basic.MainMenu.Help|справке"
  "Desk.Help.Pads|ru|StudioMode.Program|Передачу"
  "Desk.Help.Scenes|ru|StudioMode.Program|Передачу"
  "Desk.SceneTip.Program|ru|StudioMode.Program|Передачу"
  "Desk.Follows|ru|StudioMode.Program|Передаче"
  "Desk.SceneOnAir|ru|StudioMode.Program|Передаче"
  "Assign.Follows|ru|StudioMode.Program|Передаче"
  "Note.LiveScene|ru|StudioMode.Program|Передаче"
  "Dialog.FirstRun.Text|ru|StudioMode.Program|Передаче"
  "Dialog.FirstRun.TextNoMaster|ru|StudioMode.Program|Передаче"
  "Dialog.FirstRun.ConfirmText|ru|StudioMode.Program|Передаче"
  "Dialog.VjFill|ru|StudioMode.Program|Передаче"
  "Dialog.VjFill.One|ru|StudioMode.Program|Передаче"
  "Dialog.VjFill.Many|ru|StudioMode.Program|Передаче"
  "Dialog.VjFill.NoScene|ru|StudioMode.Program|Передаче"
  "Desk.BlackoutNoChannel|ru|StudioMode.Program|Передаче"
  "Desk.BlackoutNoSource|ru|StudioMode.Program|Передаче"
  "Desk.Session|ru|StudioMode.Program|Передачу"
  "Desk.RowSceneFade|ru|StudioMode.Program|Передачу"
  "Desk.Tip.SceneFade|ru|StudioMode.Program|Передачу"
  "Desk.Tip.SceneFadeOne|ru|StudioMode.Program|Передачу"
  "Desk.Tip.SceneFadeHalf|ru|StudioMode.Program|Передачу"
  "Desk.Tip.SceneFadeCapped|ru|StudioMode.Program|Передачу"
  "Desk.Tip.SceneCut|ru|StudioMode.Program|Передачу"
  "Desk.Tip.SameScene|ru|StudioMode.Program|Передаче"
  "Desk.SceneTip.Studio|ru|StudioMode.Program|Передачу"
  "Desk.SceneTip.StudioMac|ru|StudioMode.Program|Передачу"
  "Hotkey.Desk.Fade|ru|StudioMode.Program|Передачу"
  "Hotkey.Desk.Scene|ru|StudioMode.Program|Передачу"
  "Hotkey.Desk.Cut|ru|StudioMode.Program|Передачу"
  "Hotkey.Desk.SceneFade|ru|StudioMode.Program|Передачу"
  "Hotkey.Desk.SceneFadeOne|ru|StudioMode.Program|Передачу"
  "Hotkey.Desk.SceneFadeHalf|ru|StudioMode.Program|Передачу"
)
# a negative ctest adds a form that is not OBS's word bent, to prove is_form_of() refuses it
if(EXTRA_INFLECTED)
  list(APPEND _inflected "${EXTRA_INFLECTED}")
endif()

# English that a translation must not keep (any case): the button names (each file has its own) and "on air".
set(_english_leftovers "on air" "set up" "midi learn")

# hex of text with a Cyrillic capital first letter (А-Я, Ё) lowered, so that a form may lower OBS's first letter
function(lower_first_hex text out)
  string(HEX "${text}" _hex)
  string(SUBSTRING "${_hex}" 0 4 _first)
  string(SUBSTRING "${_hex}" 4 -1 _rest)
  # А-П d090..d09f to а-п d0b0..d0bf; Р-Я d0a0..d0af to р-я d180..d18f; Ё d081 to ё d191; A-Z to a-z
  if(_first MATCHES "^d0(9[0-9a-f])$")
    math(EXPR _low "0x${CMAKE_MATCH_1} + 0x20" OUTPUT_FORMAT HEXADECIMAL)
    string(SUBSTRING "${_low}" 2 -1 _low)
    set(_first "d0${_low}")
  elseif(_first MATCHES "^d0(a[0-9a-f])$")
    math(EXPR _low "0x${CMAKE_MATCH_1} - 0x20" OUTPUT_FORMAT HEXADECIMAL)
    string(SUBSTRING "${_low}" 2 -1 _low)
    set(_first "d1${_low}")
  elseif(_first STREQUAL "d081")
    set(_first "d191")
  elseif(_first MATCHES "^([4][1-9a-f]|5[0-9a])(..)$")
    math(EXPR _low "0x${CMAKE_MATCH_1} + 0x20" OUTPUT_FORMAT HEXADECIMAL)
    string(SUBSTRING "${_low}" 2 -1 _low)
    set(_first "${_low}${CMAKE_MATCH_2}")
  endif()
  string(TOLOWER "${_first}" _first) # math() may write hex digits in capitals; string(HEX) writes small ones
  set(${out} "${_first}${_rest}" PARENT_SCOPE)
endfunction()

# True in out when form is label bent as _inflected describes.
function(is_form_of form label out)
  set(${out} FALSE PARENT_SCOPE)
  lower_first_hex("${form}" _form_hex)
  lower_first_hex("${label}" _label_hex)
  # words split at the space (hex 20 on a byte boundary)
  set(_form_words "")
  set(_label_words "")
  foreach(_which IN ITEMS form label)
    set(_hex "${_${_which}_hex}")
    set(_words "")
    set(_word "")
    string(LENGTH "${_hex}" _len)
    set(_at 0)
    while(_at LESS _len)
      string(SUBSTRING "${_hex}" ${_at} 2 _byte)
      if(_byte STREQUAL "20")
        list(APPEND _words "${_word}")
        set(_word "")
      else()
        string(APPEND _word "${_byte}")
      endif()
      math(EXPR _at "${_at} + 2")
    endwhile()
    list(APPEND _words "${_word}")
    set(_${_which}_words "${_words}")
  endforeach()
  list(LENGTH _form_words _n)
  list(LENGTH _label_words _m)
  if(NOT _n EQUAL _m)
    return()
  endif()
  math(EXPR _last "${_n} - 1")
  foreach(_i RANGE ${_last})
    list(GET _form_words ${_i} _fw)
    list(GET _label_words ${_i} _lw)
    # the label's word less its last letter (a two-byte letter when its last byte continues one)
    string(LENGTH "${_lw}" _lwlen)
    math(EXPR _tail "${_lwlen} - 2")
    string(SUBSTRING "${_lw}" ${_tail} 2 _lastbyte)
    if(_lastbyte MATCHES "^[89ab].$")
      math(EXPR _stemlen "${_lwlen} - 4")
    else()
      math(EXPR _stemlen "${_lwlen} - 2")
    endif()
    string(SUBSTRING "${_lw}" 0 ${_stemlen} _stem)
    string(FIND "${_fw}" "${_stem}" _pos)
    if(NOT _pos EQUAL 0)
      return()
    endif()
  endforeach()
  set(${out} TRUE PARENT_SCOPE)
endfunction()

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

  # the file as OBS reads it (the same rule as check-locale-files.cmake): key="text", spaces allowed around "=";
  # ";" and brackets are hidden so that each line stays one list item
  file(READ "${_file}" _ini)
  string(REPLACE "\r" "" _ini "${_ini}")
  string(REPLACE ";" "\\x3b" _ini "${_ini}")
  string(REPLACE "[" "\\x5b" _ini "${_ini}")
  string(REPLACE "]" "\\x5d" _ini "${_ini}")
  string(REPLACE "\n" ";" _lines "${_ini}")
  set(_keys "")
  foreach(_line IN LISTS _lines)
    if(_line MATCHES "^[ \t]*([^#= \t][^= \t]*)[ \t]*=[ \t]*\"(.*)\"[ \t]*$")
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
          # a fault whatever ONLY_PRESENT says: the text is there, the button it names is not
          list(APPEND _failures "${_file_lang}.ini: no ${_own_key}, which ${_key} must name")
          continue()
        endif()
        set(_word "${_text_${_own_key}}")
        set(_says "does not name its own ${_own_key}")
      else()
        string(JSON _word ERROR_VARIABLE _json_error GET "${_json}" labels "${_label}" "${_lang}")
        if(_json_error)
          message(FATAL_ERROR "${LABELS_FILE}: no ${_label} for ${_lang}")
        endif()
        set(_says "does not say ${_label} as OBS does")
        set(_form "")
        foreach(_entry IN LISTS _inflected)
          # fields compared as text (a key's dots are not a pattern)
          string(REPLACE "|" ";" _fields "${_entry}")
          list(LENGTH _fields _nfields)
          if(_nfields EQUAL 4)
            list(GET _fields 0 _ekey)
            list(GET _fields 1 _elang)
            list(GET _fields 2 _elabel)
            if(_ekey STREQUAL _key AND _elang STREQUAL _lang AND _elabel STREQUAL _label)
              list(GET _fields 3 _form)
            endif()
          endif()
        endforeach()
        if(_form)
          is_form_of("${_form}" "${_word}" _bent)
          if(NOT _bent)
            list(APPEND _failures "${_file_lang}.ini: \"${_form}\" (listed for ${_key}) is not a form of \"${_word}\"")
          endif()
          set(_word "${_form}")
          set(_says "does not say ${_label} as the listed form")
        endif()
      endif()
      string(TOLOWER "${_word}" _word_lower)
      string(FIND "${_text_lower}" "${_word_lower}" _at)
      if(_at EQUAL -1)
        list(APPEND _failures "${_file_lang}.ini: ${_key} ${_says}: \"${_word}\"")
      endif()
    endforeach()
  endforeach()

  foreach(_check IN LISTS _exact)
    string(REPLACE "|" ";" _parts "${_check}")
    list(GET _parts 0 _key)
    list(GET _parts 1 _label)
    if(NOT DEFINED _text_${_key})
      if(NOT ONLY_PRESENT)
        list(APPEND _failures "${_file_lang}.ini: no ${_key}")
      endif()
      continue()
    endif()
    string(JSON _word ERROR_VARIABLE _json_error GET "${_json}" labels "${_label}" "${_lang}")
    if(_json_error)
      message(FATAL_ERROR "${LABELS_FILE}: no ${_label} for ${_lang}")
    endif()
    if(NOT _text_${_key} STREQUAL _word)
      list(APPEND _failures "${_file_lang}.ini: ${_key} is not exactly ${_label}: \"${_word}\"")
    endif()
  endforeach()

  if(NOT _lang STREQUAL "en")
    foreach(_key IN LISTS _keys)
      string(TOLOWER "${_text_${_key}}" _text_lower)
      foreach(_english IN LISTS _english_leftovers)
        string(FIND "${_text_lower}" "${_english}" _at)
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

if(_checked EQUAL 0)
  list(APPEND _failures "${LOCALE_DIR}: no language file to check")
endif()
if(_failures)
  list(JOIN _failures "\n  " _report)
  message(FATAL_ERROR "OBS labels: Midi Fadester's texts must use OBS's own words:\n  ${_report}")
endif()
message(STATUS "OBS labels: ${_checked} languages checked")
