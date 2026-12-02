/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * OBS's T-bar for Fadester's apps, through three obs-websocket vendor requests: tbar_read, tbar_move and tbar_release
 * (T-bar design v7, section 2). This file holds what needs no OBS: the requests' parameters and their rules, the
 * answers' codes, and the fence (one counter for the OBS run, raised by a fenced read; a move or release that names
 * another value is refused at the door). Plain C, no OBS calls (R-TST-1), so tests/test-tbar-client.c runs it as is.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MFD_TBAR_MAX_TICK 1023
#define MFD_TBAR_ZONE 102                                          /* OBS's T_BAR_CLAMP: 1024 / 10 */
#define MFD_TBAR_TAKE_ZONE_MIN (MFD_TBAR_MAX_TICK - MFD_TBAR_ZONE) /* 921..1023: OBS finishes */
#define MFD_TBAR_CANCEL_ZONE_MAX MFD_TBAR_ZONE                     /* 0..102: OBS cancels */
#define MFD_TBAR_THROW_MAX_CHARS 64
#define MFD_TBAR_THROW_BUF (MFD_TBAR_THROW_MAX_CHARS * 4 + 1) /* UTF-8, at most four bytes a character */
/* The largest epoch a request may name: every whole number up to it is exact in a double. */
#define MFD_TBAR_EPOCH_MAX 9007199254740992.0

enum mfd_tbar_kind {
	MFD_TBAR_READ = 0,
	MFD_TBAR_MOVE,
	MFD_TBAR_RELEASE,
};

enum mfd_tbar_end {
	MFD_TBAR_END_NONE = 0,
	MFD_TBAR_END_TAKE,   /* "take": the slider goes to 1023, OBS finishes */
	MFD_TBAR_END_CANCEL, /* "cancel": the slider goes to 1, OBS cancels */
};

/* The answer's error_code (section 2). Every one but OK and UNCONFIRMED means nothing was written. */
enum mfd_tbar_status {
	MFD_TBAR_OK = 0,
	MFD_TBAR_MOVED,             /* tbar_moved (+ actual): the slider is not at `from` */
	MFD_TBAR_NO_THROW,          /* tbar_no_throw: no throw of that name is open */
	MFD_TBAR_NO_STUDIO_MODE,    /* tbar_no_studio_mode */
	MFD_TBAR_NO_SLIDER,         /* tbar_no_slider: Studio Mode is on, the slider was not recognised */
	MFD_TBAR_BUSY,              /* tbar_busy: another transition, a MIDI throw, or a collection change */
	MFD_TBAR_NO_START,          /* tbar_no_start: a first move that did not start (undone) */
	MFD_TBAR_STALE,             /* tbar_stale: the request's epoch is not the current one */
	MFD_TBAR_TIMEOUT,           /* tbar_timeout: OBS's thread did not start the job in time */
	MFD_TBAR_SHUTTING_DOWN,     /* shutting_down */
	MFD_TBAR_MISSING_PARAMETER, /* missing_parameter */
	MFD_TBAR_INVALID_PARAMETER, /* invalid_parameter */
	MFD_TBAR_UNCONFIRMED,       /* tbar_unconfirmed: a write was started and did not end cleanly */
	/* tbar_nested: the job's turn came while another job was still in a call into OBS (an event loop spun there); its
	 * work did not run. Never "answered from OBS's thread": a read answered so proves no fence. Nothing was written, but
	 * clients may count a move or release answered so as unclear (it is no code they know as "nothing written"). */
	MFD_TBAR_NESTED,
	MFD_TBAR_STATUS_COUNT
};

const char *mfd_tbar_status_code(enum mfd_tbar_status status);
/* One English sentence for the reply's "error" and "comment" (clients word it themselves from error_code). */
const char *mfd_tbar_status_sentence(enum mfd_tbar_status status);
/* True for every refusal that wrote nothing: all codes but OK and UNCONFIRMED. */
bool mfd_tbar_status_wrote_nothing(enum mfd_tbar_status status);

/* One parameter as read from the request's JSON, before the rules. */
struct mfd_tbar_number_in {
	bool present;
	bool is_number;
	bool is_int; /* libobs holds it as an integer */
	long long int_value;
	double double_value;
};

struct mfd_tbar_string_in {
	bool present;
	bool is_string;
	const char *value;
};

struct mfd_tbar_bool_in {
	bool present;
	bool is_bool;
	bool value;
};

struct mfd_tbar_request_in {
	enum mfd_tbar_kind kind;
	struct mfd_tbar_bool_in fence;
	struct mfd_tbar_number_in epoch;
	struct mfd_tbar_string_in throw_name;
	struct mfd_tbar_number_in from;
	struct mfd_tbar_number_in to;
	struct mfd_tbar_string_in end;
};

struct mfd_tbar_request {
	enum mfd_tbar_kind kind;
	bool fence;     /* tbar_read */
	uint64_t epoch; /* tbar_move, tbar_release */
	char throw_name[MFD_TBAR_THROW_BUF];
	int from; /* move 0..1023, release 1..1023 */
	int to;   /* move 1..1023, never equal to from */
	enum mfd_tbar_end end;
};

/*
 * The parameter rules (section 2). Numbers must be whole: a libobs integer, or a finite double with no fraction.
 * tbar_read: `fence` optional, a boolean. tbar_move: `epoch`, `throw`, `from` 0..1023, `to` 1..1023, from != to.
 * tbar_release: `epoch`, `throw`, `from` 1..1023, `end` "take" or "cancel". `throw`: valid UTF-8, 1..64 characters,
 * none below U+0020. `epoch`: 0..2^53. Returns MFD_TBAR_OK and fills *out, or MISSING_PARAMETER / INVALID_PARAMETER
 * with *out_param naming the parameter.
 */
enum mfd_tbar_status mfd_tbar_parse_request(const struct mfd_tbar_request_in *in, struct mfd_tbar_request *out,
					    const char **out_param);

/* Whole-number rule alone: true and *out when the number is whole and in [lo, hi]. */
bool mfd_tbar_whole_number(const struct mfd_tbar_number_in *n, double lo, double hi, long long *out);

/* The throw-name rule alone. */
bool mfd_tbar_throw_name_valid(const char *name);

/* Whether a tick is in the zone where OBS ends a release that way. */
bool mfd_tbar_in_end_zone(int tick, enum mfd_tbar_end end);

/* The fence at the door. */
enum mfd_tbar_door {
	MFD_TBAR_DOOR_POST = 0,      /* go on: post the job */
	MFD_TBAR_DOOR_SHUTTING_DOWN, /* the T-bar is closed */
	MFD_TBAR_DOOR_STALE,         /* a move or release with another epoch */
};

/*
 * The door's decision, made under the door's lock in one step with the post that follows it (section 3.1): closed ->
 * SHUTTING_DOWN; a fenced read raises *epoch; a move or release whose epoch is not *epoch -> STALE; else POST.
 */
enum mfd_tbar_door mfd_tbar_door_decide(bool closed, uint64_t *epoch, const struct mfd_tbar_request *req);

#ifdef __cplusplus
}
#endif
