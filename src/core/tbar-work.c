/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/tbar-work.h"
#include <stdio.h>
#include <string.h>

void mfd_tbar_record_init(struct mfd_tbar_record *r)
{
	if (r) {
		memset(r, 0, sizeof(*r));
	}
}

void mfd_tbar_record_end(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	if (!r || !r->open) {
		return;
	}
	r->open = false;
	r->name[0] = '\0';
	r->source = NULL;
	if (h && h->unwatch) {
		h->unwatch(h->ctx);
	}
}

void mfd_tbar_record_on_value_changed(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	if (r && !r->own_write) {
		mfd_tbar_record_end(r, h);
	}
}

void mfd_tbar_record_on_slider_released(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	mfd_tbar_record_end(r, h);
}

void mfd_tbar_record_on_midi_write(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	mfd_tbar_record_end(r, h);
}

static void record_open(struct mfd_tbar_record *r, const struct mfd_tbar_host *h, const char *name, const void *source)
{
	mfd_tbar_record_end(r, h);
	snprintf(r->name, sizeof(r->name), "%s", name);
	r->source = source;
	r->open = true;
	h->watch(h->ctx, source);
}

static bool record_names(const struct mfd_tbar_record *r, const struct mfd_tbar_host *h, const char *name)
{
	return r->open && !h->watch_fired(h->ctx) && strcmp(r->name, name) == 0;
}

/* The checks of 3.3's last row, made at every request: the record ends when the slider is at 0, output 0 holds
 * another source or is not active, or one of its transition's signals came. */
static void record_check(struct mfd_tbar_record *r, const struct mfd_tbar_host *h, const struct mfd_tbar_out0 *o,
			 int value)
{
	if (!r->open) {
		return;
	}
	if (h->watch_fired(h->ctx) || value == 0 || !o->present || o->source != r->source || !o->active) {
		mfd_tbar_record_end(r, h);
	}
}

static void fill_state(struct mfd_tbar_answer *a, const struct mfd_tbar_record *r, const struct mfd_tbar_out0 *o)
{
	a->has_state = true;
	snprintf(a->throw_name, sizeof(a->throw_name), "%s", r->open ? r->name : "");
	const bool transition = o->present && o->is_transition;
	a->active = transition && o->active;
	a->cursor = transition ? o->cursor : 0.0f;
	if (!(a->cursor >= 0.0f)) {
		a->cursor = 0.0f;
	} else if (a->cursor > 1.0f) {
		a->cursor = 1.0f;
	}
}

static void refresh_state(struct mfd_tbar_answer *a, const struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);
	fill_state(a, r, &o);
}

/*
 * After every call into OBS (3.4): OBS calls other plugins from inside setValue, obs_frontend_set_tbar_position and
 * obs_frontend_release_tbar, and one of them could do anything. The slider must still be alive and still pass 3.5,
 * the requests not closed, Studio Mode on, the slider at the value this job set, and the record (when it must be
 * open) open with the same name. Any miss: tbar_unconfirmed, and the job makes no further call.
 */
static bool recheck(const struct mfd_tbar_host *h, const struct mfd_tbar_record *r, int expected,
		    const char *record_name)
{
	if (!h->slider_still_ok(h->ctx) || h->closed(h->ctx) || !h->studio_mode(h->ctx)) {
		return false;
	}
	if (h->slider_value(h->ctx) != expected) {
		return false;
	}
	return !record_name || record_names(r, h, record_name);
}

static void own_write(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, int value, bool block_signals)
{
	r->own_write = true;
	h->slider_write(h->ctx, value, block_signals);
	r->own_write = false;
}

static void unconfirmed(struct mfd_tbar_answer *a, const struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	a->status = MFD_TBAR_UNCONFIRMED;
	/* the state is read once more, with no call that writes */
	if (h->slider_still_ok(h->ctx)) {
		a->has_tick = true;
		a->tick = h->slider_value(h->ctx);
	}
	refresh_state(a, r, h);
}

static void work_move(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		      struct mfd_tbar_answer *a, const struct mfd_tbar_out0 *o)
{
	/* 5. "moved" before "busy" (A3.1) */
	const int value = h->slider_value(h->ctx);
	if (value != req->from) {
		a->status = MFD_TBAR_MOVED;
		a->has_actual = true;
		a->actual = value;
		return;
	}
	/* 6. the MIDI path's throw */
	if (h->midi_throw_active(h->ctx)) {
		a->status = MFD_TBAR_BUSY;
		return;
	}
	/* 7. someone else blocked the slider's signals: OBS would not hear the write */
	if (h->slider_signals_blocked(h->ctx)) {
		a->status = MFD_TBAR_BUSY;
		return;
	}

	const void *source_before = o->source;
	if (req->from > 0) {
		/* 8. name the open record, or take over a throw someone else opened when none is open */
		if (r->open) {
			if (!record_names(r, h, req->throw_name)) {
				a->status = MFD_TBAR_NO_THROW;
				return;
			}
		} else if (o->active) {
			record_open(r, h, req->throw_name, o->source);
			fill_state(a, r, o);
		} else {
			a->status = MFD_TBAR_NO_THROW;
			return;
		}
	} else {
		/* 9. from 0: nothing may be running (a Fade, a Cut, an audio tail), no MIDI command parked */
		if (o->active || h->midi_parked(h->ctx)) {
			a->status = MFD_TBAR_BUSY;
			return;
		}
		if (h->preview_is_program(h->ctx)) {
			a->status = MFD_TBAR_NO_START;
			return;
		}
	}

	/* 10. the write: a plain setValue, signals not blocked, as a hand would move it (A1.2) */
	own_write(h, r, req->to, false);
	if (!recheck(h, r, req->to, req->from > 0 ? req->throw_name : NULL)) {
		unconfirmed(a, r, h);
		return;
	}

	if (req->from == 0) {
		/* 11. did OBS start? */
		struct mfd_tbar_out0 after;
		memset(&after, 0, sizeof(after));
		h->output0(h->ctx, &after);
		if (!after.present || !after.is_transition || !after.active) {
			/* undo in the same job: slider back to 0 with its signals blocked, then OBS's own cancel */
			own_write(h, r, 0, true);
			if (!recheck(h, r, 0, NULL)) {
				unconfirmed(a, r, h);
				return;
			}
			h->release_tbar(h->ctx);
			if (!recheck(h, r, 0, NULL)) {
				unconfirmed(a, r, h);
				return;
			}
			a->status = MFD_TBAR_NO_START;
			refresh_state(a, r, h);
			return;
		}
		/* 12. OBS swapped in a scene's own transition and gave the position to the old one: once more */
		if (after.source != source_before) {
			h->set_tbar_position(h->ctx, req->to);
			if (!recheck(h, r, req->to, NULL)) {
				unconfirmed(a, r, h);
				return;
			}
			memset(&after, 0, sizeof(after));
			h->output0(h->ctx, &after);
			if (!after.present || !after.is_transition) {
				unconfirmed(a, r, h);
				return;
			}
		}
		record_open(r, h, req->throw_name, after.source);
	}

	/* 13. */
	a->status = MFD_TBAR_OK;
	a->has_tick = true;
	a->tick = h->slider_value(h->ctx);
	refresh_state(a, r, h);
}

static void work_release(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
			 struct mfd_tbar_answer *a, const struct mfd_tbar_out0 *o)
{
	/* 5. `from` is never 0 */
	const int value = h->slider_value(h->ctx);
	if (value != req->from) {
		a->status = MFD_TBAR_MOVED;
		a->has_actual = true;
		a->actual = value;
		return;
	}
	/* 6. */
	if (h->midi_throw_active(h->ctx)) {
		a->status = MFD_TBAR_BUSY;
		return;
	}
	/* 7. the record open with this name, its transition on output 0 and active */
	if (!record_names(r, h, req->throw_name) || o->source != r->source || !o->active) {
		a->status = MFD_TBAR_NO_THROW;
		return;
	}
	/* 8. into the named zone first; then the re-check includes the zone */
	if (!mfd_tbar_in_end_zone(value, req->end)) {
		const int target = req->end == MFD_TBAR_END_TAKE ? MFD_TBAR_MAX_TICK : 1;
		own_write(h, r, target, false);
		if (!recheck(h, r, target, req->throw_name) ||
		    !mfd_tbar_in_end_zone(h->slider_value(h->ctx), req->end)) {
			unconfirmed(a, r, h);
			return;
		}
	}
	/* 9. OBS's release: on OBS's thread TBarReleased runs at once, ends the transition or cancels it, and parks
	 * the slider at 0 */
	h->release_tbar(h->ctx);
	mfd_tbar_record_end(r, h);
	if (!recheck(h, r, 0, NULL)) {
		unconfirmed(a, r, h);
		return;
	}
	a->status = MFD_TBAR_OK;
	a->has_tick = true;
	a->tick = h->slider_value(h->ctx);
	refresh_state(a, r, h);
}

void mfd_tbar_work(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		   struct mfd_tbar_answer *a)
{
	if (!h || !r || !req || !a) {
		return;
	}
	const uint64_t epoch = a->epoch;
	memset(a, 0, sizeof(*a));
	a->epoch = epoch;

	if (h->closed(h->ctx)) {
		a->status = MFD_TBAR_SHUTTING_DOWN;
		return;
	}

	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);

	/* 1. */
	if (!h->studio_mode(h->ctx)) {
		mfd_tbar_record_end(r, h);
		a->status = MFD_TBAR_NO_STUDIO_MODE;
		fill_state(a, r, &o);
		return;
	}
	/* 2. output 0 missing or not a transition (OBS changing collection, or closing) */
	if (!o.present || !o.is_transition) {
		mfd_tbar_record_end(r, h);
		a->status = MFD_TBAR_BUSY;
		fill_state(a, r, &o);
		return;
	}
	/* 3. */
	if (!h->slider_find(h->ctx)) {
		mfd_tbar_record_end(r, h);
		a->status = MFD_TBAR_NO_SLIDER;
		fill_state(a, r, &o);
		return;
	}
	record_check(r, h, &o, h->slider_value(h->ctx));
	fill_state(a, r, &o);

	switch (req->kind) {
	case MFD_TBAR_READ:
		/* 4. */
		a->status = MFD_TBAR_OK;
		a->has_tick = true;
		a->tick = h->slider_value(h->ctx);
		a->max = h->slider_max(h->ctx);
		break;
	case MFD_TBAR_MOVE:
		work_move(h, r, req, a, &o);
		break;
	case MFD_TBAR_RELEASE:
		work_release(h, r, req, a, &o);
		break;
	default:
		a->status = MFD_TBAR_INVALID_PARAMETER;
		break;
	}
}
