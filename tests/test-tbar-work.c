/*
 * Midi Fadester — test-tbar-work
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The T-bar requests' work on OBS's thread (T-bar design v7, 3.3 and 3.4; checklist M11, M13-M25) against a stand-in
 * for OBS. The stand-in models what OBS 33 does: a setValue with signals not blocked reaches OBS's TBarChanged (which
 * starts a manual transition the first time, possibly swapping in a scene's own transition and giving the position to
 * the old one), then the record's own valueChanged handler; the corrective position is obs_transition_set_manual_time
 * on the transition the work names (a listener there stands for another thread acting meanwhile);
 * obs_frontend_release_tbar is TBarReleased (finish at 921 and above, cancel at 102 and below, then the slider parked at
 * 0 with its signals blocked). A "listener" can act from inside any call into OBS, as another plugin could.
 */

#include "core/tbar-work.h"
#include <stdio.h>
#include <string.h>

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

static const int SRC_A = 1; /* the selected transition */
static const int SRC_B = 2; /* a scene's own transition */
static const int SRC_C = 3; /* another transition a listener puts on output 0 */

#define T1_NAME "11111111-1111-4111-8111-111111111111" /* T1 below */

enum listener_kind {
	L_NONE,
	L_DESTROY,
	L_MOVE,
	L_RELEASE,
	L_STUDIO_OFF,
	L_CLOSE,
	L_AWAY_BACK,      /* moves the slider away and back to the value just written */
	L_SWAP_OUT,       /* puts another, running transition on output 0 */
	L_STOP,           /* the transition stops */
	L_START_AGAIN,    /* another transition starts on the record's source */
	L_CLEAR_OUT,      /* output 0 emptied (a scene collection being cleared) */
	L_STOP_SIGNAL,    /* transition_stop on the record's source, nothing else changed (obs_transition_force_stop) */
	L_REPLACE,        /* output 0's transition stopped and started again on the same source: a replacement throw */
	L_START_OTHER,    /* another of OBS's transitions starts */
	L_STOP_ONLY,      /* a stop on output 0's transition that leaves it looking active */
	L_START_STOP,     /* the transition the write started is ended at once: not active any more */
	L_SWAP_START,     /* another transition is started and put on output 0 (a replacement on another source) */
	L_NESTED,         /* a listener ends the record and runs an event loop: a read and a move run inside the call */
	L_FENCE,          /* the list of used names starts over (on the door) while the job is in its call */
	L_NESTED_READ,    /* only a read runs inside the call: the record stays open */
	L_REPLACE_SLIDER, /* OBS's T-bar slider is replaced by another one at the same tick */
	L_BLOCK_SIGNALS,  /* another plugin blocks the slider's signals and leaves them blocked */
};

struct stub {
	bool closed, studio;
	bool out_present, out_is_tr;
	const void *out_src;
	bool active;
	float cursor;
	bool slider_exists, slider_passes;
	int value, max;
	bool blocked_by_other;
	bool midi_throw, midi_parked, same_scene;
	/* OBS's side */
	bool obs_starts, swap_on_start, tbar_active;
	int finished, cancelled;
	/* what the work did */
	int writes, blocked_writes, set_pos_calls, release_calls, calls;
	/* a listener inside the Nth call into OBS that emits OBS's T-bar event or releases */
	int listener_at;
	enum listener_kind listener;
	/* the record's watch */
	bool watching;
	const void *watched;
	bool started, stopped;
	bool watch_fails;   /* the host cannot watch the transition */
	bool release_emits; /* an OBS whose release parks the slider with its signals on (not OBS 33) */
	/* the first write's watch */
	bool first_watching, first_watch_fails;
	int first_begins, first_ends;
	struct mfd_tbar_first_watch fw;
	/* another thread acts on the transition while the record's watch is being connected */
	enum { H_NONE, H_BEFORE, H_AFTER_STOP, H_AFTER_REPLACE } handoff;
	/* another thread starts output 0's transition during the undo's write (1) or OBS's cancel (2) */
	int start_during_undo;
	const void *set_time_on; /* the transition the corrective position went to */
	/* another thread replaces output 0's transition right after the Nth first_watch_one_start check */
	int replace_after_one_start;
	int one_start_calls;
	/* ...or starts a transition right after the Nth first_watch_no_start check */
	int start_after_no_start;
	int no_start_calls;
	int names_forgotten; /* the list of used names started over (the door's epoch raised) */
	bool fenced_out;     /* the door says this job's epoch may no longer act */
	uint64_t slider_gen; /* the recognised slider's generation: another object, another number */
	/* what other code does when a record's watch is released (its transition's last reference going), once */
	enum {
		U_NONE,
		U_SLIDER_CHANGED,
		U_STUDIO_OFF,
		U_OUT_SWAP,
		U_SLIDER_REPLACED,
		U_SLIDER_MOVED,
		U_FENCED,
		U_CLOSED,
		U_MIDI_THROW,
		U_BLOCKED,
		U_PARKED,
		U_FOREIGN,
		U_OUT_STOPPED
	} on_unwatch;
	int on_midi_check; /* the same, run from the MIDI-throw check (a host call just before the step's own checks) */
	int on_first_begin; /* the same, run when a first move's watch begins (after the step's checks, before the write) */
	bool find_ends_record; /* the job's slider lookup ends the open record (it found another slider), once */
	struct mfd_tbar_answer nested_read, nested_move; /* what the jobs run inside a call answered (L_NESTED) */
	struct mfd_tbar_record rec;
	struct mfd_tbar_host host;
};

static struct stub g;

static uint64_t s_names_forgotten(void *c)
{
	++((struct stub *)c)->names_forgotten;
	return 40U + (uint64_t)((struct stub *)c)->names_forgotten; /* the epoch the door raised to */
}

static bool s_fenced_out(void *c)
{
	return ((struct stub *)c)->fenced_out;
}

static bool s_closed(void *c)
{
	return ((struct stub *)c)->closed;
}
static bool s_studio(void *c)
{
	return ((struct stub *)c)->studio;
}
static void s_output0(void *c, struct mfd_tbar_out0 *o)
{
	struct stub *s = c;
	memset(o, 0, sizeof(*o));
	o->present = s->out_present;
	o->is_transition = s->out_is_tr;
	o->source = s->out_src;
	o->active = s->active;
	o->cursor = s->cursor;
}
static bool s_slider_find(void *c)
{
	struct stub *s = c;
	if (s->find_ends_record) {
		s->find_ends_record = false;
		mfd_tbar_record_end(&s->rec, &s->host);
	}
	return s->slider_exists && s->slider_passes;
}
static bool s_slider_still_ok(void *c)
{
	return s_slider_find(c);
}
static uint64_t s_slider_generation(void *c)
{
	struct stub *s = c;
	return s->slider_exists ? s->slider_gen : 0;
}
static int s_value(void *c)
{
	struct stub *s = c;
	return s->slider_exists ? s->value : -1;
}
static int s_max(void *c)
{
	return ((struct stub *)c)->max;
}
static bool s_blocked(void *c)
{
	return ((struct stub *)c)->blocked_by_other;
}

/* a transition's signals, as the watches hear them */
static void emit_start(struct stub *s, const void *src)
{
	if (s->first_watching) {
		mfd_tbar_first_watch_on_start(&s->fw, src);
	}
	if (s->watching && s->watched == src) {
		s->started = true;
	}
}
static void emit_stop(struct stub *s, const void *src)
{
	if (s->first_watching) {
		mfd_tbar_first_watch_on_stop(&s->fw, src);
	}
	if (s->watching && s->watched == src) {
		s->stopped = true;
	}
}

static float clamp_cursor(int v)
{
	float t = (float)v / 1024.0f;
	return t < 0.01f ? 0.01f : (t > 0.99f ? 0.99f : t);
}

/* OBS's TBarChanged */
static void obs_tbar_changed(struct stub *s, int v)
{
	if (!s->tbar_active) {
		s->tbar_active = true;
		/* OBS 33's TransitionToScene starts nothing while a transition is part-way */
		if (s->obs_starts && !s->active) {
			s->active = true;
			if (s->swap_on_start) {
				s->out_src = &SRC_B; /* the position went to the old transition */
				s->cursor = 0.0f;
				emit_start(s, s->out_src);
				return;
			}
			emit_start(s, s->out_src);
		}
	}
	if (s->active) {
		s->cursor = clamp_cursor(v);
	}
}

/* OBS's TBarReleased */
/* OBS 33's TBarReleased parks the slider with tBar->blockSignals(true): no valueChanged
 * (frontend/widgets/OBSBasic_Transitions.cpp:750-777). obs_frontend_set_tbar_position is TBarChanged alone and does
 * not touch the slider (OBSStudioAPI.cpp:115-118). */
static void obs_tbar_released(struct stub *s)
{
	const int before = s->value;
	if (s->max - s->value <= 102) {
		s->cursor = 1.0f; /* still active until the video side stops: the tail */
		s->value = 0;
		s->tbar_active = false;
		++s->finished;
	} else if (s->value <= 102) {
		s->active = false;
		s->cursor = 0.0f;
		s->value = 0;
		s->tbar_active = false;
		++s->cancelled;
	}
	if (s->release_emits && before != s->value) {
		mfd_tbar_record_on_value_changed(&s->rec, &s->host, s->value);
	}
}

static void maybe_listener(struct stub *s, bool emits_event)
{
	if (!s->listener || s->calls != s->listener_at) {
		return;
	}
	const enum listener_kind k = s->listener;
	s->listener = L_NONE;
	switch (k) {
	case L_DESTROY:
		s->slider_exists = false;
		break;
	case L_MOVE: /* another plugin moves the slider, signals on */
		if (s->value != 600) {
			s->value = 600;
			obs_tbar_changed(s, 600);
			mfd_tbar_record_on_value_changed(&s->rec, &s->host, 600);
		}
		break;
	case L_AWAY_BACK: {
		const int back = s->value;
		s->value = 600;
		obs_tbar_changed(s, 600);
		mfd_tbar_record_on_value_changed(&s->rec, &s->host, 600);
		s->value = back;
		obs_tbar_changed(s, back);
		mfd_tbar_record_on_value_changed(&s->rec, &s->host, back);
		break;
	}
	case L_SWAP_OUT:
		s->out_src = &SRC_C;
		s->active = true;
		s->cursor = 0.5f;
		break;
	case L_STOP:
		s->active = false;
		s->stopped = true;
		break;
	case L_START_AGAIN:
		s->started = true;
		break;
	case L_CLEAR_OUT:
		s->out_present = false;
		s->active = false;
		break;
	case L_STOP_SIGNAL:
		s->stopped = true;
		break;
	case L_REPLACE: /* obs_transition_start on the running transition: obs_transition_set stops it, then it starts */
		emit_stop(s, s->out_src);
		emit_start(s, s->out_src);
		s->active = true;
		break;
	case L_START_OTHER:
		emit_start(s, &SRC_C);
		break;
	case L_STOP_ONLY:
		emit_stop(s, s->out_src);
		break;
	case L_SWAP_START:
		s->out_src = &SRC_C;
		s->active = true;
		s->cursor = 0.5f;
		emit_start(s, &SRC_C);
		break;
	case L_START_STOP:
		emit_stop(s, s->out_src);
		s->active = false;
		s->cursor = 0.0f;
		break;
	case L_RELEASE:
		if (emits_event) {
			obs_tbar_released(s);
		}
		break;
	case L_STUDIO_OFF:
		s->studio = false;
		break;
	case L_CLOSE: /* OBS exits from inside the call */
		s->closed = true;
		break;
	case L_NESTED: {
		mfd_tbar_record_on_slider_released(&s->rec, &s->host); /* the record ends (a hand let go) */
		struct mfd_tbar_request rq;
		memset(&rq, 0, sizeof(rq));
		rq.kind = MFD_TBAR_READ;
		memset(&s->nested_read, 0, sizeof(s->nested_read));
		mfd_tbar_work(&s->host, &s->rec, &rq, &s->nested_read);
		/* a move under the outer throw's name, taking over the running transition */
		memset(&rq, 0, sizeof(rq));
		rq.kind = MFD_TBAR_MOVE;
		snprintf(rq.throw_name, sizeof(rq.throw_name), "%s", T1_NAME);
		rq.from = s->value;
		rq.to = s->value > 500 ? s->value - 100 : s->value + 100;
		memset(&s->nested_move, 0, sizeof(s->nested_move));
		mfd_tbar_work(&s->host, &s->rec, &rq, &s->nested_move);
		break;
	}
	case L_FENCE:
		s->fenced_out = true;
		break;
	case L_BLOCK_SIGNALS:
		s->blocked_by_other = true;
		break;
	case L_REPLACE_SLIDER:
		++s->slider_gen; /* same value, same transition running: only the slider object is another one */
		break;
	case L_NESTED_READ: {
		struct mfd_tbar_request rq;
		memset(&rq, 0, sizeof(rq));
		rq.kind = MFD_TBAR_READ;
		memset(&s->nested_read, 0, sizeof(s->nested_read));
		mfd_tbar_work(&s->host, &s->rec, &rq, &s->nested_read);
		break;
	}
	default:
		break;
	}
}

static void s_write(void *c, int v, bool block)
{
	struct stub *s = c;
	if (!s->slider_exists) {
		return;
	}
	++s->calls;
	const int old = s->value;
	s->value = v;
	if (block) {
		++s->blocked_writes;
		if (s->start_during_undo == 1) {
			emit_start(s, s->out_src);
		}
		return; /* no signal: OBS hears nothing, no listener runs */
	}
	++s->writes;
	if (old != v) {
		obs_tbar_changed(s, v);
		maybe_listener(s, true); /* OBS's T-bar event is sent from inside TBarChanged */
		mfd_tbar_record_on_value_changed(&s->rec, &s->host, v); /* our own slot, after OBS's */
	}
}
static void s_set_time(void *c, const void *src, int v)
{
	struct stub *s = c;
	++s->calls;
	++s->set_pos_calls;
	s->set_time_on = src;
	if (src == s->out_src && s->active) {
		s->cursor = clamp_cursor(v);
	}
	maybe_listener(s, true);
}
static void s_release(void *c)
{
	struct stub *s = c;
	++s->calls;
	++s->release_calls;
	obs_tbar_released(s);
	if (s->start_during_undo == 2) {
		emit_start(s, s->out_src);
	}
	maybe_listener(s, false);
}
static void run_change(struct stub *s, int change);
static bool s_midi_throw(void *c)
{
	struct stub *s = c;
	if (s->on_midi_check) {
		const int change = s->on_midi_check;
		s->on_midi_check = U_NONE;
		run_change(s, change);
	}
	return s->midi_throw;
}
static bool s_midi_parked(void *c)
{
	return ((struct stub *)c)->midi_parked;
}
static bool s_same_scene(void *c)
{
	return ((struct stub *)c)->same_scene;
}
static void s_watch(void *c, const void *src)
{
	struct stub *s = c;
	if (s->watch_fails) {
		s->started = true;
		return;
	}
	if (s->handoff == H_BEFORE) { /* stopped and started again just before the listener is connected */
		emit_stop(s, src);
		emit_start(s, src);
	}
	s->watching = true;
	s->watched = src;
	s->started = s->stopped = false;
	if (s->handoff == H_AFTER_STOP || s->handoff == H_AFTER_REPLACE) { /* just after */
		emit_stop(s, src);
		if (s->handoff == H_AFTER_REPLACE) {
			emit_start(s, src);
		}
	}
	s->handoff = H_NONE;
}
static void s_unwatch(void *c)
{
	struct stub *s = c;
	s->watching = false;
	s->watched = NULL;
	run_change(s, s->on_unwatch);
	s->on_unwatch = U_NONE;
}

static void run_change(struct stub *s, int change)
{
	switch (change) {
	case U_SLIDER_CHANGED: /* reparented, or its class, orientation or range changed */
		s->slider_passes = false;
		break;
	case U_STUDIO_OFF:
		s->studio = false;
		break;
	case U_OUT_SWAP: /* another idle transition put on output 0 */
		s->out_src = &SRC_C;
		s->active = false;
		break;
	case U_SLIDER_REPLACED:
		++s->slider_gen;
		break;
	case U_SLIDER_MOVED:
		s->value = 650;
		break;
	case U_FENCED:
		s->fenced_out = true;
		break;
	case U_CLOSED:
		s->closed = true;
		break;
	case U_MIDI_THROW:
		s->midi_throw = true;
		break;
	case U_BLOCKED:
		s->blocked_by_other = true;
		break;
	case U_PARKED:
		s->midi_parked = true;
		break;
	case U_OUT_STOPPED: /* output 0's transition ended meanwhile */
		s->active = false;
		s->cursor = 0.0f;
		break;
	case U_FOREIGN: /* moved by someone and back to the same tick */
		mfd_tbar_record_on_value_changed(&s->rec, &s->host, s->value);
		break;
	default:
		break;
	}
}
static bool s_started(void *c)
{
	return ((struct stub *)c)->started;
}
static bool s_stopped(void *c)
{
	return ((struct stub *)c)->stopped;
}

static void s_first_begin(void *c)
{
	struct stub *s = c;
	++s->first_begins;
	if (s->on_first_begin) {
		const int change = s->on_first_begin;
		s->on_first_begin = U_NONE;
		run_change(s, change);
	}
	s->first_watching = true;
	mfd_tbar_first_watch_reset(&s->fw);
	if (s->first_watch_fails) {
		mfd_tbar_first_watch_uncertain(&s->fw);
	}
}
static void s_first_end(void *c)
{
	struct stub *s = c;
	++s->first_ends;
	s->first_watching = false;
}
/* another thread puts a new, running transition on output 0 */
static void other_thread_replaces(struct stub *s)
{
	s->out_src = &SRC_C;
	s->active = true;
	s->cursor = 0.5f;
	emit_start(s, &SRC_C);
}
static bool s_first_no_start(void *c)
{
	struct stub *s = c;
	const bool none = s->first_watching && mfd_tbar_first_watch_no_start(&s->fw);
	if (++s->no_start_calls == s->start_after_no_start) {
		other_thread_replaces(s);
	}
	return none;
}
static bool s_first_one_start(void *c, const void *src)
{
	struct stub *s = c;
	const bool one = s->first_watching && mfd_tbar_first_watch_one_start(&s->fw, src);
	if (++s->one_start_calls == s->replace_after_one_start) {
		other_thread_replaces(s);
	}
	return one;
}

/* Studio Mode on, output 0 holds the idle selected transition, the slider at rest */
static void reset(void)
{
	mfd_tbar_record_free(&g.rec);
	memset(&g, 0, sizeof(g));
	g.studio = true;
	g.out_present = g.out_is_tr = true;
	g.out_src = &SRC_A;
	g.slider_exists = g.slider_passes = true;
	g.max = 1023;
	g.obs_starts = true;
	mfd_tbar_record_init(&g.rec);
	g.host.ctx = &g;
	g.host.closed = s_closed;
	g.host.studio_mode = s_studio;
	g.host.output0 = s_output0;
	g.host.slider_find = s_slider_find;
	g.host.slider_still_ok = s_slider_still_ok;
	g.host.slider_value = s_value;
	g.host.slider_max = s_max;
	g.host.slider_signals_blocked = s_blocked;
	g.host.slider_write = s_write;
	g.host.set_transition_time = s_set_time;
	g.host.release_tbar = s_release;
	g.host.midi_throw_active = s_midi_throw;
	g.host.midi_parked = s_midi_parked;
	g.host.preview_is_program = s_same_scene;
	g.host.watch = s_watch;
	g.host.unwatch = s_unwatch;
	g.host.watch_started = s_started;
	g.host.watch_stopped = s_stopped;
	g.host.first_watch_begin = s_first_begin;
	g.host.first_watch_end = s_first_end;
	g.host.first_watch_one_start = s_first_one_start;
	g.host.first_watch_no_start = s_first_no_start;
	g.host.names_forgotten = s_names_forgotten;
	g.host.job_fenced_out = s_fenced_out;
	g.host.slider_generation = s_slider_generation;
	g.slider_gen = 1;
}

#define T1 "11111111-1111-4111-8111-111111111111"
#define T2 "22222222-2222-4222-8222-222222222222"

static struct mfd_tbar_answer do_read(void)
{
	struct mfd_tbar_request r;
	memset(&r, 0, sizeof(r));
	r.kind = MFD_TBAR_READ;
	struct mfd_tbar_answer a;
	memset(&a, 0, sizeof(a));
	mfd_tbar_work(&g.host, &g.rec, &r, &a);
	return a;
}

static struct mfd_tbar_answer do_move(const char *name, int from, int to)
{
	struct mfd_tbar_request r;
	memset(&r, 0, sizeof(r));
	r.kind = MFD_TBAR_MOVE;
	snprintf(r.throw_name, sizeof(r.throw_name), "%s", name);
	r.from = from;
	r.to = to;
	struct mfd_tbar_answer a;
	memset(&a, 0, sizeof(a));
	mfd_tbar_work(&g.host, &g.rec, &r, &a);
	return a;
}

static struct mfd_tbar_answer do_release(const char *name, int from, enum mfd_tbar_end end)
{
	struct mfd_tbar_request r;
	memset(&r, 0, sizeof(r));
	r.kind = MFD_TBAR_RELEASE;
	snprintf(r.throw_name, sizeof(r.throw_name), "%s", name);
	r.from = from;
	r.end = end;
	struct mfd_tbar_answer a;
	memset(&a, 0, sizeof(a));
	mfd_tbar_work(&g.host, &g.rec, &r, &a);
	return a;
}

/* a throw opened by a first move 0 -> 300, named T1 */
static int open_throw(void)
{
	struct mfd_tbar_answer a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_OK && g.rec.open && strcmp(g.rec.name, T1) == 0);
	g.writes = g.blocked_writes = g.set_pos_calls = g.release_calls = g.calls = 0;
	return 0;
}

/* M11: every answer from OBS's thread carries active, cursor and throw; a read adds tick and max */
static int test_answers_carry_state(void)
{
	reset();
	struct mfd_tbar_answer a = do_read();
	REQUIRE(a.status == MFD_TBAR_OK && a.has_state && !a.active && a.cursor == 0.0f);
	REQUIRE(strcmp(a.throw_name, "") == 0 && a.has_tick && a.tick == 0 && a.max == 1023);
	REQUIRE(open_throw() == 0);
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_OK && a.has_state && a.active && a.cursor > 0.2f && a.cursor < 0.4f);
	REQUIRE(strcmp(a.throw_name, T1) == 0 && a.tick == 300);
	/* refusals from OBS's thread carry it too */
	a = do_move(T1, 299, 400);
	REQUIRE(a.status == MFD_TBAR_MOVED && a.has_state && a.active && strcmp(a.throw_name, T1) == 0);
	g.studio = false;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_NO_STUDIO_MODE && a.has_state);
	g.studio = true;
	g.slider_passes = false;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_NO_SLIDER && a.has_state);
	g.slider_passes = true;
	g.out_is_tr = false; /* output 0 not a transition */
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_BUSY && a.has_state && !a.active);
	g.out_present = false; /* OBS changing collection */
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_BUSY && a.has_state);
	g.out_present = g.out_is_tr = true;
	g.closed = true;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN);
	return 0;
}

/* M13: "moved" before "MIDI busy"; signals blocked by someone else -> busy */
static int test_move_order(void)
{
	reset();
	g.value = 50;
	g.midi_throw = true;
	struct mfd_tbar_answer a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_MOVED && a.has_actual && a.actual == 50 && g.calls == 0);
	g.value = 0;
	a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_BUSY && g.calls == 0);
	g.midi_throw = false;
	g.blocked_by_other = true;
	a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_BUSY && g.calls == 0);
	return 0;
}

/* M14: from 0, busy while output 0 is active (a Fade, its audio tail) or a MIDI command is parked; from above 0 a
 * parked MIDI command does not refuse */
static int test_move_from_zero_busy(void)
{
	reset();
	g.active = true;
	g.cursor = 0.4f; /* a timed Fade */
	REQUIRE(do_move(T1, 0, 100).status == MFD_TBAR_BUSY && g.calls == 0);
	g.cursor = 1.0f; /* the audio tail: the video side has ended */
	REQUIRE(do_move(T1, 0, 100).status == MFD_TBAR_BUSY && g.calls == 0);
	g.active = false;
	g.midi_parked = true;
	REQUIRE(do_move(T1, 0, 100).status == MFD_TBAR_BUSY && g.calls == 0);
	g.midi_parked = false;
	REQUIRE(open_throw() == 0);
	g.midi_parked = true;
	struct mfd_tbar_answer a = do_move(T1, 300, 500);
	REQUIRE(a.status == MFD_TBAR_OK && a.tick == 500 && g.writes == 1);
	return 0;
}

/* M15: Preview and Program the same -> tbar_no_start, nothing written */
static int test_same_scene(void)
{
	reset();
	g.same_scene = true;
	struct mfd_tbar_answer a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_NO_START && g.calls == 0 && g.value == 0 && !g.rec.open);
	return 0;
}

/* M16: OBS did not start -> slider back to 0 (signals blocked), OBS's cancel, tbar_no_start */
static int test_not_started_undone(void)
{
	reset();
	g.obs_starts = false;
	struct mfd_tbar_answer a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_NO_START);
	REQUIRE(g.writes == 1 && g.blocked_writes == 1 && g.release_calls == 1 && g.set_pos_calls == 0);
	REQUIRE(g.value == 0 && !g.tbar_active && !g.rec.open && !g.watching);
	return 0;
}

/* M17: output 0 changed during the write (a scene's own transition) -> the corrective position once, on that transition */
static int test_swapped_transition(void)
{
	reset();
	g.swap_on_start = true;
	struct mfd_tbar_answer a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_OK && g.set_pos_calls == 1 && g.writes == 1);
	REQUIRE(g.out_src == &SRC_B && g.cursor > 0.2f && g.cursor < 0.4f); /* the position reached it */
	REQUIRE(g.rec.open && g.rec.source == &SRC_B && g.watched == &SRC_B);
	/* the next move goes to the transition now on output 0, through the slider alone */
	a = do_move(T1, 300, 600);
	REQUIRE(a.status == MFD_TBAR_OK && g.set_pos_calls == 1 && a.cursor > 0.5f);
	return 0;
}

/* M18: a normal move is a plain setValue, signals not blocked, and no frontend call */
static int test_plain_write(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	struct mfd_tbar_answer a = do_move(T1, 300, 700);
	REQUIRE(a.status == MFD_TBAR_OK && a.tick == 700);
	REQUIRE(g.writes == 1 && g.blocked_writes == 0 && g.set_pos_calls == 0 && g.release_calls == 0);
	REQUIRE(g.rec.open); /* its own write did not end the record */
	return 0;
}

/* M19: a listener inside each call into OBS that destroys the slider, moves it, releases it, turns Studio Mode off or
 * closes the requests -> tbar_unconfirmed and no further call */
static int run_case(int which, int at, enum listener_kind k, int *calls_after)
{
	reset();
	if (which >= 2) {
		REQUIRE(open_throw() == 0);
	}
	g.listener = k;
	g.listener_at = at;
	struct mfd_tbar_answer a;
	memset(&a, 0, sizeof(a));
	switch (which) {
	case 0: /* first move, OBS does not start: write, (blocked undo write), release */
		g.obs_starts = false;
		a = do_move(T1, 0, 100);
		break;
	case 1: /* first move with a swapped transition: write, corrective position */
		g.swap_on_start = true;
		a = do_move(T1, 0, 100);
		break;
	case 2: /* move mid-throw, into the take zone (where a release inside would finish): write */
		a = do_move(T1, 300, 1000);
		break;
	case 3: /* release outside the zone: write to the end, release */
		a = do_release(T1, 300, MFD_TBAR_END_TAKE);
		break;
	default: /* release in the zone: release */
		g.value = 950;
		a = do_release(T1, 950, MFD_TBAR_END_TAKE);
		break;
	}
	*calls_after = g.calls;
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED);
	/* the record ended with it: no later request acts under that name (agy r1 #4) */
	REQUIRE(!g.rec.open && a.throw_name[0] == '\0');
	return 0;
}

static int test_rechecks(void)
{
	/* {case, call index, emits OBS's T-bar event} */
	const struct {
		int which, at;
		bool event;
	} calls[] = {
		{0, 1, true}, {0, 3, false}, {1, 1, true},  {1, 2, true},
		{2, 1, true}, {3, 1, true},  {3, 2, false}, {4, 1, false},
	};
	const enum listener_kind kinds[] = {L_DESTROY, L_MOVE,      L_RELEASE,  L_STUDIO_OFF,
					    L_CLOSE,   L_AWAY_BACK, L_CLEAR_OUT};
	for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i) {
		for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
			if (kinds[k] == L_RELEASE && !calls[i].event) {
				continue; /* OBS sends its T-bar event from TBarChanged only */
			}
			if (kinds[k] == L_CLEAR_OUT && !calls[i].event) {
				continue; /* emptied inside OBS's own release, the last call: nothing more is called */
			}
			int calls_after = -1;
			if (run_case(calls[i].which, calls[i].at, kinds[k], &calls_after) != 0) {
				fprintf(stderr, "  case %d, call %d, listener %d\n", calls[i].which, calls[i].at,
					(int)kinds[k]);
				return 1;
			}
			/* nothing after the call that failed its re-check (the blocked undo write is not a call into
			 * OBS's T-bar code, but it is counted) */
			if (calls_after != calls[i].at) {
				fprintf(stderr, "  case %d, call %d, listener %d: %d calls\n", calls[i].which,
					calls[i].at, (int)kinds[k], calls_after);
				return 1;
			}
		}
	}
	return 0;
}

/* M20: the record opens on a started first move, and on a move from above 0 when none is open and a transition is
 * active (a hand opened it); else from above 0 -> tbar_no_throw */
static int test_record_opens(void)
{
	reset();
	struct mfd_tbar_answer a = do_move(T1, 0, 200);
	REQUIRE(a.status == MFD_TBAR_OK && g.rec.open && strcmp(a.throw_name, T1) == 0 && g.watched == &SRC_A);

	reset(); /* a hand dragged it to 400: a manual transition runs, no record */
	g.value = 400;
	g.active = true;
	g.cursor = 0.39f;
	a = do_move(T2, 400, 500);
	REQUIRE(a.status == MFD_TBAR_OK && g.rec.open && strcmp(g.rec.name, T2) == 0 && g.watched == &SRC_A);
	REQUIRE(strcmp(a.throw_name, T2) == 0);

	reset(); /* slider above 0, nothing running */
	g.value = 400;
	a = do_move(T2, 400, 500);
	REQUIRE(a.status == MFD_TBAR_NO_THROW && g.calls == 0 && !g.rec.open);
	return 0;
}

/* M21: the record ends on each row of 3.3's table */
static int test_record_ends(void)
{
	/* its own release ran */
	reset();
	REQUIRE(open_throw() == 0);
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK && !g.rec.open && !g.watching);

	/* the slider changed and it was not the job's write */
	reset();
	REQUIRE(open_throw() == 0);
	g.value = 350;
	mfd_tbar_record_on_value_changed(&g.rec, &g.host, 350);
	REQUIRE(!g.rec.open && !g.watching);
	/* ...but the job's own write does not end it: its first change, to the value it set */
	reset();
	REQUIRE(open_throw() == 0);
	g.rec.own_write = true;
	g.rec.own_expected = 500;
	g.rec.own_seen = false;
	mfd_tbar_record_on_value_changed(&g.rec, &g.host, 500);
	REQUIRE(g.rec.open && !g.rec.foreign_seen);
	mfd_tbar_record_on_value_changed(&g.rec, &g.host, 500); /* a second change is someone else's */
	REQUIRE(!g.rec.open && g.rec.foreign_seen);
	g.rec.own_write = false;

	/* a hand let go of the slider */
	reset();
	REQUIRE(open_throw() == 0);
	mfd_tbar_record_on_slider_released(&g.rec, &g.host);
	REQUIRE(!g.rec.open);

	/* Midi Fadester's MIDI path wrote the T-bar (M25) */
	reset();
	REQUIRE(open_throw() == 0);
	mfd_tbar_record_on_midi_write(&g.rec, &g.host);
	REQUIRE(!g.rec.open && !g.watching);
	/* none open, still active: a late move under the old name is not the app's any more... */
	REQUIRE(do_move(T1, 300, 400).status == MFD_TBAR_NO_THROW && g.calls == 0 && !g.rec.open);
	/* ...picking it up takes a new name */
	REQUIRE(do_move(T2, 300, 400).status == MFD_TBAR_OK && g.rec.open && strcmp(g.rec.name, T2) == 0);

	/* a transition started or stopped on the recorded source */
	reset();
	REQUIRE(open_throw() == 0);
	g.started = true;
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_NO_THROW && !g.rec.open && g.calls == 0);

	/* OBS says a transition stopped, Studio Mode, collection, exit: the frontend events call record_end */
	reset();
	REQUIRE(open_throw() == 0);
	mfd_tbar_record_end(&g.rec, &g.host);
	REQUIRE(!g.rec.open && !g.watching);

	/* checked at each request: the slider at 0 */
	reset();
	REQUIRE(open_throw() == 0);
	g.value = 0;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_OK && !g.rec.open && strcmp(a.throw_name, "") == 0);
	/* output 0 holds another source */
	reset();
	REQUIRE(open_throw() == 0);
	g.out_src = &SRC_B;
	REQUIRE(do_read().status == MFD_TBAR_OK && !g.rec.open);
	/* output 0 not active */
	reset();
	REQUIRE(open_throw() == 0);
	g.active = false;
	REQUIRE(do_read().status == MFD_TBAR_OK && !g.rec.open);
	/* the slider gone */
	reset();
	REQUIRE(open_throw() == 0);
	g.slider_exists = false;
	REQUIRE(do_read().status == MFD_TBAR_NO_SLIDER && !g.rec.open);
	/* Studio Mode off at a request */
	reset();
	REQUIRE(open_throw() == 0);
	g.studio = false;
	REQUIRE(do_read().status == MFD_TBAR_NO_STUDIO_MODE && !g.rec.open);
	return 0;
}

/* M22: a move from above 0 and every release must name the open record */
static int test_record_names(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	REQUIRE(do_move(T2, 300, 400).status == MFD_TBAR_NO_THROW && g.calls == 0 && g.rec.open);
	REQUIRE(do_release(T2, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0);
	REQUIRE(do_move(T1, 300, 400).status == MFD_TBAR_OK);
	/* a move from 0 always starts a new one */
	reset();
	REQUIRE(open_throw() == 0);
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	REQUIRE(do_move(T2, 0, 100).status == MFD_TBAR_OK && strcmp(g.rec.name, T2) == 0);
	/* no record at all */
	reset();
	g.value = 500;
	g.active = true;
	REQUIRE(do_release(T1, 500, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0);
	return 0;
}

/* M23: a release needs `from` at the slider, and the record open with its transition on output 0 and active. A timed
 * Fade running, the tail of a finished throw, nothing running: refused */
static int test_release_needs_open_record(void)
{
	reset(); /* a timed Fade: active, no record (the slider stays at 0 in OBS; at 1 here so `from` is valid) */
	g.active = true;
	g.cursor = 0.5f;
	g.value = 1;
	REQUIRE(do_release(T1, 1, MFD_TBAR_END_CANCEL).status == MFD_TBAR_NO_THROW && g.calls == 0);

	reset(); /* the tail of a finished throw: released to take, output 0 still active */
	REQUIRE(open_throw() == 0);
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_OK && g.active && g.finished == 1);
	g.value = 1; /* even with the slider moved to a valid `from` */
	g.calls = 0;
	REQUIRE(do_release(T1, 1, MFD_TBAR_END_CANCEL).status == MFD_TBAR_NO_THROW && g.calls == 0);

	reset(); /* nothing running */
	g.value = 300;
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0);

	reset(); /* `from` is not where the slider is */
	REQUIRE(open_throw() == 0);
	struct mfd_tbar_answer a = do_release(T1, 301, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_MOVED && a.actual == 300 && g.calls == 0 && g.rec.open);

	reset(); /* the record's source is no longer on output 0 */
	REQUIRE(open_throw() == 0);
	g.out_src = &SRC_B;
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0);
	return 0;
}

/* M24: into the named zone first (1 or 1023) when not there, then OBS's release, then the record ends */
static int test_release_zones(void)
{
	reset(); /* cancel from 950: the slider goes to 1 first, OBS cancels */
	REQUIRE(open_throw() == 0);
	REQUIRE(do_move(T1, 300, 950).status == MFD_TBAR_OK);
	g.writes = g.calls = 0;
	struct mfd_tbar_answer a = do_release(T1, 950, MFD_TBAR_END_CANCEL);
	REQUIRE(a.status == MFD_TBAR_OK && g.writes == 1 && g.release_calls == 1 && g.cancelled == 1);
	REQUIRE(g.finished == 0 && a.tick == 0 && !g.rec.open && strcmp(a.throw_name, "") == 0);

	reset(); /* take from 50: the slider goes to 1023 first, OBS finishes */
	REQUIRE(open_throw() == 0);
	REQUIRE(do_move(T1, 300, 50).status == MFD_TBAR_OK);
	g.writes = g.calls = 0;
	a = do_release(T1, 50, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_OK && g.writes == 1 && g.finished == 1 && g.cancelled == 0 && !g.rec.open);

	reset(); /* already in the zone: no write, the release alone */
	REQUIRE(open_throw() == 0);
	REQUIRE(do_move(T1, 300, 1000).status == MFD_TBAR_OK);
	g.writes = g.calls = 0;
	a = do_release(T1, 1000, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_OK && g.writes == 0 && g.release_calls == 1 && g.finished == 1);

	reset(); /* cancel already in the cancel zone */
	REQUIRE(open_throw() == 0);
	REQUIRE(do_move(T1, 300, 40).status == MFD_TBAR_OK);
	g.writes = g.calls = 0;
	a = do_release(T1, 40, MFD_TBAR_END_CANCEL);
	REQUIRE(a.status == MFD_TBAR_OK && g.writes == 0 && g.cancelled == 1);
	return 0;
}

/* Codex r1 #1: a listener inside the zone write puts another transition on output 0 -> no release, unconfirmed */
static int test_release_revalidates_output(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_SWAP_OUT;
	g.listener_at = 1;
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0 && g.finished == 0);
	/* the transition stopped inside the write: the same */
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_STOP;
	g.listener_at = 1;
	a = do_release(T1, 300, MFD_TBAR_END_CANCEL);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);
	return 0;
}

/* Codex r1 #2: a throw that ended is never taken back under its old name: after a hand, the MIDI path, another
 * transition start; a new name may pick it up */
static int test_old_name_not_reclaimed(void)
{
	for (int way = 0; way < 4; ++way) {
		reset();
		REQUIRE(open_throw() == 0);
		switch (way) {
		case 0: /* a hand moved it */
			g.value = 320;
			mfd_tbar_record_on_value_changed(&g.rec, &g.host, 320);
			break;
		case 1: /* a hand let go */
			mfd_tbar_record_on_slider_released(&g.rec, &g.host);
			g.value = 320;
			break;
		case 2: /* the MIDI path */
			mfd_tbar_record_on_midi_write(&g.rec, &g.host);
			g.value = 320;
			break;
		default: /* another transition started on the same source */
			g.started = true;
			REQUIRE(do_read().status == MFD_TBAR_OK && !g.rec.open);
			g.value = 320;
			break;
		}
		g.started = false;
		REQUIRE(!g.rec.open);
		REQUIRE(do_move(T1, 320, 400).status == MFD_TBAR_NO_THROW && g.calls == 0);
		REQUIRE(do_release(T1, 320, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0);
		REQUIRE(do_move(T2, 320, 400).status == MFD_TBAR_OK && strcmp(g.rec.name, T2) == 0);
	}
	return 0;
}

/* Codex r1 #4: another plugin moves the slider away and back to the written value from inside the job's own write:
 * the job cannot confirm, the record ends, and nothing is released */
static int test_away_and_back(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_AWAY_BACK;
	g.listener_at = 1;
	struct mfd_tbar_answer a = do_move(T1, 300, 500);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.value == 500 && !g.rec.open);
	REQUIRE(do_release(T1, 500, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.release_calls == 0);

	reset(); /* inside a release's zone write */
	REQUIRE(open_throw() == 0);
	g.listener = L_AWAY_BACK;
	g.listener_at = 1;
	a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0 && g.finished == 0);
	return 0;
}

/* Codex r1 #5: after the corrective position for a swapped transition, the transition must still be the swapped one,
 * running */
static int test_swap_then_stop_or_replace(void)
{
	const enum listener_kind kinds[] = {L_STOP, L_SWAP_OUT};
	for (size_t i = 0; i < 2U; ++i) {
		reset();
		g.swap_on_start = true;
		g.listener = kinds[i];
		g.listener_at = 2; /* during the corrective position (another thread) */
		struct mfd_tbar_answer a = do_move(T1, 0, 300);
		REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.set_pos_calls == 1);
	}
	return 0;
}

/* Sonnet [SHOULD]: a transition starting on the record's source inside the write ends the record by the watch alone */
static int test_watch_alone_unconfirms(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_START_AGAIN;
	g.listener_at = 1;
	struct mfd_tbar_answer a = do_move(T1, 300, 500);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED);
	REQUIRE(do_read().status == MFD_TBAR_OK && !g.rec.open);
	return 0;
}

/* Sonnet [MUST] / Codex r1 #6: a late stop from the transition before the throw does not end a throw that has just
 * opened; a real stop does, through the event or the checks at the next request */
static int test_late_stop(void)
{
	/* OBS's queued TRANSITION_STOPPED arrives after the first move opened the throw */
	reset();
	REQUIRE(open_throw() == 0);
	mfd_tbar_record_on_transition_stopped(&g.rec, &g.host);
	REQUIRE(g.rec.open);
	REQUIRE(do_move(T1, 300, 500).status == MFD_TBAR_OK);
	REQUIRE(do_release(T1, 500, MFD_TBAR_END_TAKE).status == MFD_TBAR_OK && g.finished == 1);

	/* Codex r2 #6: a real stop while the transition still looks active part-way (obs_transition_force_stop sends
	 * transition_stop and changes nothing else): the watch heard it, so OBS's event ends the record... */
	reset();
	REQUIRE(open_throw() == 0);
	g.stopped = true;
	mfd_tbar_record_on_transition_stopped(&g.rec, &g.host);
	REQUIRE(!g.rec.open);
	/* ...and so does the next request, without the event */
	reset();
	REQUIRE(open_throw() == 0);
	g.stopped = true;
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0 && !g.rec.open);
	/* a stop heard inside the job's write: unconfirmed, no release */
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_STOP_SIGNAL;
	g.listener_at = 1;
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);

	/* a real stop: the transition is not running any more */
	reset();
	REQUIRE(open_throw() == 0);
	g.active = false;
	mfd_tbar_record_on_transition_stopped(&g.rec, &g.host);
	REQUIRE(!g.rec.open);
	/* at its end (the cursor at 1): the record ends, even with no stop heard */
	reset();
	REQUIRE(open_throw() == 0);
	g.cursor = 1.0f;
	mfd_tbar_record_on_transition_stopped(&g.rec, &g.host);
	REQUIRE(!g.rec.open);
	/* another transition on output 0 */
	reset();
	REQUIRE(open_throw() == 0);
	g.out_src = &SRC_C;
	mfd_tbar_record_on_transition_stopped(&g.rec, &g.host);
	REQUIRE(!g.rec.open);
	/* a stop signal with the cursor at its end, at a request */
	reset();
	REQUIRE(open_throw() == 0);
	g.stopped = true;
	g.cursor = 1.0f;
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.calls == 0);
	return 0;
}

/* agy r1 #1: output 0 emptied inside a write: OBS's release is never called (it would use output 0 unchecked) */
static int test_no_release_without_output(void)
{
	reset(); /* first move: emptied inside setValue, so "did OBS start?" finds nothing */
	g.listener = L_CLEAR_OUT;
	g.listener_at = 1;
	struct mfd_tbar_answer a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0 && g.blocked_writes == 0);
	reset(); /* first move that did not start, output 0 a non-transition: no undo through OBS's release */
	g.obs_starts = false;
	g.listener = L_CLEAR_OUT;
	g.listener_at = 1;
	a = do_move(T1, 0, 100);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);
	reset(); /* release: emptied inside the zone write */
	REQUIRE(open_throw() == 0);
	g.listener = L_CLEAR_OUT;
	g.listener_at = 1;
	a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);
	return 0;
}

/* agy r1 #6: a transition that cannot be watched opens no record */
static int test_watch_failure(void)
{
	reset();
	g.watch_fails = true;
	struct mfd_tbar_answer a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && a.throw_name[0] == '\0');
	reset(); /* taking over: refused before anything is written */
	g.value = 400;
	g.active = true;
	g.watch_fails = true;
	a = do_move(T2, 400, 500);
	REQUIRE(a.status == MFD_TBAR_NO_THROW && g.calls == 0 && !g.rec.open);
	return 0;
}

/* agy r1 #7: a release while someone else blocks the slider's signals is refused */
static int test_release_blocked_signals(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	g.blocked_by_other = true;
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_BUSY && g.calls == 0 && g.rec.open);
	return 0;
}

/* Codex r2 #2: a name that was open is never open again: not after many other throws, not from 0 */
static int test_names_never_free_again(void)
{
	reset();
	REQUIRE(open_throw() == 0); /* T1 */
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	char name[64];
	for (int i = 0; i < 200; ++i) { /* far more than any ring would keep */
		snprintf(name, sizeof(name), "throw-%d", i);
		g.value = 0;
		g.active = false;
		g.tbar_active = false;
		REQUIRE(do_move(name, 0, 300).status == MFD_TBAR_OK);
		REQUIRE(do_release(name, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	}
	REQUIRE(mfd_tbar_record_name_used(&g.rec, T1) && mfd_tbar_record_name_used(&g.rec, "throw-0"));
	/* a delayed takeover under the first name, with a hand's throw running */
	g.value = 400;
	g.active = true;
	g.calls = 0;
	REQUIRE(do_move(T1, 400, 500).status == MFD_TBAR_NO_THROW && g.calls == 0);
	REQUIRE(do_move("throw-7", 400, 500).status == MFD_TBAR_NO_THROW && g.calls == 0);
	/* from 0 under an old name */
	reset();
	REQUIRE(open_throw() == 0);
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	g.calls = 0;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_NO_THROW && g.calls == 0);
	REQUIRE(do_move(T2, 0, 300).status == MFD_TBAR_OK);
	/* a first move refused before it opened leaves its name unused: the app may send it again */
	reset();
	g.same_scene = true;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_NO_START);
	g.same_scene = false;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_OK);
	/* when the list cannot be kept, every name counts as used (a host that cannot raise the epoch: for good) */
	reset();
	g.host.names_forgotten = NULL;
	g.rec.used_full = true;
	REQUIRE(do_move(T2, 0, 300).status == MFD_TBAR_NO_THROW && g.calls == 0);
	REQUIRE(do_read().status == MFD_TBAR_OK && g.rec.used_full);
	REQUIRE(do_move(T2, 0, 300).status == MFD_TBAR_NO_THROW && g.calls == 0);
	return 0;
}

/* The list of used names full: while a throw is open nothing starts over (the open throw goes on, every new name is
 * refused); with none open, the next request starts the list over and raises the epoch in the same step, and a move
 * or release that came through the door with the old epoch is refused as stale before any name is compared */
static int test_names_list_starts_over(void)
{
	reset();
	REQUIRE(open_throw() == 0); /* T1 */
	g.rec.used_full = true;
	REQUIRE(do_move(T1, 300, 400).status == MFD_TBAR_OK && g.rec.open && g.names_forgotten == 0);
	REQUIRE(do_read().status == MFD_TBAR_OK && g.rec.used_full && g.names_forgotten == 0);
	REQUIRE(do_release(T1, 400, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK && !g.rec.open);
	REQUIRE(g.rec.used_full && g.names_forgotten == 0);
	/* none open: a move under an old name (sent before, with the old epoch) is stale, and nothing is written */
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	g.calls = g.writes = 0;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_STALE && g.calls == 0 && g.writes == 0);
	REQUIRE(g.names_forgotten == 1 && !g.rec.used_full && g.rec.used_count == 0);
	/* a release is refused the same way, and so is a takeover */
	reset();
	g.rec.used_full = true;
	g.value = 400;
	g.active = true;
	REQUIRE(do_release(T1, 400, MFD_TBAR_END_TAKE).status == MFD_TBAR_STALE && g.calls == 0);
	REQUIRE(g.names_forgotten == 1);
	reset();
	g.rec.used_full = true;
	g.value = 400;
	g.active = true;
	struct mfd_tbar_answer m = do_move(T1, 400, 500);
	REQUIRE(m.status == MFD_TBAR_STALE && !m.epoch_raised && g.calls == 0 && !g.rec.open);
	/* a read is answered as usual, and starts the list over */
	reset();
	g.rec.used_full = true;
	struct mfd_tbar_answer a = do_read();
	REQUIRE(a.status == MFD_TBAR_OK && a.has_state && g.names_forgotten == 1 && !g.rec.used_full);
	REQUIRE(a.epoch_raised && a.epoch == 41); /* the read answers with the raised epoch */
	REQUIRE(!do_read().epoch_raised);         /* an ordinary read leaves the epoch to the door */
	/* after the read (the new epoch) new throws open again, and a name used since is refused again */
	REQUIRE(do_move(T2, 0, 300).status == MFD_TBAR_OK && g.rec.open);
	REQUIRE(do_release(T2, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	g.calls = 0;
	REQUIRE(do_move(T2, 0, 300).status == MFD_TBAR_NO_THROW && g.calls == 0);
	REQUIRE(g.names_forgotten == 1);
	return 0;
}

/* Codex round 2 on c348cf5, MUST: the list full, an outer release writes; a listener inside that write ends the record
 * and runs an event loop, where a read and a move under the outer throw's name run. The read does not start the list
 * over (another job is in its call), so the move is refused; and the outer release, whose flags the nested jobs must
 * not clear, is unconfirmed and never calls OBS's release. */
static int test_no_start_over_inside_a_job(void)
{
	reset();
	REQUIRE(open_throw() == 0); /* T1, slider at 300 */
	g.rec.used_full = true;
	g.listener = L_NESTED;
	g.listener_at = 1; /* the release's write into the take zone */
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(g.nested_read.status == MFD_TBAR_NESTED && !g.nested_read.epoch_raised && !g.nested_read.has_state);
	REQUIRE(g.names_forgotten == 0 && g.rec.used_full);
	REQUIRE(g.nested_move.status == MFD_TBAR_NESTED && !g.rec.open);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);
	REQUIRE(g.rec.work_depth == 0);
	/* run alone afterwards, a read does start it over */
	REQUIRE(do_read().epoch_raised && g.names_forgotten == 1 && !g.rec.used_full);

	/* only a read comes inside a call that changes no slider value (a first move's corrective position, OBS having
	 * swapped in a scene's transition): it answers tbar_nested without running, as the door does, so it changes
	 * nothing, and the outer move goes on and opens its throw */
	reset();
	g.swap_on_start = true;
	g.listener = L_NESTED_READ;
	g.listener_at = 2; /* 1: the write, 2: the corrective position */
	a = do_move(T1, 0, 300);
	REQUIRE(g.nested_read.status == MFD_TBAR_NESTED && g.set_pos_calls == 1 && g.rec.work_depth == 0);
	REQUIRE(a.status == MFD_TBAR_OK && g.rec.open && strcmp(g.rec.name, T1) == 0 && !g.rec.foreign_seen);

	/* the door started the list over while the job was in a call (its epoch fenced out): no further call */
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_FENCE;
	g.listener_at = 1;
	a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);
	reset();
	g.listener = L_FENCE;
	g.listener_at = 1; /* a first move's write */
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open);
	return 0;
}

/* agy round 11: pre_write repeats the step's read-only checks too: the MIDI path's throw, signals blocked by someone,
 * a parked MIDI command (a first move), and a change of the slider by someone else that came back to the same tick.
 * A change made when the first move's watch begins (after the step's own checks): refused with the step's codes,
 * nothing written, the name not used up. */
static int test_read_only_checks_before_the_write(void)
{
	static const int changes[] = {U_MIDI_THROW, U_BLOCKED, U_PARKED, U_FOREIGN};
	static const enum mfd_tbar_status expected[] = {MFD_TBAR_BUSY, MFD_TBAR_BUSY, MFD_TBAR_BUSY, MFD_TBAR_MOVED};
	for (int k = 0; k < 4; ++k) {
		reset();
		g.on_first_begin = changes[k];
		struct mfd_tbar_answer a = do_move(T1, 0, 300);
		REQUIRE(a.status == expected[k] && g.writes == 0 && g.calls == 0 && !g.rec.open);
		REQUIRE(!mfd_tbar_record_name_used(&g.rec, T1));
	}
	return 0;
}

/* Codex and agy round 13: the job's slider lookup can itself end the open record (another slider found), and the
 * code that runs when its transition is released can change output 0: the answer is read from output 0 as it is after
 * that, for a read that goes on and for a lookup that fails alike */
static int test_lookup_ends_the_record(void)
{
	reset();
	REQUIRE(open_throw() == 0); /* T1 at 300, the transition running */
	g.cursor = 0.3f;
	g.find_ends_record = true;
	g.on_unwatch = U_OUT_STOPPED;
	struct mfd_tbar_answer a = do_read();
	REQUIRE(a.has_state && !a.active && a.cursor == 0.0f && a.throw_name[0] == 0 && !g.rec.open);
	/* the lookup ends the record and then finds no slider */
	reset();
	REQUIRE(open_throw() == 0);
	g.cursor = 0.3f;
	g.find_ends_record = true;
	g.on_unwatch = U_OUT_STOPPED;
	g.slider_passes = false;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_NO_SLIDER && a.has_state && !a.active && a.cursor == 0.0f);
	/* agy round 14: ...and OBS begins to close, or Studio Mode goes off, in that moment: the same checks as after a
	 * lookup that succeeds */
	reset();
	REQUIRE(open_throw() == 0);
	g.find_ends_record = true;
	g.on_unwatch = U_CLOSED;
	g.slider_passes = false;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN && !a.has_state);
	reset();
	REQUIRE(open_throw() == 0);
	g.find_ends_record = true;
	g.on_unwatch = U_STUDIO_OFF;
	g.slider_passes = false;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_NO_STUDIO_MODE && a.has_state);
	/* Sonnet round 14: Studio Mode off at the start ends the open record; output 0 is read after that */
	reset();
	REQUIRE(open_throw() == 0);
	g.cursor = 0.3f;
	g.studio = false;
	g.on_unwatch = U_OUT_STOPPED;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_NO_STUDIO_MODE && a.has_state && !a.active && a.cursor == 0.0f);
	/* output 0 not a transition at the start: the same */
	reset();
	REQUIRE(open_throw() == 0);
	g.out_is_tr = false;
	g.on_unwatch = U_OUT_STOPPED;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_BUSY && a.has_state && !a.active);
	/* Sonnet round 15: OBS begins to close while that record ends: shutting_down, no state */
	reset();
	REQUIRE(open_throw() == 0);
	g.studio = false;
	g.on_unwatch = U_CLOSED;
	a = do_read();
	REQUIRE(a.status == MFD_TBAR_SHUTTING_DOWN && !a.has_state);
	return 0;
}

/* Codex round 15: once a takeover's record has opened, its name is spent, also when its last checks refuse it with
 * nothing written: OBS can end the transition from its own threads while the step checks (here a stop heard right
 * after the record's watch is connected), and a move sent later under the same name must not take over the throw the
 * operator starts after that at the same tick */
static int test_takeover_refused_keeps_its_name(void)
{
	reset();
	g.value = 400;
	g.active = true; /* someone else's throw, no record */
	g.on_midi_check = U_STUDIO_OFF;
	struct mfd_tbar_answer a = do_move(T1, 400, 500);
	REQUIRE(a.status == MFD_TBAR_NO_STUDIO_MODE && g.writes == 0 && !g.rec.open);
	REQUIRE(mfd_tbar_record_name_used(&g.rec, T1));
	/* the transition stops while the takeover is checked: refused, nothing written, the name spent */
	reset();
	g.value = 400;
	g.active = true;
	g.handoff = H_AFTER_STOP;
	a = do_move(T1, 400, 500);
	REQUIRE(a.status != MFD_TBAR_OK && g.writes == 0 && !g.rec.open);
	REQUIRE(mfd_tbar_record_name_used(&g.rec, T1));
	/* the operator starts a new throw at the same tick; the delayed same-name move is refused */
	g.handoff = H_NONE;
	g.value = 400;
	g.active = true;
	g.started = g.stopped = false;
	g.calls = 0;
	a = do_move(T1, 400, 500);
	REQUIRE(a.status == MFD_TBAR_NO_THROW && g.calls == 0 && g.writes == 0 && !g.rec.open);
	REQUIRE(do_release(T1, 400, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.release_calls == 0);
	/* and when it writes and ends unconfirmed, the name stays spent */
	reset();
	g.value = 400;
	g.active = true;
	g.listener = L_MOVE;
	g.listener_at = 1;
	a = do_move(T1, 400, 500);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && mfd_tbar_record_name_used(&g.rec, T1));
	return 0;
}

/* Codex round 12: a first move's name is used from its write on. A first move that wrote and ended unconfirmed (here
 * another plugin moved the slider inside the write) keeps its name used, so a move sent earlier under that name cannot
 * take over the throw the operator started in its place at the matching tick, and no release can act under it. A
 * first move that OBS cleanly did not start gives its name back. */
static int test_first_move_name_reserved(void)
{
	reset();
	g.listener = L_MOVE;
	g.listener_at = 1;
	struct mfd_tbar_answer a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open);
	REQUIRE(mfd_tbar_record_name_used(&g.rec, T1));
	/* the operator's own throw now runs, the slider at 400 */
	g.value = 400;
	g.active = true;
	g.calls = g.writes = 0;
	REQUIRE(do_move(T1, 400, 500).status == MFD_TBAR_NO_THROW && g.calls == 0 && !g.rec.open);
	REQUIRE(do_release(T1, 400, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.release_calls == 0);
	/* a new name may take it over */
	REQUIRE(do_move(T2, 400, 500).status == MFD_TBAR_OK && g.rec.open);
	/* OBS did not start (the undo ran cleanly): the name is free again */
	reset();
	g.obs_starts = false;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_NO_START && !mfd_tbar_record_name_used(&g.rec, T1));
	g.obs_starts = true;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_OK && g.rec.open);
	return 0;
}

/* Codex round 10: a listener blocks the slider's signals during the release's own write into the end zone (and
 * leaves them blocked): OBS's release would unblock them, so it is not called: unconfirmed. Also after a move's write,
 * and after a first move's write. */
static int test_signals_blocked_during_the_write(void)
{
	reset();
	REQUIRE(open_throw() == 0); /* T1 at 300 */
	g.listener = L_BLOCK_SIGNALS;
	g.listener_at = 1; /* the write to 1023 */
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.writes == 1 && g.release_calls == 0 && !g.rec.open);
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_BLOCK_SIGNALS;
	g.listener_at = 1;
	a = do_move(T1, 300, 400);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open);
	reset();
	g.listener = L_BLOCK_SIGNALS;
	g.listener_at = 1;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.release_calls == 0);
	return 0;
}

/* Sonnet round 10: pre_write reached in a release and a move from above 0, with a change made by code that runs in
 * a host call after the step's own checks: the exact refusal, nothing written or released; tbar_stale and
 * shutting_down carry no state */
static int test_changes_just_before_the_write(void)
{
	static const int changes[] = {U_STUDIO_OFF,     U_SLIDER_REPLACED, U_SLIDER_MOVED,
				      U_SLIDER_CHANGED, U_FENCED,          U_CLOSED};
	/* a replaced slider is caught already by the step's own record check (the throw is bound to its slider) */
	static const enum mfd_tbar_status expected[] = {MFD_TBAR_NO_STUDIO_MODE, MFD_TBAR_NO_THROW,
							MFD_TBAR_MOVED,          MFD_TBAR_NO_SLIDER,
							MFD_TBAR_STALE,          MFD_TBAR_SHUTTING_DOWN};
	for (int k = 0; k < 6; ++k) {
		for (int release = 0; release < 2; ++release) {
			reset();
			REQUIRE(open_throw() == 0); /* T1 at 300 */
			g.on_midi_check = changes[k];
			struct mfd_tbar_answer a = release ? do_release(T1, 300, MFD_TBAR_END_TAKE)
							   : do_move(T1, 300, 400);
			REQUIRE(a.status == expected[k]);
			REQUIRE(g.writes == 0 && g.release_calls == 0 && g.calls == 0);
			REQUIRE(!g.rec.open ||
				expected[k] == MFD_TBAR_NO_THROW); /* pre_write's refusals end the record */
			if (expected[k] == MFD_TBAR_MOVED) {
				REQUIRE(a.has_actual && a.actual == 650);
			}
			const bool stateless = expected[k] == MFD_TBAR_STALE || expected[k] == MFD_TBAR_SHUTTING_DOWN;
			REQUIRE(a.has_state == !stateless);
		}
	}
	return 0;
}

/* Codex round 9, MUST: ending a record (at the start of a request) releases its transition, and the code that runs
 * then can change the slider, Studio Mode or output 0 after the job looked. Everything is read again just before the
 * first write: the request is refused and nothing is written. */
static int test_changes_during_record_cleanup(void)
{
	static const int kinds[] = {U_SLIDER_CHANGED, U_STUDIO_OFF, U_SLIDER_REPLACED, U_SLIDER_MOVED};
	static const enum mfd_tbar_status expected[] = {MFD_TBAR_NO_SLIDER, MFD_TBAR_NO_STUDIO_MODE, MFD_TBAR_NO_SLIDER,
							MFD_TBAR_MOVED};
	for (int k = 0; k < 4; ++k) {
		/* a takeover: the open record ends at the start of the request (its transition started again), the
		 * running transition is taken over under a new name, and the slider changes in between */
		reset();
		REQUIRE(open_throw() == 0); /* T1 at 300 */
		g.started = true;
		g.on_unwatch = kinds[k];
		struct mfd_tbar_answer a = do_move(T2, 300, 400);
		REQUIRE(a.status == expected[k] && g.writes == 0 && g.calls == 0 && !g.rec.open);
		if (expected[k] == MFD_TBAR_MOVED) {
			REQUIRE(a.has_actual && a.actual == 650);
		}
		/* agy round 9: refused before the takeover opened, so its name is not used up */
		REQUIRE(!mfd_tbar_record_name_used(&g.rec, T2));
		/* a read whose record ends at the start: it answers from what is there after the cleanup, never ok from
		 * the old state */
		reset();
		REQUIRE(open_throw() == 0);
		g.started = true;
		g.on_unwatch = kinds[k];
		a = do_read();
		if (kinds[k] == U_SLIDER_MOVED) {
			REQUIRE(a.status == MFD_TBAR_OK && a.has_tick && a.tick == 650);
		} else {
			REQUIRE(a.status == expected[k] && !a.has_tick);
		}
		/* a release whose record ends at the start for the same reason: refused, nothing written or released */
		reset();
		REQUIRE(open_throw() == 0);
		g.stopped = true; /* the record's transition stopped: the record ends, and with it the release */
		g.on_unwatch = kinds[k];
		a = do_release(T1, 300, MFD_TBAR_END_TAKE);
		REQUIRE(a.status != MFD_TBAR_OK && a.status != MFD_TBAR_UNCONFIRMED);
		REQUIRE(g.writes == 0 && g.release_calls == 0);
	}
	/* a first move: the old record ends (its slider back at 0) and another transition is put on output 0 meanwhile:
	 * output 0 is read again after the cleanup, so the move checks, and starts, the transition that is there now */
	reset();
	REQUIRE(open_throw() == 0);
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	g.on_unwatch = U_OUT_SWAP;
	struct mfd_tbar_answer a = do_move(T2, 0, 300);
	REQUIRE(a.status == MFD_TBAR_OK && g.rec.open && g.rec.source == &SRC_C);
	/* and when the transition changes later, after the step looked (a host call just before the write): refused,
	 * nothing written, the name still free */
	reset();
	g.on_midi_check = U_OUT_SWAP;
	g.out_src = &SRC_A;
	a = do_move(T2, 0, 300);
	REQUIRE(a.status == MFD_TBAR_BUSY && g.writes == 0 && !g.rec.open);
	REQUIRE(!mfd_tbar_record_name_used(&g.rec, T2)); /* it may be sent again */
	/* the same first move with nothing changing in the cleanup goes through */
	reset();
	REQUIRE(open_throw() == 0);
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	REQUIRE(do_move(T2, 0, 300).status == MFD_TBAR_OK && g.writes == 1 && g.rec.open);
	return 0;
}

/* Codex round 6, MUST: a throw is bound to the slider it opened on. Another slider recognised in its place, at the same
 * tick and with the same transition running, ends the record: the old name no longer moves or releases anything, at
 * the next request or inside a job's own call */
static int test_throw_bound_to_its_slider(void)
{
	reset();
	REQUIRE(open_throw() == 0); /* T1 at 300 */
	REQUIRE(g.rec.slider_gen == 1);
	++g.slider_gen; /* replaced between requests */
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_NO_THROW && g.calls == 0 && g.release_calls == 0 && !g.rec.open);
	REQUIRE(a.has_state && a.throw_name[0] == '\0');
	REQUIRE(do_move(T1, 300, 400).status == MFD_TBAR_NO_THROW && g.calls == 0);
	/* a new name may take the running transition over, on the new slider */
	REQUIRE(do_move(T2, 300, 400).status == MFD_TBAR_OK && g.rec.open && g.rec.slider_gen == 2);

	/* replaced inside the release's own write: the re-check fails, OBS's release is never called */
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_REPLACE_SLIDER;
	g.listener_at = 1;
	a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0 && !g.rec.open);
	/* and inside a move's write */
	reset();
	REQUIRE(open_throw() == 0);
	g.listener = L_REPLACE_SLIDER;
	g.listener_at = 1;
	a = do_move(T1, 300, 400);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open);
	/* a first move whose slider is replaced inside its write opens nothing: its re-check compares the slider the job
	 * started on, before any record exists */
	reset();
	g.listener = L_REPLACE_SLIDER;
	g.listener_at = 1;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.set_pos_calls == 0);
	REQUIRE(mfd_tbar_record_name_used(&g.rec, T1)); /* never opened, but it wrote: its name stays used */
	return 0;
}

#ifdef MFD_TEST_SMALL_LIST
/* Codex round 6: the list of used names filled through remember_name itself (built with a list of 128): the throw
 * that fills it still opens and goes on, every new name is refused while it is open, and once it has ended the next
 * request starts the list over with the epoch raised (that move refused as stale), after which new names open again */
static int test_small_list_fills_and_starts_over(void)
{
	reset();
	char name[64];
	for (int i = 0; i < 128; ++i) {
		snprintf(name, sizeof(name), "n-%d", i);
		g.value = 0;
		g.active = false;
		g.tbar_active = false;
		REQUIRE(do_move(name, 0, 300).status == MFD_TBAR_OK);
		REQUIRE(do_release(name, 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	}
	REQUIRE(g.rec.used_count == 128 && !g.rec.used_full && g.names_forgotten == 0);
	REQUIRE(mfd_tbar_record_name_used(&g.rec, "n-0") && mfd_tbar_record_name_used(&g.rec, "n-127"));
	/* the 129th throw opens; remembering its name finds the list full */
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	REQUIRE(do_move("n-128", 0, 300).status == MFD_TBAR_OK && g.rec.open);
	REQUIRE(g.rec.used_full && g.names_forgotten == 0);
	/* fails closed while it is open: every name counts as used, and a new one is refused before anything is written */
	g.calls = 0;
	REQUIRE(do_move("fresh", 300, 400).status == MFD_TBAR_NO_THROW && g.calls == 0);
	REQUIRE(mfd_tbar_record_name_used(&g.rec, "never-seen") && mfd_tbar_record_name_used(&g.rec, "fresh"));
	REQUIRE(do_read().status == MFD_TBAR_OK && g.rec.used_full && g.names_forgotten == 0);
	/* the open throw itself goes on and ends */
	REQUIRE(do_move("n-128", 300, 400).status == MFD_TBAR_OK);
	REQUIRE(do_release("n-128", 400, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK && !g.rec.open);
	REQUIRE(g.rec.used_full && g.names_forgotten == 0);
	/* no throw open: the next request starts the list over and raises the epoch; that move is stale */
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	g.calls = 0;
	REQUIRE(do_move("fresh", 0, 300).status == MFD_TBAR_STALE && g.calls == 0);
	REQUIRE(g.names_forgotten == 1 && !g.rec.used_full && g.rec.used_count == 0);
	/* after the app reads again, new names open, and a name used since is refused again */
	REQUIRE(do_read().status == MFD_TBAR_OK && g.names_forgotten == 1);
	REQUIRE(do_move("fresh", 0, 300).status == MFD_TBAR_OK && g.rec.open);
	REQUIRE(do_release("fresh", 300, MFD_TBAR_END_CANCEL).status == MFD_TBAR_OK);
	g.value = 0;
	g.active = false;
	g.tbar_active = false;
	REQUIRE(do_move("fresh", 0, 300).status == MFD_TBAR_NO_THROW);
	return 0;
}
#endif

/* Sonnet r2: OBS 33's release and position calls do not emit valueChanged, so the job's own release is not foreign;
 * an OBS that did would make the release unconfirmed (it fails closed) */
static int test_obs_own_slider_changes(void)
{
	reset();
	REQUIRE(open_throw() == 0);
	REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_OK && !g.rec.foreign_seen);
	reset();
	g.swap_on_start = true;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_OK && g.set_pos_calls == 1 && !g.rec.foreign_seen);
	reset();
	REQUIRE(open_throw() == 0);
	g.release_emits = true;
	struct mfd_tbar_answer a = do_release(T1, 300, MFD_TBAR_END_TAKE);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 1);
	return 0;
}

/* Codex final #1: a listener inside the first write replaces the transition on the same source (a stop, then a start
 * again), or starts another: the record cannot tell that throw from the write's own, so none opens */
static int test_first_write_replaced(void)
{
	/* the plain first move: one start heard, the watch ended */
	reset();
	REQUIRE(open_throw() == 0);
	REQUIRE(g.first_begins == 1 && g.first_ends == 1 && !g.first_watching);
	/* a move from above 0 does not use it */
	REQUIRE(do_move(T1, 300, 500).status == MFD_TBAR_OK && g.first_begins == 1);

	const enum listener_kind kinds[] = {L_REPLACE, L_START_OTHER, L_STOP_ONLY};
	for (size_t i = 0; i < 3U; ++i) {
		reset();
		g.listener = kinds[i];
		g.listener_at = 1; /* inside setValue, after OBS's TBarChanged started the transition */
		struct mfd_tbar_answer a = do_move(T1, 0, 300);
		REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && a.throw_name[0] == '\0');
		REQUIRE(g.release_calls == 0 && g.first_ends == 1 && !g.first_watching);
		/* the name was never open: no later request can act on the replacement under it */
		REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.release_calls == 0);
	}

	/* a scene's own transition swapped in, then replaced inside the corrective position */
	reset();
	g.swap_on_start = true;
	g.listener = L_REPLACE;
	g.listener_at = 2;
	struct mfd_tbar_answer a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.set_pos_calls == 1 && g.first_ends == 1);

	/* Codex final r1: a stop and a start on another thread while the record's watch is being connected, before
	 * or after it connects, are heard by one watch or the other (they overlap); a stop alone just after, too */
	for (int k = H_BEFORE; k <= H_AFTER_REPLACE; ++k) {
		reset();
		g.handoff = k;
		a = do_move(T1, 0, 300);
		REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && !g.watching && g.first_ends == 1);
		REQUIRE(do_release(T1, 300, MFD_TBAR_END_TAKE).status == MFD_TBAR_NO_THROW && g.release_calls == 0);
	}

	/* agy final r1 #3: the transition the write started is stopped at once by a listener (not active afterwards):
	 * not "did not start", and no undo through OBS's release */
	reset();
	g.listener = L_START_STOP;
	g.listener_at = 1;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.release_calls == 0 && g.blocked_writes == 0);
	/* OBS really did not start: the undo still runs */
	reset();
	g.obs_starts = false;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_NO_START && g.release_calls == 1);
	/* ...but not when the transitions could not all be watched */
	reset();
	g.obs_starts = false;
	g.first_watch_fails = true;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0);

	/* Codex final r2 #3: the write's transition replaced by one on another source: refused before the corrective
	 * position is written to it */
	reset();
	g.listener = L_SWAP_START;
	g.listener_at = 1;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.set_pos_calls == 0 && g.release_calls == 0);

	/* Codex final r2 #4: OBS did not start, but a start comes from another thread after that check: during the
	 * undo's write (OBS's cancel is not called), or during the cancel (not reported as "did not start") */
	reset();
	g.obs_starts = false;
	g.start_during_undo = 1;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.blocked_writes == 1 && g.release_calls == 0);
	reset();
	g.obs_starts = false;
	g.start_during_undo = 2;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 1);

	/* Codex final r3 #5: another thread replaces the swapped transition right after the check: the corrective
	 * position goes to the transition checked (the replacement is untouched), and the move is unconfirmed */
	reset();
	g.swap_on_start = true;
	g.replace_after_one_start = 1;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.set_pos_calls == 1);
	REQUIRE(g.set_time_on == &SRC_B && g.out_src == &SRC_C && g.cursor == 0.5f);
	/* the plain swapped move: the corrective position goes to the swapped transition */
	reset();
	g.swap_on_start = true;
	REQUIRE(do_move(T1, 0, 300).status == MFD_TBAR_OK && g.set_time_on == &SRC_B);

	/* Codex final r3 #4: another thread puts a running transition on output 0 right after the last watch check
	 * before OBS's cancel: the cancel is not called (the T-bar is left to the operator) */
	reset();
	g.obs_starts = false;
	g.start_after_no_start = 2; /* 1: "did OBS start?", 2: just before the cancel */
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && g.release_calls == 0 && g.out_src == &SRC_C && g.active);

	/* the transitions could not all be watched: nothing to confirm with */
	reset();
	g.first_watch_fails = true;
	a = do_move(T1, 0, 300);
	REQUIRE(a.status == MFD_TBAR_UNCONFIRMED && !g.rec.open && g.first_ends == 1);
	return 0;
}

/* The first watch's rule by itself */
static int test_first_watch_rule(void)
{
	struct mfd_tbar_first_watch w;
	mfd_tbar_first_watch_reset(&w);
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, &SRC_A)); /* nothing heard */
	mfd_tbar_first_watch_on_stop(&w, &SRC_A);             /* an earlier transition's end */
	mfd_tbar_first_watch_on_start(&w, &SRC_A);
	REQUIRE(mfd_tbar_first_watch_one_start(&w, &SRC_A));
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, &SRC_B)); /* started elsewhere */
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, NULL));
	mfd_tbar_first_watch_on_stop(&w, &SRC_B); /* a stop on another transition */
	REQUIRE(mfd_tbar_first_watch_one_start(&w, &SRC_A));
	mfd_tbar_first_watch_on_stop(&w, &SRC_A); /* stopped after its start */
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, &SRC_A));
	mfd_tbar_first_watch_reset(&w);
	mfd_tbar_first_watch_on_start(&w, &SRC_A);
	mfd_tbar_first_watch_on_start(&w, &SRC_A); /* started twice */
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, &SRC_A));
	for (int i = 0; i < 10; ++i) {
		mfd_tbar_first_watch_on_start(&w, &SRC_A);
	}
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, &SRC_A));
	mfd_tbar_first_watch_reset(&w);
	mfd_tbar_first_watch_on_start(&w, &SRC_A);
	mfd_tbar_first_watch_uncertain(&w);
	REQUIRE(!mfd_tbar_first_watch_one_start(&w, &SRC_A));
	return 0;
}

int main(void)
{
#ifdef MFD_TEST_SMALL_LIST
	REQUIRE(test_small_list_fills_and_starts_over() == 0);
	mfd_tbar_record_free(&g.rec);
	printf("test-tbar-work (list of %u): PASS\n", (unsigned)MFD_TBAR_USED_MAX);
#else
	REQUIRE(test_throw_bound_to_its_slider() == 0);
	REQUIRE(test_changes_during_record_cleanup() == 0);
	REQUIRE(test_changes_just_before_the_write() == 0);
	REQUIRE(test_signals_blocked_during_the_write() == 0);
	REQUIRE(test_read_only_checks_before_the_write() == 0);
	REQUIRE(test_first_move_name_reserved() == 0);
	REQUIRE(test_lookup_ends_the_record() == 0);
	REQUIRE(test_takeover_refused_keeps_its_name() == 0);
	REQUIRE(test_answers_carry_state() == 0);
	REQUIRE(test_move_order() == 0);
	REQUIRE(test_move_from_zero_busy() == 0);
	REQUIRE(test_same_scene() == 0);
	REQUIRE(test_not_started_undone() == 0);
	REQUIRE(test_swapped_transition() == 0);
	REQUIRE(test_plain_write() == 0);
	REQUIRE(test_rechecks() == 0);
	REQUIRE(test_record_opens() == 0);
	REQUIRE(test_record_ends() == 0);
	REQUIRE(test_record_names() == 0);
	REQUIRE(test_release_needs_open_record() == 0);
	REQUIRE(test_release_zones() == 0);
	REQUIRE(test_release_revalidates_output() == 0);
	REQUIRE(test_old_name_not_reclaimed() == 0);
	REQUIRE(test_away_and_back() == 0);
	REQUIRE(test_swap_then_stop_or_replace() == 0);
	REQUIRE(test_watch_alone_unconfirms() == 0);
	REQUIRE(test_late_stop() == 0);
	REQUIRE(test_no_release_without_output() == 0);
	REQUIRE(test_watch_failure() == 0);
	REQUIRE(test_release_blocked_signals() == 0);
	REQUIRE(test_names_never_free_again() == 0);
	REQUIRE(test_names_list_starts_over() == 0);
	REQUIRE(test_no_start_over_inside_a_job() == 0);
	REQUIRE(test_obs_own_slider_changes() == 0);
	REQUIRE(test_first_write_replaced() == 0);
	REQUIRE(test_first_watch_rule() == 0);
	mfd_tbar_record_free(&g.rec);
	printf("test-tbar-work: PASS\n");
#endif
	return 0;
}
