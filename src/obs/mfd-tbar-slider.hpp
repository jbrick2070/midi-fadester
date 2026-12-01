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
 * range 0..1023; and the only QSlider there with that property. Nothing is ever written to a slider found by shape
 * alone. Whether the slider is enabled is not part of its identity (OBS 33 never disables its tBar, but a theme or
 * another plugin could): a disabled slider is still the one slider, kept and found, and is only never driven
 * (mfd_tbar_slider_drivable). Qt only, no OBS calls, so tests/test-tbar-slider.cpp runs it against widgets of its own.
 */

#include <functional>

class QSlider;
class QWidget;

/* The one slider that passes, or nullptr. Walks every QSlider under main_win. */
QSlider *mfd_tbar_find_slider(QWidget *main_win);

/* Whether this slider still passes every part of the rule under main_win, the "only one" part included (a walk of
 * every QSlider under main_win). */
bool mfd_tbar_slider_passes(const QSlider *slider, const QWidget *main_win);

/* Every part of the rule except "the only one": under main_win, the class property and the shape. No walk: for the
 * re-checks inside one job, after mfd_tbar_slider_passes or mfd_tbar_find_slider chose this slider at its start. */
bool mfd_tbar_slider_shape_passes(const QSlider *slider, const QWidget *main_win);

/* The slider to use now, for the MIDI path: with full_scan (the first command of a throw), the one slider that passes
 * (one walk); otherwise the cached one while it passes the cheap check (mfd_tbar_slider_shape_passes), else the one
 * slider that passes (one walk). nullptr when none does. */
QSlider *mfd_tbar_slider_refresh(QSlider *cached, QWidget *main_win, bool full_scan);

/* Runs `step` (code that may destroy widgets, such as releasing an OBS source) while holding `slider` by a QPointer:
 * the slider afterwards when it still exists, else nullptr. Never follows a slider that died in between. */
QSlider *mfd_tbar_slider_survives(QSlider *slider, const std::function<void()> &step);

/* Whether the slider may be written now: enabled (also through its parents). */
bool mfd_tbar_slider_drivable(const QSlider *slider);
