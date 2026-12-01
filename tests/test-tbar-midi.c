/*
 * Midi Fadester — test-tbar-midi
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The MIDI T-bar path's decisions on OBS's thread (core/tbar-midi.h, used by obs/mfd-tbar.cpp's
 * execute_tbar_on_ui_thread): a stale command does nothing; no slider, or a disabled one, writes nothing and leaves a
 * throw under way to the operator; after the write the slider must still be the one written to (alive, still the
 * cached one, OBS's T-bar by shape, enabled, Studio Mode on), else the release still to come is left to the operator;
 * and a queued engine reset leaves a newer throw alone.
 */

#include "core/tbar-midi.h"

#include <stdio.h>
#include <string.h>

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

/* a command of throw 5, with the slider there and enabled, nothing released yet */
static struct mfd_tbar_midi_before base(bool do_set, bool do_release)
{
	struct mfd_tbar_midi_before in;
	memset(&in, 0, sizeof(in));
	in.epoch = 5;
	in.last_released_epoch = 4;
	in.throw_epoch = 5;
	in.do_set = do_set;
	in.do_release = do_release;
	in.throw_active = true;
	in.slider_present = true;
	in.slider_drivable = true;
	return in;
}

static struct mfd_tbar_midi_decision decide(const struct mfd_tbar_midi_before *in)
{
	struct mfd_tbar_midi_decision d;
	mfd_tbar_midi_decide_before(in, &d);
	return d;
}

static int test_before(void)
{
	/* write and release, write only, release only: go on */
	struct mfd_tbar_midi_before in = base(true, true);
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_GO && !decide(&in).hand_off);
	in = base(true, false);
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_GO);
	in = base(false, true);
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_GO);

	/* stale: the throw's epoch already released (a second release, or a write after it) */
	in = base(true, false);
	in.last_released_epoch = 5;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_DROP && !decide(&in).hand_off);
	in = base(false, true);
	in.last_released_epoch = 6;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_DROP);
	/* stale even with no slider: dropped before anything is handed off */
	in.slider_present = in.slider_drivable = false;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_DROP && !decide(&in).hand_off);

	/* an older throw's move while none is under way: dropped; its release still counts */
	in = base(true, false);
	in.throw_active = false;
	in.throw_epoch = 6;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_DROP);
	in.do_release = true;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_GO);
	in = base(true, false);
	in.throw_epoch = 6; /* under way: goes on */
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_GO);

	/* no slider: nothing written; a throw's write or release is handed to the operator */
	in = base(true, true);
	in.slider_present = in.slider_drivable = false;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_NO_SLIDER && decide(&in).hand_off);
	in.do_set = false;
	REQUIRE(decide(&in).hand_off);
	in.do_release = false; /* no command: nothing to hand off */
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_NO_SLIDER && !decide(&in).hand_off);

	/* disabled: the same */
	in = base(true, false);
	in.slider_drivable = false;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_SLIDER_OFF && decide(&in).hand_off);
	in = base(false, true);
	in.slider_drivable = false;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_SLIDER_OFF && decide(&in).hand_off);

	/* enabled again: goes on */
	in.slider_drivable = true;
	REQUIRE(decide(&in).step == MFD_TBAR_MIDI_GO);

	struct mfd_tbar_midi_decision d;
	mfd_tbar_midi_decide_before(NULL, &d);
	REQUIRE(d.step == MFD_TBAR_MIDI_DROP && !d.hand_off);
	mfd_tbar_midi_decide_before(&in, NULL); /* no crash */
	return 0;
}

static int test_after(void)
{
	const struct mfd_tbar_midi_after ok = {true, true, true, true, true};
	REQUIRE(mfd_tbar_midi_may_go_on(&ok));
	struct mfd_tbar_midi_after a = ok;
	a.slider_alive = false; /* destroyed during the set */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	a = ok;
	a.same_slider = false; /* replaced during the set: another slider cached, enabled and of the right shape */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	a = ok;
	a.shape_passes = false; /* its range or class changed, or moved out of OBS's main window */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	a = ok;
	a.drivable = false; /* disabled during the set */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	a = ok;
	a.studio_mode = false; /* Studio Mode turned off during the set */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	REQUIRE(!mfd_tbar_midi_may_go_on(NULL));
	return 0;
}

static int test_engine_reset(void)
{
	/* the throw left to the operator is still the newest: the engine's throw ends */
	REQUIRE(mfd_tbar_midi_engine_reset_applies(false, 5, 5));
	/* a newer throw: its first command still queued (not active yet), but its epoch is higher: left alone */
	REQUIRE(!mfd_tbar_midi_engine_reset_applies(false, 6, 5));
	/* a newer throw already writing: left alone */
	REQUIRE(!mfd_tbar_midi_engine_reset_applies(true, 5, 5));
	REQUIRE(!mfd_tbar_midi_engine_reset_applies(true, 6, 5));
	return 0;
}

int main(void)
{
	REQUIRE(test_before() == 0);
	REQUIRE(test_after() == 0);
	REQUIRE(test_engine_reset() == 0);
	printf("test-tbar-midi: PASS\n");
	return 0;
}
