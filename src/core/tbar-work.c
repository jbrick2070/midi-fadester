/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/tbar-work.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mfd_tbar_record_init(struct mfd_tbar_record *r)
{
	if (r) {
		free(r->used);
		memset(r, 0, sizeof(*r));
	}
}

void mfd_tbar_record_free(struct mfd_tbar_record *r)
{
	if (r) {
		free(r->used);
		r->used = NULL;
		r->used_count = r->used_cap = 0;
	}
}

/* FNV-1a, 64 bits */
static uint64_t name_hash(const char *name)
{
	uint64_t h = 1469598103934665603ULL;
	for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
		h ^= *p;
		h *= 1099511628211ULL;
	}
	return h;
}

bool mfd_tbar_record_name_used(const struct mfd_tbar_record *r, const char *name)
{
	if (r->used_full) {
		return true; /* the list could not be kept: fail closed */
	}
	const uint64_t h = name_hash(name);
	for (size_t i = 0; i < r->used_count; ++i) {
		if (r->used[i] == h) {
			return true;
		}
	}
	return false;
}

static void remember_name(struct mfd_tbar_record *r, const char *name)
{
	if (mfd_tbar_record_name_used(r, name)) {
		return;
	}
	if (r->used_count == r->used_cap) {
		const size_t cap = r->used_cap ? r->used_cap * 2 : 64;
		uint64_t *grown = cap <= MFD_TBAR_USED_MAX ? realloc(r->used, cap * sizeof(*grown)) : NULL;
		if (!grown) {
			r->used_full = true;
			return;
		}
		r->used = grown;
		r->used_cap = cap;
	}
	r->used[r->used_count++] = name_hash(name);
}

/* Takes back a name just reserved (the last one added), when nothing was left on air under it */
static void unreserve_name(struct mfd_tbar_record *r, const char *name)
{
	if (r->used_count > 0 && r->used[r->used_count - 1] == name_hash(name)) {
		--r->used_count;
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
	r->slider_gen = 0;
	if (h && h->unwatch) {
		h->unwatch(h->ctx);
	}
}

void mfd_tbar_record_on_value_changed(struct mfd_tbar_record *r, const struct mfd_tbar_host *h, int value)
{
	if (!r) {
		return;
	}
	if (r->own_write && !r->own_seen && value == r->own_expected) {
		r->own_seen = true; /* the job's own write, once */
		return;
	}
	r->foreign_seen = true;
	mfd_tbar_record_end(r, h);
}

void mfd_tbar_record_on_slider_released(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	mfd_tbar_record_end(r, h);
}

void mfd_tbar_record_on_midi_write(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	mfd_tbar_record_end(r, h);
}

void mfd_tbar_record_on_transition_stopped(struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	if (!r || !r->open || !h) {
		return;
	}
	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);
	const bool sent_before_this_throw = o.present && o.is_transition && o.source == r->source && o.active &&
					    o.cursor < 1.0f && !h->watch_started(h->ctx) && !h->watch_stopped(h->ctx);
	if (!sent_before_this_throw) {
		mfd_tbar_record_end(r, h);
	}
}

void mfd_tbar_first_watch_reset(struct mfd_tbar_first_watch *w)
{
	if (w) {
		memset(w, 0, sizeof(*w));
	}
}

void mfd_tbar_first_watch_uncertain(struct mfd_tbar_first_watch *w)
{
	if (w) {
		w->uncertain = true;
	}
}

void mfd_tbar_first_watch_on_start(struct mfd_tbar_first_watch *w, const void *source)
{
	if (!w) {
		return;
	}
	if (w->starts == 0) {
		w->started = source;
	}
	if (w->starts < 2) {
		++w->starts; /* two is already too many */
	}
}

void mfd_tbar_first_watch_on_stop(struct mfd_tbar_first_watch *w, const void *source)
{
	if (w && w->starts > 0 && source == w->started) {
		w->stop_after_start = true;
	}
}

bool mfd_tbar_first_watch_one_start(const struct mfd_tbar_first_watch *w, const void *source)
{
	return w && !w->uncertain && w->starts == 1 && source && w->started == source && !w->stop_after_start;
}

bool mfd_tbar_first_watch_no_start(const struct mfd_tbar_first_watch *w)
{
	return w && !w->uncertain && w->starts == 0;
}

/* The generation of the slider this job works on (0 when the host has no such hook) */
static uint64_t current_slider(const struct mfd_tbar_host *h)
{
	return h->slider_generation ? h->slider_generation(h->ctx) : 0;
}

/* False when its transition could not be watched: then the record is not opened. */
static bool record_open(struct mfd_tbar_record *r, const struct mfd_tbar_host *h, const char *name, const void *source)
{
	mfd_tbar_record_end(r, h);
	snprintf(r->name, sizeof(r->name), "%s", name);
	r->source = source;
	r->slider_gen = current_slider(h);
	r->open = true;
	remember_name(r, name);
	h->watch(h->ctx, source);
	if (h->watch_started(h->ctx)) {
		mfd_tbar_record_end(r, h);
		return false;
	}
	return true;
}

static bool record_names(const struct mfd_tbar_record *r, const struct mfd_tbar_host *h, const char *name)
{
	return r->open && !h->watch_started(h->ctx) && !h->watch_stopped(h->ctx) && strcmp(r->name, name) == 0 &&
	       r->slider_gen == current_slider(h);
}

/* The checks of 3.3's last row, made at every request: the record ends when the slider is at 0, output 0 holds
 * another source or is not active, or its transition started or stopped since the record opened (the watch is
 * connected after the throw's own start, so what it hears is not this throw's beginning). */
static void record_check(struct mfd_tbar_record *r, const struct mfd_tbar_host *h, const struct mfd_tbar_out0 *o,
			 int value)
{
	if (!r->open) {
		return;
	}
	if (h->watch_started(h->ctx) || h->watch_stopped(h->ctx) || value == 0 || !o->present ||
	    o->source != r->source || !o->active || r->slider_gen != current_slider(h)) {
		mfd_tbar_record_end(r, h);
	}
}

/* Output 0 still holds `source`, a transition that is not running */
static bool output0_idle_on(const struct mfd_tbar_host *h, const void *source)
{
	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);
	return o.present && o.is_transition && o.source == source && !o.active;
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
 * After every call into OBS (3.4): OBS calls other plugins from inside setValue and obs_frontend_release_tbar, and one
 * of them could do anything; another thread can act during any call, the corrective position included. The slider must still be alive and still pass 3.5,
 * the requests not closed, Studio Mode on, the slider at the value this job set, and the record (when it must be
 * open) open with the same name. Any miss: tbar_unconfirmed, and the job makes no further call.
 */
static bool recheck(const struct mfd_tbar_host *h, const struct mfd_tbar_record *r, int expected,
		    const char *record_name)
{
	if (r->foreign_seen || !h->slider_still_ok(h->ctx) || h->closed(h->ctx) || !h->studio_mode(h->ctx)) {
		return false;
	}
	/* someone blocked the slider's signals during the call: OBS would not hear a further write, and its release would
	 * unblock them (the same reason a slider blocked at the start is refused) */
	if (h->slider_signals_blocked(h->ctx)) {
		return false;
	}
	/* the list of used names started over during the call: this job's epoch is no longer one that may act */
	if (h->job_fenced_out && h->job_fenced_out(h->ctx)) {
		return false;
	}
	/* the slider was replaced during the call (also before a first move's record opens) */
	if (current_slider(h) != r->job_slider_gen) {
		return false;
	}
	if (h->slider_value(h->ctx) != expected) {
		return false;
	}
	if (!record_name) {
		return true;
	}
	if (!record_names(r, h, record_name)) {
		return false;
	}
	/* the record's transition still on output 0 and running (3.3: checked whenever the record is used) */
	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);
	return o.present && o.is_transition && o.source == r->source && o.active;
}

static void own_write(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, int value, bool block_signals)
{
	r->own_write = true;
	r->own_expected = value;
	r->own_seen = block_signals; /* a write with signals blocked has no change of its own to hear */
	h->slider_write(h->ctx, value, block_signals);
	r->own_write = false;
}

/* Every miss of a re-check is one of the ways a throw ends (3.3): the record ends with it, so no later request (the
 * app's closer included) can act on it under its name. */
static void unconfirmed(struct mfd_tbar_answer *a, struct mfd_tbar_record *r, const struct mfd_tbar_host *h)
{
	mfd_tbar_record_end(r, h);
	a->status = MFD_TBAR_UNCONFIRMED;
	/* the state is read once more, with no call that writes */
	if (h->slider_still_ok(h->ctx)) {
		a->has_tick = true;
		a->tick = h->slider_value(h->ctx);
	}
	refresh_state(a, r, h);
}

static void move_write(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		       struct mfd_tbar_answer *a, const void *source_before);

/*
 * Just before the first write (or a release with nothing to write): the job's lookup, a record's end and the first
 * write's watch release sources and can run other code, which could have reparented or changed the slider, turned
 * Studio Mode off, or changed output 0, after the job looked. All of it is read again here: the requests open, Studio
 * Mode on, the job's slider still OBS's T-bar (identity, class, shape, place) and enabled, this job's epoch not fenced
 * out, the slider still at `from`, and output 0's transition as the step needs it (a move from 0: the same transition,
 * not running; else the record's transition running, named by the request). MFD_TBAR_OK, or the refusal: nothing was
 * written.
 */
static enum mfd_tbar_status pre_write(const struct mfd_tbar_host *h, const struct mfd_tbar_record *r,
				      const struct mfd_tbar_request *req, const void *source_before, int *actual)
{
	if (h->closed(h->ctx)) {
		return MFD_TBAR_SHUTTING_DOWN;
	}
	if (!h->studio_mode(h->ctx)) {
		return MFD_TBAR_NO_STUDIO_MODE;
	}
	if (!h->slider_still_ok(h->ctx) || current_slider(h) != r->job_slider_gen) {
		return MFD_TBAR_NO_SLIDER;
	}
	if (h->job_fenced_out && h->job_fenced_out(h->ctx)) {
		return MFD_TBAR_STALE;
	}
	const int value = h->slider_value(h->ctx);
	if (value != req->from || r->foreign_seen) {
		*actual = value; /* moved, or moved and back: someone else's hand */
		return MFD_TBAR_MOVED;
	}
	/* the step's own read-only checks, again: the MIDI path's throw, signals someone blocked, a parked command */
	if (h->midi_throw_active(h->ctx) || h->slider_signals_blocked(h->ctx)) {
		return MFD_TBAR_BUSY;
	}
	if (req->kind == MFD_TBAR_MOVE && req->from == 0 && h->midi_parked(h->ctx)) {
		return MFD_TBAR_BUSY;
	}
	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);
	if (!o.present || !o.is_transition) {
		return MFD_TBAR_BUSY;
	}
	if (req->kind == MFD_TBAR_MOVE && req->from == 0) {
		return (o.active || o.source != source_before) ? MFD_TBAR_BUSY : MFD_TBAR_OK;
	}
	return (record_names(r, h, req->throw_name) && o.source == r->source && o.active) ? MFD_TBAR_OK
											  : MFD_TBAR_NO_THROW;
}

/* A refusal from pre_write: nothing written; a record the step relied on ends (fail closed). */
static void refuse_before_write(struct mfd_tbar_answer *a, struct mfd_tbar_record *r, const struct mfd_tbar_host *h,
				enum mfd_tbar_status status, int actual)
{
	mfd_tbar_record_end(r, h);
	a->status = status;
	if (status == MFD_TBAR_MOVED) {
		a->has_actual = true;
		a->actual = actual;
	}
	/* tbar_stale and shutting_down carry no state (docs/SCRIPTING.md), also when they come in the middle of a job */
	if (status == MFD_TBAR_STALE || status == MFD_TBAR_SHUTTING_DOWN) {
		a->has_state = false;
		return;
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
		} else if (o->active && !mfd_tbar_record_name_used(r, req->throw_name)) {
			/* a throw someone else opened, under a new name; a throw that ended (a hand, the MIDI path, another
			 * transition) is not taken back under its old name */
			/* Codex round 15: once the takeover's record has opened, its name is spent, also when the record cannot be
			 * watched or the last checks refuse it: OBS can end the transition from its video or audio thread while
			 * the step checks, and a move sent later under the same name must not take over a throw the operator
			 * starts after that at the same tick */
			if (!record_open(r, h, req->throw_name, o->source)) {
				a->status = MFD_TBAR_NO_THROW; /* nothing written */
				return;
			}
			fill_state(a, r, o);
		} else {
			a->status = MFD_TBAR_NO_THROW;
			return;
		}
	} else {
		/* a new throw takes a new name: a name that was open before never opens again */
		if (mfd_tbar_record_name_used(r, req->throw_name)) {
			a->status = MFD_TBAR_NO_THROW;
			return;
		}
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

	if (req->from > 0) {
		move_write(h, r, req, a, source_before);
		return;
	}
	/* a first move: the watch hears every transition from before the write until the record opens */
	h->first_watch_begin(h->ctx);
	move_write(h, r, req, a, source_before);
	h->first_watch_end(h->ctx);
}

/* Steps 10 to 13 of a move */
static void move_write(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		       struct mfd_tbar_answer *a, const void *source_before)
{
	int actual = 0;
	const enum mfd_tbar_status ready = pre_write(h, r, req, source_before, &actual);
	if (ready != MFD_TBAR_OK) {
		refuse_before_write(a, r, h, ready, actual); /* a takeover's name stays spent (Codex round 15) */
		return;
	}
	if (req->from == 0) {
		/* Codex round 12: the name is used from the moment the write can start a transition, not only once the record
		 * opens: an answer that is not clean (tbar_unconfirmed) keeps it used, so a move sent earlier under it cannot
		 * take over a throw the operator started in its place. Taken back only when OBS cleanly did not start. */
		remember_name(r, req->throw_name);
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
		if (!after.present || !after.is_transition) {
			/* output 0 emptied or replaced by something that is not a transition: OBS's release would use it
			 * without a check, so nothing more is called */
			unconfirmed(a, r, h);
			return;
		}
		if (!after.active) {
			/* a transition that started and already stopped inside the write (a listener ended it) went on
			 * air: that is not "did not start", and OBS's cancel is not called on it */
			if (!h->first_watch_no_start(h->ctx)) {
				unconfirmed(a, r, h);
				return;
			}
			/* undo in the same job: slider back to 0 with its signals blocked, then OBS's own cancel */
			own_write(h, r, 0, true);
			/* OBS's cancel acts on whatever is on output 0 when it runs, and nothing in OBS 33 ties it to the
			 * transition checked here. So it runs only on exactly what was checked: no start heard (another
			 * thread), and output 0 still the same transition, not running. Anything else: no cancel, the T-bar
			 * is left to the operator (unconfirmed). The few instructions between this check and OBS's own read
			 * of output 0 remain (docs/SCRIPTING.md, TESTING.md L11). */
			if (!recheck(h, r, 0, NULL) || !h->first_watch_no_start(h->ctx) ||
			    !output0_idle_on(h, after.source)) {
				unconfirmed(a, r, h);
				return;
			}
			h->release_tbar(h->ctx);
			/* ...and one during the cancel leaves "did not start" unsure */
			if (!recheck(h, r, 0, NULL) || !h->first_watch_no_start(h->ctx)) {
				unconfirmed(a, r, h);
				return;
			}
			a->status = MFD_TBAR_NO_START;
			unreserve_name(
				r,
				req->throw_name); /* OBS started nothing and the slider is back: the app may send it again */
			refresh_state(a, r, h);
			return;
		}
		/* exactly the one start the write made, on the transition now there, before anything more is written to
		 * it: a listener that replaced it (on another transition too) gets no corrective position */
		if (!h->first_watch_one_start(h->ctx, after.source)) {
			unconfirmed(a, r, h);
			return;
		}
		/* 12. OBS swapped in a scene's own transition and gave the position to the old one: once more */
		if (after.source != source_before) {
			/* on the transition just checked, never on one another thread put there since */
			h->set_transition_time(h->ctx, after.source, req->to);
			if (!recheck(h, r, req->to, NULL)) {
				unconfirmed(a, r, h);
				return;
			}
			const void *swapped = after.source;
			memset(&after, 0, sizeof(after));
			h->output0(h->ctx, &after);
			if (!after.present || !after.is_transition || after.source != swapped || !after.active) {
				unconfirmed(a, r, h);
				return;
			}
		}
		/* and still so after the corrective position: a listener inside it that stopped the transition and started
		 * another (also on the same transition) leaves no throw to name */
		if (!h->first_watch_one_start(h->ctx, after.source)) {
			unconfirmed(a, r, h);
			return;
		}
		if (!record_open(r, h, req->throw_name, after.source)) {
			unconfirmed(a, r, h);
			return;
		}
		/* The two watches overlap: the first one is still listening while the record's is connected, so a stop
		 * or start in between (OBS's video or audio side, another thread) is heard by one of them. Both are read
		 * again now that the record's watch is in place. */
		if (!h->first_watch_one_start(h->ctx, after.source) || h->watch_started(h->ctx) ||
		    h->watch_stopped(h->ctx)) {
			unconfirmed(a, r, h);
			return;
		}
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
	/* someone else blocked the slider's signals: OBS would not hear the write, and its release unblocks them */
	if (h->slider_signals_blocked(h->ctx)) {
		a->status = MFD_TBAR_BUSY;
		return;
	}
	/* 7. the record open with this name, its transition on output 0 and active */
	if (!record_names(r, h, req->throw_name) || o->source != r->source || !o->active) {
		a->status = MFD_TBAR_NO_THROW;
		return;
	}
	int actual = 0;
	const enum mfd_tbar_status ready = pre_write(h, r, req, NULL, &actual);
	if (ready != MFD_TBAR_OK) {
		refuse_before_write(a, r, h, ready, actual);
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
	/* output 0 must still be the record's transition, running: a listener inside the write could have put another
	 * one there, and OBS's release would end that one */
	struct mfd_tbar_out0 now;
	memset(&now, 0, sizeof(now));
	h->output0(h->ctx, &now);
	if (!now.present || !now.is_transition || now.source != r->source || !now.active ||
	    !record_names(r, h, req->throw_name)) {
		unconfirmed(a, r, h);
		return;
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

static void work_one(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		     struct mfd_tbar_answer *a);

void mfd_tbar_work(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		   struct mfd_tbar_answer *a)
{
	if (!h || !r || !req || !a) {
		return;
	}
	/* A job whose turn comes inside another one's call into OBS (a listener's event loop) does not run, as at the
	 * door (obs/mfd-tbar-jobs.hpp): tbar_nested, and nothing of the record, the outer job's flags or the list of used
	 * names changes. */
	if (r->work_depth > 0) {
		const uint64_t epoch = a->epoch;
		memset(a, 0, sizeof(*a));
		a->epoch = epoch;
		a->status = MFD_TBAR_NESTED;
		return;
	}
	++r->work_depth;
	work_one(h, r, req, a);
	--r->work_depth;
}

/* A refusal at the start of a job that ends the open record first: ending it releases its transition, and the code
 * that runs then can change output 0, so the answer is read from output 0 again when a record was open. */
static void end_and_refuse(struct mfd_tbar_answer *a, struct mfd_tbar_record *r, const struct mfd_tbar_host *h,
			   struct mfd_tbar_out0 *o, enum mfd_tbar_status status)
{
	const bool was_open = r->open;
	mfd_tbar_record_end(r, h);
	if (was_open) {
		if (h->closed(h->ctx)) {
			a->status = MFD_TBAR_SHUTTING_DOWN; /* OBS began to close meanwhile: no state */
			return;
		}
		memset(o, 0, sizeof(*o));
		h->output0(h->ctx, o);
	}
	a->status = status;
	fill_state(a, r, o);
}

static void work_one(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		     struct mfd_tbar_answer *a)
{
	const uint64_t epoch = a->epoch;
	memset(a, 0, sizeof(*a));
	a->epoch = epoch;
	r->foreign_seen = false;
	r->own_write = false;

	if (h->closed(h->ctx)) {
		a->status = MFD_TBAR_SHUTTING_DOWN;
		return;
	}

	/* The list of used names is full and no throw is open: it starts over, and the epoch is raised in the same step
	 * (MFD_TBAR_USED_MAX). A move or release came through the door with the old epoch, so it is refused as stale,
	 * before any name is compared with the empty list. A read answers with the raised epoch: nothing sent under the
	 * old one can act any more, so the app can go on from this read. Never inside another job (work_depth): the outer
	 * job is still in one of its calls into OBS, and names it compared would be forgotten under it; the list stays
	 * full (every name refused) until a job runs alone. */
	const uint64_t raised =
		(r->used_full && !r->open && h->names_forgotten && r->work_depth == 1) ? h->names_forgotten(h->ctx) : 0;
	if (raised != 0) { /* 0: the host did not raise it (another job is running there): the list stays full */
		free(r->used);
		r->used = NULL;
		r->used_count = r->used_cap = 0;
		r->used_full = false;
		if (req->kind != MFD_TBAR_READ) {
			a->status = MFD_TBAR_STALE;
			return;
		}
		a->epoch = raised;
		a->epoch_raised = true;
	}

	struct mfd_tbar_out0 o;
	memset(&o, 0, sizeof(o));
	h->output0(h->ctx, &o);

	/* 1. */
	if (!h->studio_mode(h->ctx)) {
		end_and_refuse(a, r, h, &o, MFD_TBAR_NO_STUDIO_MODE);
		return;
	}
	/* 2. output 0 missing or not a transition (OBS changing collection, or closing) */
	if (!o.present || !o.is_transition) {
		end_and_refuse(a, r, h, &o, MFD_TBAR_BUSY);
		return;
	}
	/* 3. The lookup can end an open record itself (another slider), and record_check below can: either releases the
	 * record's transition, which can run other code. Whether a record was open is taken before both. */
	const bool was_open = r->open;
	if (!h->slider_find(h->ctx)) {
		/* when the lookup (or this end) ended a record, the same checks as below come first: closing, Studio Mode;
		 * otherwise no slider, answered from output 0 as it is after that */
		mfd_tbar_record_end(r, h);
		a->status = MFD_TBAR_NO_SLIDER;
		if (was_open) {
			if (h->closed(h->ctx)) {
				a->status = MFD_TBAR_SHUTTING_DOWN; /* no state */
				return;
			}
			memset(&o, 0, sizeof(o));
			h->output0(h->ctx, &o);
			if (!h->studio_mode(h->ctx)) {
				a->status = MFD_TBAR_NO_STUDIO_MODE;
			}
		}
		fill_state(a, r, &o);
		return;
	}
	r->job_slider_gen = current_slider(h); /* the slider this job works on, for every re-check */
	record_check(r, h, &o, h->slider_value(h->ctx));
	if (was_open && !r->open) {
		/* Ending the record released its transition, and the code that ran then may have closed the requests,
		 * turned Studio Mode off, changed output 0 or the slider: read again before anything is answered or decided
		 * (a read must not answer from the old state; a takeover must not use up its name and then be refused). */
		if (h->closed(h->ctx)) {
			a->status = MFD_TBAR_SHUTTING_DOWN;
			return;
		}
		memset(&o, 0, sizeof(o));
		h->output0(h->ctx, &o);
		if (!h->studio_mode(h->ctx)) {
			a->status = MFD_TBAR_NO_STUDIO_MODE;
			fill_state(a, r, &o);
			return;
		}
		if (!o.present || !o.is_transition) {
			a->status = MFD_TBAR_BUSY;
			fill_state(a, r, &o);
			return;
		}
		if (!h->slider_still_ok(h->ctx) || current_slider(h) != r->job_slider_gen) {
			a->status = MFD_TBAR_NO_SLIDER;
			fill_state(a, r, &o);
			return;
		}
	}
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
