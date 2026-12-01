/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * Recognising OBS's Studio Mode T-bar slider (T-bar design v7, section 3.5), for the T-bar requests and the MIDI path
 * alike. All of: a QSlider under OBS's main window whose "class" property is "slider-tbar"; metaObject()->className()
 * exactly "SliderIgnoreScroll" (a text compare, never inherits(): OBS 33's tBar is a SliderIgnoreClick, which has no
 * Q_OBJECT of its own, so it reports SliderIgnoreScroll, and a subclass with its own Q_OBJECT does not); horizontal,
 * range 0..1023, enabled; and the only QSlider there with that property. Nothing is ever written to a slider found by
 * shape alone. Qt only, no OBS calls, so tests/test-tbar-slider.cpp runs it against widgets of its own.
 */

class QSlider;
class QWidget;

/* The one slider that passes, or nullptr. */
QSlider *mfd_tbar_find_slider(QWidget *main_win);

/* Whether this slider still passes every part of the rule under main_win. */
bool mfd_tbar_slider_passes(const QSlider *slider, const QWidget *main_win);
