/*
 * Midi Fadester — test-tbar-slider
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Recognising OBS's T-bar slider (T-bar design v7, 3.5; checklist M12), against widgets made the way OBS 33 makes its
 * own: a SliderIgnoreScroll (Q_OBJECT) and the tBar itself, a SliderIgnoreClick, which adds no Q_OBJECT and so reports
 * SliderIgnoreScroll (OBS 33: shared/qt/slider-ignorewheel, frontend/widgets/OBSBasic_StudioMode.cpp). The right
 * widget passes; a subclass with its own Q_OBJECT, a plain QSlider, two matches, a changed range, a vertical slider,
 * and one outside the main window are refused; a slider that stops passing is looked up again. A disabled slider is
 * still the one slider (found and passing) but is not drivable.
 */

#include "obs/mfd-tbar-slider.hpp"

#include <QApplication>
#include <QSlider>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdio>
#include <memory>

#define REQUIRE(cond)                                                                        \
	do {                                                                                 \
		if (!(cond)) {                                                               \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                            \
		}                                                                            \
	} while (0)

/* as OBS 33 declares them */
class SliderIgnoreScroll : public QSlider {
	Q_OBJECT

public:
	explicit SliderIgnoreScroll(Qt::Orientation o, QWidget *parent = nullptr) : QSlider(o, parent) {}
};

class SliderIgnoreClick : public SliderIgnoreScroll {
public:
	explicit SliderIgnoreClick(Qt::Orientation o, QWidget *parent = nullptr) : SliderIgnoreScroll(o, parent) {}
};

/* a look-alike from another plugin, with a Q_OBJECT of its own */
class OtherTbar : public SliderIgnoreScroll {
	Q_OBJECT

public:
	explicit OtherTbar(Qt::Orientation o, QWidget *parent = nullptr) : SliderIgnoreScroll(o, parent) {}
};

template<class T> static T *make_tbar(QWidget *parent)
{
	T *s = new T(Qt::Horizontal);
	s->setMinimum(0);
	s->setMaximum(1023);
	s->setProperty("class", "slider-tbar");
	parent->layout()->addWidget(s);
	return s;
}

static std::unique_ptr<QWidget> make_main()
{
	auto w = std::make_unique<QWidget>();
	new QVBoxLayout(w.get());
	return w;
}

int main(int argc, char **argv)
{
	QApplication app(argc, argv);

	{ /* OBS's own tBar passes */
		auto main_win = make_main();
		QWidget *program_options = new QWidget(main_win.get());
		new QVBoxLayout(program_options);
		main_win->layout()->addWidget(program_options);
		QSlider *other = new QSlider(Qt::Horizontal); /* a volume slider: no class property */
		program_options->layout()->addWidget(other);
		SliderIgnoreClick *tbar = make_tbar<SliderIgnoreClick>(program_options);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == tbar);
		REQUIRE(mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(!mfd_tbar_slider_passes(other, main_win.get()));

		/* range changed: refused, and nothing is found */
		tbar->setMaximum(1000);
		REQUIRE(!mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		tbar->setMaximum(1023);
		tbar->setMinimum(1);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		tbar->setMinimum(0);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == tbar);

		/* vertical: refused */
		tbar->setOrientation(Qt::Vertical);
		REQUIRE(!mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(!mfd_tbar_slider_shape_passes(tbar, main_win.get()));
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		tbar->setOrientation(Qt::Horizontal);
		REQUIRE(mfd_tbar_slider_drivable(tbar));

		/* disabled (also through a disabled parent): still the one slider, never driven */
		tbar->setEnabled(false);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == tbar);
		REQUIRE(mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(mfd_tbar_slider_shape_passes(tbar, main_win.get()));
		REQUIRE(!mfd_tbar_slider_drivable(tbar));
		tbar->setEnabled(true);
		program_options->setEnabled(false);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == tbar);
		REQUIRE(mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(!mfd_tbar_slider_drivable(tbar));
		program_options->setEnabled(true);
		REQUIRE(mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(mfd_tbar_slider_drivable(tbar));
		REQUIRE(!mfd_tbar_slider_drivable(nullptr));

		/* two matches: neither is used (the shape alone, without the walk, does not see the second one) */
		SliderIgnoreClick *second = make_tbar<SliderIgnoreClick>(main_win.get());
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		REQUIRE(!mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(mfd_tbar_slider_shape_passes(tbar, main_win.get()));
		delete second;
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == tbar);

		/* an enabled slider beside a disabled duplicate: enabled is not part of identity, so the two are ambiguous and
		 * neither is found or passes, whichever is enabled */
		SliderIgnoreClick *disabled_twin = make_tbar<SliderIgnoreClick>(main_win.get());
		disabled_twin->setEnabled(false);
		REQUIRE(mfd_tbar_slider_drivable(tbar) && !mfd_tbar_slider_drivable(disabled_twin));
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		REQUIRE(!mfd_tbar_slider_passes(tbar, main_win.get()));
		REQUIRE(!mfd_tbar_slider_passes(disabled_twin, main_win.get()));
		tbar->setEnabled(false);
		disabled_twin->setEnabled(true);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		REQUIRE(!mfd_tbar_slider_passes(disabled_twin, main_win.get()));
		tbar->setEnabled(true);
		delete disabled_twin;
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == tbar);

		/* The MIDI path's cache (Codex round 6): within a throw only the cheap check; at the first command of each
		 * throw the walk. A duplicate that appears between two throws is caught at the next throw's first command. */
		QSlider *cached = mfd_tbar_slider_refresh(nullptr, main_win.get(), false); /* none cached: the walk */
		REQUIRE(cached == tbar);
		SliderIgnoreClick *dup = make_tbar<SliderIgnoreClick>(main_win.get());
		REQUIRE(mfd_tbar_slider_refresh(cached, main_win.get(), false) ==
			tbar); /* mid-throw: the cheap check */
		REQUIRE(mfd_tbar_slider_refresh(cached, main_win.get(), true) == nullptr); /* next throw: refused */
		REQUIRE(mfd_tbar_slider_refresh(nullptr, main_win.get(), false) == nullptr);
		delete dup;
		REQUIRE(mfd_tbar_slider_refresh(nullptr, main_win.get(), true) == tbar);
		/* Codex round 7: the MIDI path walks for every command (full_scan), so a duplicate that appears between two
		 * commands of the same throw is refused at the next command, and once it is gone the next command (or the
		 * look the refusal asks OBS's thread for) finds the one slider again */
		cached = mfd_tbar_slider_refresh(tbar, main_win.get(), true);
		REQUIRE(cached == tbar);
		dup = make_tbar<SliderIgnoreClick>(program_options);
		cached = mfd_tbar_slider_refresh(cached, main_win.get(), true);
		REQUIRE(cached == nullptr);
		REQUIRE(mfd_tbar_slider_refresh(cached, main_win.get(), true) == nullptr); /* still ambiguous */
		delete dup;
		cached = mfd_tbar_slider_refresh(cached, main_win.get(), true);
		REQUIRE(cached == tbar); /* recovered */
		/* a cached slider that fails the cheap check is looked up again even mid-throw (and a disabled one is not) */
		tbar->setMaximum(1000);
		REQUIRE(mfd_tbar_slider_refresh(tbar, main_win.get(), false) == nullptr);
		tbar->setMaximum(1023);
		tbar->setEnabled(false);
		REQUIRE(mfd_tbar_slider_refresh(tbar, main_win.get(), false) == tbar);
		tbar->setEnabled(true);
		/* reparented out of the main window, with a new one in its place: the new one */
		auto away = make_main();
		tbar->setParent(away.get());
		SliderIgnoreClick *replacement = make_tbar<SliderIgnoreClick>(program_options);
		REQUIRE(mfd_tbar_slider_refresh(tbar, main_win.get(), false) == replacement);
		delete replacement;
		program_options->layout()->addWidget(tbar);
		REQUIRE(mfd_tbar_slider_refresh(tbar, main_win.get(), false) == tbar);

		/* a cached slider that is gone: looked up once more finds the new one */
		delete tbar;
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		SliderIgnoreClick *again = make_tbar<SliderIgnoreClick>(program_options);
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == again);

		/* a slider outside the main window */
		auto elsewhere = make_main();
		SliderIgnoreClick *outside = make_tbar<SliderIgnoreClick>(elsewhere.get());
		REQUIRE(!mfd_tbar_slider_passes(outside, main_win.get()));
		REQUIRE(!mfd_tbar_slider_shape_passes(outside, main_win.get()));
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == again);
	}

	{ /* Codex round 8: ending the old throw (releasing its transition) can destroy the slider just found; the new slider
	   * is held across that step and dropped when it died, never followed */
		auto main_win = make_main();
		SliderIgnoreClick *found = make_tbar<SliderIgnoreClick>(main_win.get());
		REQUIRE(mfd_tbar_slider_survives(found, []() {}) == found);
		REQUIRE(mfd_tbar_slider_survives(found, nullptr) == found);
		SliderIgnoreClick *other = make_tbar<SliderIgnoreClick>(main_win.get());
		REQUIRE(mfd_tbar_slider_survives(found, [other]() { delete other; }) == found);   /* another one went */
		REQUIRE(mfd_tbar_slider_survives(found, [found]() { delete found; }) == nullptr); /* this one went */
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		bool ran = false;
		REQUIRE(mfd_tbar_slider_survives(nullptr, [&ran]() { ran = true; }) == nullptr && ran);
		/* destroyed by deleting its parent inside the step (as a dock torn down) */
		QWidget *holder = new QWidget(main_win.get());
		new QVBoxLayout(holder);
		SliderIgnoreClick *inside = make_tbar<SliderIgnoreClick>(holder);
		REQUIRE(mfd_tbar_slider_survives(inside, [holder]() { delete holder; }) == nullptr);
	}

	{ /* the base class itself passes (its meta-class is SliderIgnoreScroll) */
		auto main_win = make_main();
		SliderIgnoreScroll *s = make_tbar<SliderIgnoreScroll>(main_win.get());
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == s);
	}

	{ /* a Q_OBJECT subclass is refused: the meta-class name is compared as text, never inherits() */
		auto main_win = make_main();
		OtherTbar *s = make_tbar<OtherTbar>(main_win.get());
		REQUIRE(s->inherits("SliderIgnoreScroll"));
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		REQUIRE(!mfd_tbar_slider_passes(s, main_win.get()));
		REQUIRE(!mfd_tbar_slider_shape_passes(s, main_win.get()));
	}

	{ /* a plain QSlider of the right shape is refused: never written by shape alone */
		auto main_win = make_main();
		QSlider *s = make_tbar<QSlider>(main_win.get());
		REQUIRE(mfd_tbar_find_slider(main_win.get()) == nullptr);
		REQUIRE(!mfd_tbar_slider_passes(s, main_win.get()));
	}

	{ /* no main window */
		REQUIRE(mfd_tbar_find_slider(nullptr) == nullptr);
		REQUIRE(!mfd_tbar_slider_passes(nullptr, nullptr));
		REQUIRE(!mfd_tbar_slider_shape_passes(nullptr, nullptr));
	}

	std::printf("test-tbar-slider: PASS\n");
	return 0;
}

#include "test-tbar-slider.moc"
