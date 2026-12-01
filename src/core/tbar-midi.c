/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/tbar-midi.h"
#include <string.h>

void mfd_tbar_midi_decide_before(const struct mfd_tbar_midi_before *in, struct mfd_tbar_midi_decision *out)
{
	if (!out) {
		return;
	}
	memset(out, 0, sizeof(*out));
	if (!in) {
		out->step = MFD_TBAR_MIDI_DROP;
		return;
	}
	/* at most one release per throw, and no write after it */
	if (in->epoch <= in->last_released_epoch) {
		out->step = MFD_TBAR_MIDI_DROP;
		return;
	}
	if (!in->do_release && !in->throw_active && in->epoch < in->throw_epoch) {
		out->step = MFD_TBAR_MIDI_DROP;
		return;
	}
	const bool command = in->do_set || in->do_release;
	if (!in->slider_present) {
		out->step = MFD_TBAR_MIDI_NO_SLIDER;
		out->hand_off = command;
		return;
	}
	if (!in->slider_drivable) {
		out->step = MFD_TBAR_MIDI_SLIDER_OFF;
		out->hand_off = command;
		return;
	}
	out->step = MFD_TBAR_MIDI_GO;
}

bool mfd_tbar_midi_may_go_on(const struct mfd_tbar_midi_after *in)
{
	return in && in->slider_alive && in->same_slider && in->shape_passes && in->drivable && in->studio_mode &&
	       in->output0;
}

static void released(struct mfd_tbar_midi_ui_state *st, uint64_t epoch)
{
	if (epoch > st->last_released_epoch) {
		st->last_released_epoch = epoch;
	}
}

void mfd_tbar_midi_leave_to_operator(struct mfd_tbar_midi_ui_state *st, uint64_t epoch)
{
	if (!st) {
		return;
	}
	st->throw_active = false;
	st->awaiting_stop = false;
	st->parked = false;
	released(st, epoch);
}

void mfd_tbar_midi_mark_released(struct mfd_tbar_midi_ui_state *st, uint64_t epoch)
{
	if (!st) {
		return;
	}
	st->throw_active = false;
	released(st, epoch);
}

bool mfd_tbar_midi_reresolve_due(uint64_t now_ns, uint64_t last_ns, bool queued, uint64_t gap_ns, uint64_t expiry_ns)
{
	if (last_ns == 0 || now_ns < last_ns) {
		return true;
	}
	const uint64_t since = now_ns - last_ns;
	return since >= gap_ns && (!queued || since >= expiry_ns);
}

uint64_t mfd_tbar_midi_reresolve_pack(uint64_t last_ns, bool queued)
{
	return (last_ns & ~1ULL) | (queued ? 1ULL : 0ULL);
}

uint64_t mfd_tbar_midi_reresolve_last(uint64_t state)
{
	return state & ~1ULL;
}

bool mfd_tbar_midi_reresolve_queued(uint64_t state)
{
	return (state & 1ULL) != 0;
}

bool mfd_tbar_midi_relook_wanted(bool studio_mode, bool slider_found, uint64_t now_ns, uint64_t state, uint64_t gap_ns,
				 uint64_t expiry_ns)
{
	return studio_mode && !slider_found &&
	       mfd_tbar_midi_reresolve_due(now_ns, mfd_tbar_midi_reresolve_last(state),
					   mfd_tbar_midi_reresolve_queued(state), gap_ns, expiry_ns);
}

bool mfd_tbar_midi_refused_throw_left(bool throw_active, bool parked_same_epoch, uint64_t throw_epoch_now,
				      uint64_t refused_epoch)
{
	return (throw_active || parked_same_epoch) && throw_epoch_now == refused_epoch;
}

bool mfd_tbar_midi_refusal_hands_off(bool throw_active, bool slider_now, uint64_t throw_epoch_now,
				     uint64_t refused_epoch)
{
	return throw_active && !slider_now && throw_epoch_now == refused_epoch;
}

bool mfd_tbar_midi_engine_reset_applies(bool throw_active_now, uint64_t throw_epoch_now, uint64_t queued_epoch)
{
	return !throw_active_now && throw_epoch_now <= queued_epoch;
}
