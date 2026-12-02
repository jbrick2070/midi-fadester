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
	const struct mfd_tbar_midi_after ok = {true, true, true, true, true, true};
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
	a = ok;
	a.output0 = false; /* OBS emptied output 0 during the set (a collection change, or exit) */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	REQUIRE(!mfd_tbar_midi_may_go_on(NULL));
	/* Codex round 10: output 0's reference is let go before the slider is read, so a slider that releasing it
	 * destroyed or disabled is read as such, and the step does not go on */
	a = ok;
	a.output0 = true;
	a.slider_alive = a.same_slider = a.shape_passes = a.drivable = false; /* destroyed by the release */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
	a = ok;
	a.drivable = false; /* disabled by the release */
	REQUIRE(!mfd_tbar_midi_may_go_on(&a));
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

/*
 * A MIDI throw on OBS's thread, played as obs/mfd-tbar.cpp plays it: decide, write, look at the slider after the
 * write, hand off or release; then the throw's later commands and the queued engine reset. `after` is what the slider
 * check finds after the write. Returns what happened: 'R' released, 'W' written (no release asked), 'H' handed to the
 * operator, 'D' dropped, '-' nothing.
 */
struct model {
	struct mfd_tbar_midi_ui_state ui;
	uint64_t throw_epoch; /* the engine's */
	int writes, releases, hand_offs;
};

static char play(struct model *m, uint64_t epoch, bool do_set, bool do_release, bool slider_ok_before,
		 const struct mfd_tbar_midi_after *after)
{
	struct mfd_tbar_midi_before in;
	memset(&in, 0, sizeof(in));
	in.epoch = epoch;
	in.last_released_epoch = m->ui.last_released_epoch;
	in.throw_epoch = m->throw_epoch;
	in.do_set = do_set;
	in.do_release = do_release;
	in.throw_active = m->ui.throw_active;
	in.slider_present = true;
	in.slider_drivable = slider_ok_before;
	struct mfd_tbar_midi_decision d;
	mfd_tbar_midi_decide_before(&in, &d);
	if (d.hand_off) {
		mfd_tbar_midi_leave_to_operator(&m->ui, epoch);
		++m->hand_offs;
		return 'H';
	}
	if (d.step != MFD_TBAR_MIDI_GO) {
		return d.step == MFD_TBAR_MIDI_DROP ? 'D' : '-';
	}
	if (do_set) {
		m->ui.throw_active = true;
		++m->writes;
		if (!mfd_tbar_midi_may_go_on(after)) {
			mfd_tbar_midi_leave_to_operator(&m->ui, epoch);
			++m->hand_offs;
			return 'H';
		}
	}
	if (do_release) {
		mfd_tbar_midi_mark_released(&m->ui, epoch);
		++m->releases;
		return 'R';
	}
	return do_set ? 'W' : '-';
}

static int test_sequences(void)
{
	const struct mfd_tbar_midi_after ok = {true, true, true, true, true, true};
	struct mfd_tbar_midi_after replaced = ok;
	replaced.same_slider = false;
	struct mfd_tbar_midi_after gone = ok;
	gone.slider_alive = gone.same_slider = gone.shape_passes = gone.drivable = false;
	struct mfd_tbar_midi_after off = ok;
	off.drivable = false;

	/* a whole throw: writes, then write-and-release; a late command of it is dropped */
	struct model m;
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 5;
	REQUIRE(play(&m, 5, true, false, true, &ok) == 'W');
	REQUIRE(play(&m, 5, true, false, true, &ok) == 'W');
	REQUIRE(play(&m, 5, true, true, true, &ok) == 'R' && m.releases == 1 && !m.ui.throw_active);
	REQUIRE(play(&m, 5, true, true, true, &ok) == 'D' && m.releases == 1);

	/* the slider replaced inside a write-and-release's set: no release; the throw is the operator's, its later
	 * commands are dropped (also once a good slider is back), and the queued engine reset applies */
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 6;
	REQUIRE(play(&m, 6, true, false, true, &ok) == 'W');
	REQUIRE(play(&m, 6, true, true, true, &replaced) == 'H' && m.releases == 0);
	REQUIRE(!m.ui.throw_active && m.ui.last_released_epoch == 6);
	REQUIRE(play(&m, 6, false, true, true, &ok) == 'D' && m.releases == 0);
	REQUIRE(play(&m, 6, true, false, true, &ok) == 'D' && m.writes == 2);
	REQUIRE(mfd_tbar_midi_engine_reset_applies(m.ui.throw_active, m.throw_epoch, 6));
	/* the engine let go of the latch: the next throw (epoch 7) goes on, and a reset queued for 6 leaves it alone */
	m.throw_epoch = 7;
	REQUIRE(!mfd_tbar_midi_engine_reset_applies(m.ui.throw_active, m.throw_epoch, 6));
	REQUIRE(play(&m, 7, true, false, true, &ok) == 'W');
	REQUIRE(!mfd_tbar_midi_engine_reset_applies(m.ui.throw_active, m.throw_epoch, 6));
	REQUIRE(play(&m, 7, true, true, true, &ok) == 'R' && m.releases == 1);

	/* destroyed during a set with no release asked: handed off, the release that follows is dropped */
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 8;
	REQUIRE(play(&m, 8, true, false, true, &gone) == 'H');
	REQUIRE(play(&m, 8, false, true, true, &ok) == 'D' && m.releases == 0);

	/* disabled during the set, enabled again before the release: still dropped (the throw was handed off) */
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 9;
	REQUIRE(play(&m, 9, true, false, true, &off) == 'H');
	REQUIRE(play(&m, 9, true, true, true, &ok) == 'D');

	/* disabled before a command: nothing written, handed off, no release later */
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 10;
	REQUIRE(play(&m, 10, true, false, true, &ok) == 'W');
	REQUIRE(play(&m, 10, true, true, false, &ok) == 'H' && m.writes == 1 && m.releases == 0);
	REQUIRE(play(&m, 10, true, true, true, &ok) == 'D');

	/* the released epoch never goes back */
	struct mfd_tbar_midi_ui_state st;
	memset(&st, 0, sizeof(st));
	mfd_tbar_midi_mark_released(&st, 5);
	mfd_tbar_midi_mark_released(&st, 4);
	REQUIRE(st.last_released_epoch == 5);
	mfd_tbar_midi_leave_to_operator(&st, 3);
	REQUIRE(st.last_released_epoch == 5);
	st.throw_active = st.awaiting_stop = st.parked = true;
	mfd_tbar_midi_leave_to_operator(&st, 6);
	REQUIRE(!st.throw_active && !st.awaiting_stop && !st.parked && st.last_released_epoch == 6);
	mfd_tbar_midi_leave_to_operator(NULL, 1);
	mfd_tbar_midi_mark_released(NULL, 1);
	return 0;
}

/* The refused MIDI path asks OBS's thread to look for the slider again: at once the first time, then at most one
 * request queued and one per gap, so an ambiguity that goes away is noticed without a request every video frame */
static int test_reresolve_rate(void)
{
	const uint64_t gap = 250, expiry = 2000;
	REQUIRE(mfd_tbar_midi_reresolve_due(1000, 0, false, gap, expiry));     /* never asked: at once */
	REQUIRE(!mfd_tbar_midi_reresolve_due(1100, 1000, false, gap, expiry)); /* too soon */
	REQUIRE(mfd_tbar_midi_reresolve_due(1250, 1000, false, gap, expiry));  /* a gap later */
	REQUIRE(!mfd_tbar_midi_reresolve_due(1250, 1000, true, gap, expiry));  /* one still queued */
	REQUIRE(!mfd_tbar_midi_reresolve_due(2999, 1000, true, gap, expiry));
	REQUIRE(mfd_tbar_midi_reresolve_due(3000, 1000, true, gap, expiry)); /* queued but never run: expired */
	REQUIRE(mfd_tbar_midi_reresolve_due(500, 1000, true, gap,
					    expiry)); /* a clock that went back does not block it */
	/* a refused command every 16 ms for one second asks at most five times */
	uint64_t last = 0;
	int asked = 0;
	for (uint64_t t = 16; t <= 1000; t += 16) {
		if (mfd_tbar_midi_reresolve_due(t, last, false, gap, expiry)) {
			last = t;
			++asked;
		}
	}
	REQUIRE(asked >= 3 && asked <= 5);
	return 0;
}

/* Codex round 8: a T-bar request's walk found the slider missing or ambiguous during a MIDI throw, so the engine
 * refuses the throw's next command before it reaches OBS's thread. The look that refusal asks for hands the throw to
 * the operator when there is still no slider and the refused throw is still the one under way there; otherwise it
 * changes nothing. */
static int test_refusal_hands_off(void)
{
	/* MIDI throw 5 under way, the request's walk cleared the slider, the look found none: handed off */
	REQUIRE(mfd_tbar_midi_refusal_hands_off(true, false, 5, 5));
	/* the look found the one slider again (the duplicate went away): the throw goes on */
	REQUIRE(!mfd_tbar_midi_refusal_hands_off(true, true, 5, 5));
	/* no MIDI throw under way on OBS's thread: nothing to hand off */
	REQUIRE(!mfd_tbar_midi_refusal_hands_off(false, false, 5, 5));
	/* a newer throw since the refusal: left alone */
	REQUIRE(!mfd_tbar_midi_refusal_hands_off(true, false, 6, 5));

	/* played through: throw 5 writes, the slider is invalidated, the refusal's look hands it off, and the throw's
	 * later commands are dropped until the next throw */
	struct model m;
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 5;
	const struct mfd_tbar_midi_after ok = {true, true, true, true, true, true};
	REQUIRE(play(&m, 5, true, false, true, &ok) == 'W' && m.ui.throw_active);
	if (mfd_tbar_midi_refusal_hands_off(m.ui.throw_active, false, m.throw_epoch, 5)) {
		mfd_tbar_midi_leave_to_operator(&m.ui, 5);
	}
	REQUIRE(!m.ui.throw_active && m.ui.last_released_epoch == 5);
	REQUIRE(play(&m, 5, true, true, true, &ok) == 'D' && m.releases == 0);
	m.throw_epoch = 6;
	REQUIRE(play(&m, 6, true, false, true, &ok) == 'W');
	return 0;
}

/* Sonnet round 9: with the strip made unavailable by a recorded T-bar error, nothing calls the driver, so the engine's
 * tick keeps asking for a look while Studio Mode is on and no slider is recognised (obs/mfd-tbar.cpp,
 * slider_relook_wanted), paced by the same rule: the duplicate going away is noticed within one gap, and nothing is
 * asked once the slider is found or Studio Mode is off. Here each look runs at once (queued, then done). */
static int test_relook_while_missing(void)
{
	const uint64_t gap = 250, expiry = 2000;
	/* the packed state: the time and the queued bit, together */
	uint64_t state = mfd_tbar_midi_reresolve_pack(1001, true);
	REQUIRE(mfd_tbar_midi_reresolve_last(state) == 1000 && mfd_tbar_midi_reresolve_queued(state));
	REQUIRE(!mfd_tbar_midi_reresolve_queued(mfd_tbar_midi_reresolve_pack(1000, false)));
	/* never with Studio Mode off, nor with the slider found */
	REQUIRE(mfd_tbar_midi_relook_wanted(true, false, 5000, 0, gap, expiry));
	REQUIRE(!mfd_tbar_midi_relook_wanted(false, false, 5000, 0, gap, expiry));
	REQUIRE(!mfd_tbar_midi_relook_wanted(true, true, 5000, 0, gap, expiry));
	/* a queued look blocks the next until it expires */
	state = mfd_tbar_midi_reresolve_pack(1000, true);
	REQUIRE(!mfd_tbar_midi_relook_wanted(true, false, 1500, state, gap, expiry));
	REQUIRE(mfd_tbar_midi_relook_wanted(true, false, 3000, state, gap, expiry));

	/* played as the tick plays it: a look is asked for (claimed: the time stored, queued), runs at once (queued
	 * cleared); the duplicate goes away at 1.5 s; Studio Mode goes off at 2.5 s and comes back missing at 2.8 s */
	state = 0;
	int looks = 0, looks_after_found = 0, looks_studio_off = 0;
	bool found = false, studio = true;
	for (uint64_t t = 16; t <= 3200; t += 16) {
		if (t >= 1500 && t < 2000) {
			found = true;
		}
		if (t >= 2000) {
			found = false; /* lost again */
		}
		studio = t < 2500 || t >= 2800;
		if (mfd_tbar_midi_relook_wanted(studio, found, t, state, gap, expiry)) {
			state = mfd_tbar_midi_reresolve_pack(t, true);  /* claimed */
			state = mfd_tbar_midi_reresolve_pack(t, false); /* the look ran */
			++looks;
			if (found) {
				++looks_after_found;
			}
			if (!studio) {
				++looks_studio_off;
			}
		}
	}
	REQUIRE(looks_after_found == 0 && looks_studio_off == 0);
	REQUIRE(looks >= 8 && looks <= 12); /* about one per gap while missing in Studio Mode */
	return 0;
}

/* agy round 9: a driver refusal for lack of a slider gives the engine's throw up at once, so OBS's thread lets the
 * refused throw go too, whether or not the slider is back by then, and also a command of it still parked */
static int test_refused_throw_left(void)
{
	REQUIRE(mfd_tbar_midi_refused_throw_left(true, false, 5, 5));   /* under way */
	REQUIRE(mfd_tbar_midi_refused_throw_left(false, true, 5, 5));   /* only parked */
	REQUIRE(!mfd_tbar_midi_refused_throw_left(false, false, 5, 5)); /* nothing of it left on OBS's thread */
	REQUIRE(!mfd_tbar_midi_refused_throw_left(true, false, 6, 5));  /* a newer throw under way there: left alone */
	/* agy round 11: the throw under way on OBS's thread is judged by its own epoch, not the engine's current one:
	 * the engine moved on (the strip was edited and let go of its latch) while OBS's thread still has throw 5 under
	 * way, or a command of 5 parked: both are let go */
	REQUIRE(mfd_tbar_midi_refused_throw_left(true, false, 5, 5));
	REQUIRE(mfd_tbar_midi_refused_throw_left(false, true, 6, 5));
	REQUIRE(mfd_tbar_midi_refusal_hands_off(true, false, 5, 5));
	REQUIRE(!mfd_tbar_midi_refusal_hands_off(true, false, 6, 5));
	/* played: throw 5 writes; the slider is lost and found again before OBS's thread gets to the hand-off; the
	 * throw is let go all the same (the engine already gave it up), and its later commands are dropped */
	struct model m;
	memset(&m, 0, sizeof(m));
	m.throw_epoch = 5;
	const struct mfd_tbar_midi_after ok = {true, true, true, true, true, true};
	REQUIRE(play(&m, 5, true, false, true, &ok) == 'W' && m.ui.throw_active);
	const bool slider_back = true;
	REQUIRE(!mfd_tbar_midi_refusal_hands_off(m.ui.throw_active, slider_back, m.throw_epoch, 5));
	REQUIRE(mfd_tbar_midi_refused_throw_left(m.ui.throw_active, false, m.throw_epoch, 5));
	mfd_tbar_midi_leave_to_operator(&m.ui, 5);
	REQUIRE(!m.ui.throw_active && !m.ui.parked);
	REQUIRE(play(&m, 5, true, false, true, &ok) == 'D');
	/* the engine starts the next throw (it let go of the latch): it goes on */
	m.throw_epoch = 6;
	REQUIRE(play(&m, 6, true, false, true, &ok) == 'W');
	return 0;
}

int main(void)
{
	REQUIRE(test_before() == 0);
	REQUIRE(test_after() == 0);
	REQUIRE(test_engine_reset() == 0);
	REQUIRE(test_sequences() == 0);
	REQUIRE(test_reresolve_rate() == 0);
	REQUIRE(test_refusal_hands_off() == 0);
	REQUIRE(test_relook_while_missing() == 0);
	REQUIRE(test_refused_throw_left() == 0);
	printf("test-tbar-midi: PASS\n");
	return 0;
}
