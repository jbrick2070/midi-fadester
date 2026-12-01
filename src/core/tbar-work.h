/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * The T-bar requests' work on OBS's thread (T-bar design v7, sections 3.3 and 3.4): the throw record and the steps of
 * tbar_read, tbar_move and tbar_release. Every touch of OBS goes through struct mfd_tbar_host, which obs/mfd-tbar.cpp
 * fills with the real slider and frontend calls, and tests/test-tbar-work.c with a stand-in that can do anything from
 * inside a call. Plain C, no OBS calls (R-TST-1). Everything here runs on OBS's thread only.
 */

#include "core/tbar-client.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Output 0 as the work sees it. `source` is an identity to compare, never followed. */
struct mfd_tbar_out0 {
	bool present;
	bool is_transition;
	const void *source; /* the host keeps it alive until the job (or the event) is over */
	bool active;        /* obs_transition_is_active */
	float cursor;       /* obs_transition_get_time, 0..1 */
};

struct mfd_tbar_host {
	void *ctx;
	bool (*closed)(void *ctx);      /* the T-bar requests were closed (exit or shutdown) */
	bool (*studio_mode)(void *ctx); /* obs_frontend_preview_program_mode_active */
	void (*output0)(void *ctx, struct mfd_tbar_out0 *out);
	/* The slider of section 3.5: the cached one when it still passes, else looked up once more. */
	bool (*slider_find)(void *ctx);
	/* The same slider is still alive and still passes 3.5 (no new lookup). */
	bool (*slider_still_ok)(void *ctx);
	int (*slider_value)(void *ctx);
	int (*slider_max)(void *ctx);
	bool (*slider_signals_blocked)(void *ctx);
	/* setValue; with block_signals its signals are blocked for the write. */
	void (*slider_write)(void *ctx, int value, bool block_signals);
	/* The corrective position of a first move whose transition OBS swapped (3.4 step 12), on that transition only:
	 * obs_transition_set_manual_time(source, clamp(value / 1024, 0.01, 0.99)), as OBS's TBarChanged sets it. Not
	 * obs_frontend_set_tbar_position, which acts on whatever is on output 0 when it runs. `source` is a transition
	 * output 0 held in this job (the host keeps it alive), so it can be followed here. */
	void (*set_transition_time)(void *ctx, const void *source, int value);
	void (*release_tbar)(void *ctx);      /* obs_frontend_release_tbar */
	bool (*midi_throw_active)(void *ctx); /* the MIDI path's throw, or its wait for the end */
	bool (*midi_parked)(void *ctx);       /* a MIDI command parked until a transition ends */
	bool (*preview_is_program)(void *ctx);
	/* The record's watch on its transition's signals. The watch holds the transition while it lasts. */
	void (*watch)(void *ctx, const void *source);
	void (*unwatch)(void *ctx);
	bool (*watch_started)(void *ctx); /* transition_start came since watch(), or it could not be watched */
	bool (*watch_stopped)(void *ctx); /* transition_stop or transition_video_stop came since watch() */
	/*
	 * The first write's watch (a move from 0): from just before the write until after the record's own watch is
	 * connected (the two overlap, so nothing in between is missed), every transition_start, transition_stop and
	 * transition_video_stop on output 0's transition and on every transition OBS could put there, fed to struct
	 * mfd_tbar_first_watch below. first_watch_one_start answers mfd_tbar_first_watch_one_start for `source`.
	 */
	void (*first_watch_begin)(void *ctx);
	void (*first_watch_end)(void *ctx);
	bool (*first_watch_one_start)(void *ctx, const void *source);
	bool (*first_watch_no_start)(void *ctx); /* mfd_tbar_first_watch_no_start */
	/* The list of used names starts over (see MFD_TBAR_USED_MAX): raises the door's epoch, so every move and release
	 * sent before is refused as stale, also one already queued behind this job (the door checks it again when such a
	 * job starts). Returns the epoch it raised to, or 0 when it did not raise it (another job is under way): then the
	 * list stays full. Never called from a job running inside another one. NULL: the list never starts over (every
	 * name stays used once it is full). */
	uint64_t (*names_forgotten)(void *ctx);
	/* The list of used names started over after this job came through the door (a move or release only): it may not
	 * act any more. Checked at every re-check. NULL: never. */
	bool (*job_fenced_out)(void *ctx);
	/* The generation of the slider this job found (slider_find): a number that changes whenever the recognised slider
	 * is another object (also one made at the same address after the old one was destroyed); 0 for none. A throw is
	 * bound to the slider it opened on: when OBS's T-bar is replaced (even at the same tick, with the same transition
	 * running), the record ends. NULL: not checked. */
	uint64_t (*slider_generation)(void *ctx);
};

/*
 * What the first write's watch heard. The write itself starts exactly one transition (OBS's TBarChanged, through
 * obs_transition_start, possibly on a scene's own transition it swapped onto output 0). Anything more (a second start,
 * a stop on that transition after its start, a start on another one) means someone replaced or ended it from inside the
 * write: the throw cannot be told apart from theirs, and no record opens. Stops heard before the start are the end of
 * an earlier transition and do not count.
 */
struct mfd_tbar_first_watch {
	bool uncertain; /* a transition could not be watched */
	unsigned starts;
	const void *started; /* where the first start came */
	bool stop_after_start;
};

void mfd_tbar_first_watch_reset(struct mfd_tbar_first_watch *w);
/* Not all of OBS's transitions could be watched: the watch confirms nothing. */
void mfd_tbar_first_watch_uncertain(struct mfd_tbar_first_watch *w);
void mfd_tbar_first_watch_on_start(struct mfd_tbar_first_watch *w, const void *source);
void mfd_tbar_first_watch_on_stop(struct mfd_tbar_first_watch *w, const void *source);
/* Exactly one start was heard, on `source`, and no stop on it after that start. */
bool mfd_tbar_first_watch_one_start(const struct mfd_tbar_first_watch *w, const void *source);
/* Nothing started at all, and every transition was watched: OBS really did not start (the write can be undone). */
bool mfd_tbar_first_watch_no_start(const struct mfd_tbar_first_watch *w);

/* The most names of earlier throws kept at once. When the list is full (or memory runs out) every name counts as used:
 * no new throw opens, rather than an old name becoming free again. At the next request with no throw open, run when
 * no other job is under way (never inside another job's call into OBS), the list starts over, and in the same step the
 * door's epoch is raised (names_forgotten): every move and release an app sent before is refused as stale (that
 * request included, any already queued behind it, and one still running fails its next re-check), so the app reads
 * again and goes by what the read shows. A read that starts the list over answers with the raised epoch. A name stays refused
 * for as long as the epoch it was used in can still act. */
#ifndef MFD_TBAR_USED_MAX /* the tests build core/tbar-work.c with a small one */
#define MFD_TBAR_USED_MAX (1u << 20)
#endif

/* The one throw Midi Fadester keeps: open or not, its name, and output 0's transition when it opened (3.3). */
struct mfd_tbar_record {
	bool open;
	char name[MFD_TBAR_THROW_BUF];
	const void *source;
	uint64_t slider_gen;     /* the slider it opened on (mfd_tbar_host.slider_generation) */
	uint64_t job_slider_gen; /* the slider the job under way found at its start */
	/* The job's own write: the first valueChanged with the value it set is its own; any other is foreign. */
	bool own_write;
	int own_expected;
	bool own_seen;
	bool foreign_seen; /* a slider change that was not the job's own, since the job began */
	/* every name that has been open in this OBS run, since the list last started over (64-bit hashes: a collision
	 * only refuses) */
	uint64_t *used;
	size_t used_count;
	size_t used_cap;
	bool used_full;
	int work_depth; /* 1 while a job's work runs; a job arriving then (inside its call) answers tbar_nested */
};

/* The answer from OBS's thread; the door adds the epoch, unless the work raised it (epoch_raised). */
struct mfd_tbar_answer {
	enum mfd_tbar_status status;
	uint64_t epoch;
	bool epoch_raised; /* a read that started the list of used names over: `epoch` is the raised one, kept */
	bool has_state;    /* throw, active and cursor below were read on OBS's thread */
	char throw_name[MFD_TBAR_THROW_BUF];
	bool active;
	float cursor;
	bool has_tick;
	int tick;
	int max; /* tbar_read only */
	bool has_actual;
	int actual; /* tbar_moved */
};

void mfd_tbar_record_init(struct mfd_tbar_record *r);
/* Frees the record's list of names (module unload). Safe on a record that is all zero. */
void mfd_tbar_record_free(struct mfd_tbar_record *r);
/* Whether a throw of this name has been open in this OBS run (tests). */
bool mfd_tbar_record_name_used(const struct mfd_tbar_record *r, const char *name);
/* Ends the record at once (and stops its watch). Nothing happens when none is open. */
void mfd_tbar_record_end(struct mfd_tbar_record *r, const struct mfd_tbar_host *h);
/* The slider's valueChanged: ends the record unless it is the job's own write (its first change, to the value it
 * set). Any other change, also one made from inside the job's own write, is foreign: the job cannot confirm. */
void mfd_tbar_record_on_value_changed(struct mfd_tbar_record *r, const struct mfd_tbar_host *h, int value);
/* The slider's sliderReleased (a hand let go): ends the record. */
void mfd_tbar_record_on_slider_released(struct mfd_tbar_record *r, const struct mfd_tbar_host *h);
/* Midi Fadester's MIDI path is about to write the T-bar: ends the record. */
void mfd_tbar_record_on_midi_write(struct mfd_tbar_record *r, const struct mfd_tbar_host *h);
/*
 * OBS says a transition stopped (OBS_FRONTEND_EVENT_TRANSITION_STOPPED). OBS queues that event from the transition's
 * transition_video_stop signal, so it can come after the throw opened, from the transition before it (as the MIDI path
 * found, C-03). The record's watch hears the same signal (and transition_stop) on its transition from the moment the
 * record opened: when the watch heard no stop and no start, and the record's transition is still on output 0 and
 * running, the event was sent before this throw and the record stays. In every other case it ends.
 */
void mfd_tbar_record_on_transition_stopped(struct mfd_tbar_record *r, const struct mfd_tbar_host *h);

/* One request's whole work (section 3.4). */
void mfd_tbar_work(const struct mfd_tbar_host *h, struct mfd_tbar_record *r, const struct mfd_tbar_request *req,
		   struct mfd_tbar_answer *a);

#ifdef __cplusplus
}
#endif
