/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * The MIDI T-bar path's decisions on OBS's thread (obs/mfd-tbar.cpp, execute_tbar_on_ui_thread), as plain functions of
 * what it has read, so tests/test-tbar-midi.c can run every case. When in doubt nothing is written (T-bar design v7):
 * a throw that cannot go on is left to the operator, where it is.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the command finds before it writes. */
struct mfd_tbar_midi_before {
	uint64_t epoch;               /* the command's throw epoch */
	uint64_t last_released_epoch; /* the last epoch released on OBS's thread */
	uint64_t throw_epoch;         /* the engine's current throw epoch */
	bool do_set, do_release;
	bool throw_active;    /* a MIDI throw is under way on OBS's thread */
	bool slider_present;  /* the one T-bar slider is recognised */
	bool slider_drivable; /* ...and enabled */
};

enum mfd_tbar_midi_step {
	MFD_TBAR_MIDI_GO = 0,     /* go on to the write and/or the release */
	MFD_TBAR_MIDI_DROP,       /* stale: an epoch already released, or an old throw's move: nothing at all */
	MFD_TBAR_MIDI_NO_SLIDER,  /* no slider recognised: nothing written */
	MFD_TBAR_MIDI_SLIDER_OFF, /* the slider is disabled: nothing written */
};

struct mfd_tbar_midi_decision {
	enum mfd_tbar_midi_step step;
	bool hand_off; /* NO_SLIDER or SLIDER_OFF with a write or a release asked for: the throw is left to the operator */
};

/* In this order: an epoch already released -> DROP; a move (no release) of an older throw while none is under way ->
 * DROP; no slider -> NO_SLIDER; disabled -> SLIDER_OFF; else GO. */
void mfd_tbar_midi_decide_before(const struct mfd_tbar_midi_before *in, struct mfd_tbar_midi_decision *out);

/* After the write (OBS's T-bar code has told other plugins, and any of them may have acted) and before anything more:
 * the slider written to. */
struct mfd_tbar_midi_after {
	bool slider_alive; /* the slider written to still exists */
	bool same_slider;  /* ...and is still the one cached as OBS's T-bar */
	bool shape_passes; /* ...still under OBS's main window, with the class and shape */
	bool drivable;     /* ...and enabled */
	bool studio_mode;  /* Studio Mode is still on */
	bool output0;      /* output 0 still holds a source (OBS clears it while it changes collection or exits) */
};

/* Whether the command may go on (to its release, or end as written). False: the throw is left to the operator. */
bool mfd_tbar_midi_may_go_on(const struct mfd_tbar_midi_after *in);

/* Whether a look for the slider on OBS's thread may be asked for now: at least gap_ns since the last one was asked
 * for (the first one at once), and none queued, or the one queued asked for at least expiry_ns ago (its event was
 * dropped). A clock that went back does not block it. */
bool mfd_tbar_midi_reresolve_due(uint64_t now_ns, uint64_t last_ns, bool queued, uint64_t gap_ns, uint64_t expiry_ns);

/* The look's state in one atomic word (obs/mfd-tbar.cpp): when the last look was asked for (ns, the lowest bit
 * dropped) and whether it is still queued (the lowest bit), so one compare-exchange claims both. */
uint64_t mfd_tbar_midi_reresolve_pack(uint64_t last_ns, bool queued);
uint64_t mfd_tbar_midi_reresolve_last(uint64_t state);
bool mfd_tbar_midi_reresolve_queued(uint64_t state);

/* The engine's tick asks for a look while Studio Mode is on, no slider is recognised and a look is due by the packed
 * state (mfd_tbar_midi_reresolve_due); never with Studio Mode off or once the slider is found. */
bool mfd_tbar_midi_relook_wanted(bool studio_mode, bool slider_found, uint64_t now_ns, uint64_t state, uint64_t gap_ns,
				 uint64_t expiry_ns);

/* agy round 9: a driver refusal for lack of a slider gives the engine's throw up at once, so OBS's thread lets the
 * refused throw go too: the throw under way there is that epoch's (ui_throw_epoch, its own epoch on OBS's thread, not
 * the engine's current one, which may have moved on), or a command of that epoch is parked. Whether the slider is
 * back does not matter. */
bool mfd_tbar_midi_refused_throw_left(bool throw_active, bool parked_same_epoch, uint64_t ui_throw_epoch,
				      uint64_t refused_epoch);

/* After that look, on OBS's thread: the MIDI throw under way there is the refused one (its own epoch on OBS's thread,
 * ui_throw_epoch, is the refused epoch), and there is still no usable slider: it is left to the operator. */
bool mfd_tbar_midi_refusal_hands_off(bool throw_active, bool slider_now, uint64_t ui_throw_epoch,
				     uint64_t refused_epoch);

/* The MIDI path's own throw state on OBS's thread (obs/mfd-tbar.cpp keeps it in globals and passes it through these). */
struct mfd_tbar_midi_ui_state {
	bool throw_active;            /* a MIDI throw is under way */
	bool awaiting_stop;           /* released, waiting for OBS's transition to stop */
	bool parked;                  /* a command parked until a transition ends */
	uint64_t last_released_epoch; /* never goes back */
};

/* A throw left to the operator: not under way, nothing waited for or parked, and its epoch counts as released (no
 * later command of it writes or releases). */
void mfd_tbar_midi_leave_to_operator(struct mfd_tbar_midi_ui_state *st, uint64_t epoch);

/* OBS's release ran for this epoch: no longer under way, and the epoch counts as released. */
void mfd_tbar_midi_mark_released(struct mfd_tbar_midi_ui_state *st, uint64_t epoch);

/* A queued engine reset (queued when a throw was left to the operator, or output 0 was empty) still applies: no MIDI
 * throw has started on OBS's thread since, and the engine has not let go of its latch for a newer throw (that raised
 * the throw epoch past the queued one). */
bool mfd_tbar_midi_engine_reset_applies(bool throw_active_now, uint64_t throw_epoch_now, uint64_t queued_epoch);

#ifdef __cplusplus
}
#endif
