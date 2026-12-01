/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-tbar-slider.hpp"

#include <QList>
#include <QMetaObject>
#include <QSlider>
#include <QString>
#include <QVariant>
#include <QWidget>

#include <cstring>

static bool has_tbar_class(const QSlider *s)
{
	const QVariant cls = s->property("class");
	return cls.isValid() && cls.toString() == QStringLiteral("slider-tbar");
}

/* The QSliders under main_win with the "slider-tbar" class property. */
static QList<QSlider *> tbar_class_sliders(const QWidget *main_win)
{
	QList<QSlider *> out;
	if (!main_win) {
		return out;
	}
	const QList<QSlider *> sliders = main_win->findChildren<QSlider *>();
	for (QSlider *s : sliders) {
		if (s && has_tbar_class(s)) {
			out.append(s);
		}
	}
	return out;
}

static bool shape_passes(const QSlider *s)
{
	return std::strcmp(s->metaObject()->className(), "SliderIgnoreScroll") == 0 &&
	       s->orientation() == Qt::Horizontal && s->minimum() == 0 && s->maximum() == 1023 && s->isEnabled();
}

bool mfd_tbar_slider_passes(const QSlider *slider, const QWidget *main_win)
{
	if (!slider || !main_win || !main_win->isAncestorOf(slider) || !has_tbar_class(slider) ||
	    !shape_passes(slider)) {
		return false;
	}
	const QList<QSlider *> all = tbar_class_sliders(main_win);
	return all.size() == 1 && all.first() == slider;
}

QSlider *mfd_tbar_find_slider(QWidget *main_win)
{
	const QList<QSlider *> all = tbar_class_sliders(main_win);
	if (all.size() != 1) {
		return nullptr;
	}
	QSlider *s = all.first();
	return shape_passes(s) ? s : nullptr;
}
