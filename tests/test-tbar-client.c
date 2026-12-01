/*
 * Midi Fadester — test-tbar-client
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The T-bar requests' parameters (T-bar design v7, section 2; checklist M4) and the fence at the door (M10): the
 * whole-number rule, the ranges of `from` and `to`, `end`'s two words, `throw`'s 1..64 characters, and one epoch
 * that a fenced read raises and that a move or release must name.
 */

#include "core/tbar-client.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

static struct mfd_tbar_number_in num_int(long long v)
{
	struct mfd_tbar_number_in n;
	memset(&n, 0, sizeof(n));
	n.present = n.is_number = n.is_int = true;
	n.int_value = v;
	return n;
}

static struct mfd_tbar_number_in num_double(double v)
{
	struct mfd_tbar_number_in n;
	memset(&n, 0, sizeof(n));
	n.present = n.is_number = true;
	n.double_value = v;
	return n;
}

static struct mfd_tbar_number_in num_not_a_number(void)
{
	struct mfd_tbar_number_in n;
	memset(&n, 0, sizeof(n));
	n.present = true; /* "5" as a string, true, an object */
	return n;
}

static struct mfd_tbar_string_in str(const char *v)
{
	struct mfd_tbar_string_in s;
	memset(&s, 0, sizeof(s));
	s.present = s.is_string = true;
	s.value = v;
	return s;
}

static struct mfd_tbar_request_in move_in(long long epoch, const char *name, long long from, long long to)
{
	struct mfd_tbar_request_in in;
	memset(&in, 0, sizeof(in));
	in.kind = MFD_TBAR_MOVE;
	in.epoch = num_int(epoch);
	in.throw_name = str(name);
	in.from = num_int(from);
	in.to = num_int(to);
	return in;
}

static struct mfd_tbar_request_in release_in(long long epoch, const char *name, long long from, const char *end)
{
	struct mfd_tbar_request_in in;
	memset(&in, 0, sizeof(in));
	in.kind = MFD_TBAR_RELEASE;
	in.epoch = num_int(epoch);
	in.throw_name = str(name);
	in.from = num_int(from);
	in.end = str(end);
	return in;
}

#define UUID "0f8fad5b-d9cb-469f-a165-70867728950e"

static int expect(const struct mfd_tbar_request_in *in, enum mfd_tbar_status want, const char *want_param)
{
	struct mfd_tbar_request req;
	const char *param = NULL;
	const enum mfd_tbar_status st = mfd_tbar_parse_request(in, &req, &param);
	if (st != want) {
		fprintf(stderr, "  got %s, wanted %s\n", mfd_tbar_status_code(st), mfd_tbar_status_code(want));
		return 1;
	}
	if (want_param && (!param || strcmp(param, want_param) != 0)) {
		fprintf(stderr, "  param %s, wanted %s\n", param ? param : "(none)", want_param);
		return 1;
	}
	return 0;
}

static int test_whole_numbers(void)
{
	long long v = -1;
	struct mfd_tbar_number_in n = num_int(512);
	REQUIRE(mfd_tbar_whole_number(&n, 0, 1023, &v) && v == 512);
	n = num_double(512.0); /* a finite double with no fraction */
	REQUIRE(mfd_tbar_whole_number(&n, 0, 1023, &v) && v == 512);
	n = num_double(512.5);
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	n = num_double(1e-9);
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	n = num_double(NAN);
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	n = num_double(INFINITY);
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	n = num_double(-0.0);
	REQUIRE(mfd_tbar_whole_number(&n, 0, 1023, &v) && v == 0);
	n = num_int(1024);
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	n = num_int(-1);
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	n = num_int(9007199254740993LL); /* 2^53 + 1: not exact as a double */
	REQUIRE(!mfd_tbar_whole_number(&n, 0, MFD_TBAR_EPOCH_MAX, &v));
	n = num_not_a_number();
	REQUIRE(!mfd_tbar_whole_number(&n, 0, 1023, &v));
	return 0;
}

static int test_throw_names(void)
{
	char name[300];
	REQUIRE(mfd_tbar_throw_name_valid(UUID));
	REQUIRE(mfd_tbar_throw_name_valid("a"));
	REQUIRE(!mfd_tbar_throw_name_valid(""));
	REQUIRE(!mfd_tbar_throw_name_valid(NULL));
	memset(name, 'x', 64);
	name[64] = '\0';
	REQUIRE(mfd_tbar_throw_name_valid(name));
	memset(name, 'x', 65);
	name[65] = '\0';
	REQUIRE(!mfd_tbar_throw_name_valid(name));
	/* 64 characters of two bytes each: still 64 characters */
	for (int i = 0; i < 64; ++i) {
		name[2 * i] = (char)0xC3;
		name[2 * i + 1] = (char)0xA9;
	}
	name[128] = '\0';
	REQUIRE(mfd_tbar_throw_name_valid(name));
	REQUIRE(!mfd_tbar_throw_name_valid("tab\there"));
	REQUIRE(!mfd_tbar_throw_name_valid("\xC3"));         /* cut short */
	REQUIRE(!mfd_tbar_throw_name_valid("\xC0\xAF"));     /* overlong */
	REQUIRE(!mfd_tbar_throw_name_valid("\xED\xA0\x80")); /* a surrogate */
	REQUIRE(!mfd_tbar_throw_name_valid("\xF4\x90\x80\x80"));
	return 0;
}

static int test_move_rules(void)
{
	struct mfd_tbar_request_in in = move_in(3, UUID, 0, 400);
	struct mfd_tbar_request req;
	REQUIRE(mfd_tbar_parse_request(&in, &req, NULL) == MFD_TBAR_OK);
	REQUIRE(req.kind == MFD_TBAR_MOVE && req.epoch == 3 && req.from == 0 && req.to == 400);
	REQUIRE(strcmp(req.throw_name, UUID) == 0);

	in = move_in(3, UUID, 1023, 1);
	REQUIRE(expect(&in, MFD_TBAR_OK, NULL) == 0);
	in = move_in(3, UUID, 0, 0); /* `to` is 1..1023 */
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "to") == 0);
	in = move_in(3, UUID, 400, 400); /* different */
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "to") == 0);
	in = move_in(3, UUID, 0, 1024);
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "to") == 0);
	in = move_in(3, UUID, -1, 10);
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "from") == 0);
	in = move_in(3, UUID, 0, 10);
	in.to = num_double(10.25);
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "to") == 0);
	in.to = num_double(10.0);
	REQUIRE(expect(&in, MFD_TBAR_OK, NULL) == 0);
	in.epoch = num_double(2.5);
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "epoch") == 0);
	in.epoch = num_int(-4);
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "epoch") == 0);

	in = move_in(3, UUID, 0, 10);
	memset(&in.epoch, 0, sizeof(in.epoch));
	REQUIRE(expect(&in, MFD_TBAR_MISSING_PARAMETER, "epoch") == 0);
	in = move_in(3, UUID, 0, 10);
	memset(&in.throw_name, 0, sizeof(in.throw_name));
	REQUIRE(expect(&in, MFD_TBAR_MISSING_PARAMETER, "throw") == 0);
	in = move_in(3, UUID, 0, 10);
	memset(&in.from, 0, sizeof(in.from));
	REQUIRE(expect(&in, MFD_TBAR_MISSING_PARAMETER, "from") == 0);
	in = move_in(3, UUID, 0, 10);
	memset(&in.to, 0, sizeof(in.to));
	REQUIRE(expect(&in, MFD_TBAR_MISSING_PARAMETER, "to") == 0);
	in = move_in(3, UUID, 0, 10);
	in.to = num_not_a_number();
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "to") == 0);
	in = move_in(3, "", 0, 10);
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "throw") == 0);
	in = move_in(3, UUID, 0, 10);
	in.throw_name.is_string = false;
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "throw") == 0);
	return 0;
}

static int test_release_rules(void)
{
	struct mfd_tbar_request_in in = release_in(7, UUID, 950, "take");
	struct mfd_tbar_request req;
	REQUIRE(mfd_tbar_parse_request(&in, &req, NULL) == MFD_TBAR_OK);
	REQUIRE(req.kind == MFD_TBAR_RELEASE && req.from == 950 && req.end == MFD_TBAR_END_TAKE);
	in = release_in(7, UUID, 1, "cancel");
	REQUIRE(mfd_tbar_parse_request(&in, &req, NULL) == MFD_TBAR_OK && req.end == MFD_TBAR_END_CANCEL);

	in = release_in(7, UUID, 0, "take"); /* release `from` is 1..1023 */
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "from") == 0);
	in = release_in(7, UUID, 1024, "take");
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "from") == 0);
	const char *bad_ends[] = {"Take", "TAKE", "finish", "cancel ", "", "take\x01"};
	for (size_t i = 0; i < sizeof(bad_ends) / sizeof(bad_ends[0]); ++i) {
		in = release_in(7, UUID, 500, bad_ends[i]);
		REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "end") == 0);
	}
	in = release_in(7, UUID, 500, "take");
	in.end.is_string = false;
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "end") == 0);
	memset(&in.end, 0, sizeof(in.end));
	REQUIRE(expect(&in, MFD_TBAR_MISSING_PARAMETER, "end") == 0);
	return 0;
}

static int test_read_rules(void)
{
	struct mfd_tbar_request_in in;
	memset(&in, 0, sizeof(in));
	in.kind = MFD_TBAR_READ;
	struct mfd_tbar_request req;
	REQUIRE(mfd_tbar_parse_request(&in, &req, NULL) == MFD_TBAR_OK && !req.fence);
	in.fence.present = in.fence.is_bool = in.fence.value = true;
	REQUIRE(mfd_tbar_parse_request(&in, &req, NULL) == MFD_TBAR_OK && req.fence);
	in.fence.is_bool = false; /* "fence": "yes" */
	REQUIRE(expect(&in, MFD_TBAR_INVALID_PARAMETER, "fence") == 0);
	return 0;
}

static int test_zones_and_codes(void)
{
	REQUIRE(mfd_tbar_in_end_zone(921, MFD_TBAR_END_TAKE) && mfd_tbar_in_end_zone(1023, MFD_TBAR_END_TAKE));
	REQUIRE(!mfd_tbar_in_end_zone(920, MFD_TBAR_END_TAKE));
	REQUIRE(mfd_tbar_in_end_zone(1, MFD_TBAR_END_CANCEL) && mfd_tbar_in_end_zone(102, MFD_TBAR_END_CANCEL));
	REQUIRE(!mfd_tbar_in_end_zone(0, MFD_TBAR_END_CANCEL) && !mfd_tbar_in_end_zone(103, MFD_TBAR_END_CANCEL));

	/* the eleven codes of section 2; ten of them wrote nothing */
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_MOVED), "tbar_moved") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_NO_THROW), "tbar_no_throw") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_NO_STUDIO_MODE), "tbar_no_studio_mode") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_NO_SLIDER), "tbar_no_slider") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_BUSY), "tbar_busy") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_NO_START), "tbar_no_start") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_STALE), "tbar_stale") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_TIMEOUT), "tbar_timeout") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_SHUTTING_DOWN), "shutting_down") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_MISSING_PARAMETER), "missing_parameter") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_INVALID_PARAMETER), "invalid_parameter") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_UNCONFIRMED), "tbar_unconfirmed") == 0);
	REQUIRE(strcmp(mfd_tbar_status_code(MFD_TBAR_NESTED), "tbar_nested") == 0);
	REQUIRE(strcmp(mfd_tbar_status_sentence(MFD_TBAR_NESTED),
		       "Another T-bar request is still in the middle of a call into OBS; read again.") == 0);
	int nothing = 0;
	for (int i = 0; i < MFD_TBAR_STATUS_COUNT; ++i) {
		nothing += mfd_tbar_status_wrote_nothing((enum mfd_tbar_status)i) ? 1 : 0;
		REQUIRE(mfd_tbar_status_sentence((enum mfd_tbar_status)i) != NULL);
	}
	/* section 2's ten "no" rows, the two parameter codes counted apart, and tbar_nested (its work did not run) */
	REQUIRE(nothing == 12);
	REQUIRE(!mfd_tbar_status_wrote_nothing(MFD_TBAR_UNCONFIRMED) && !mfd_tbar_status_wrote_nothing(MFD_TBAR_OK));
	return 0;
}

/* M10: one epoch; a fenced read raises it; a move or release with another epoch is stale; closed beats both */
static int test_fence(void)
{
	uint64_t epoch = 1;
	struct mfd_tbar_request read;
	memset(&read, 0, sizeof(read));
	read.kind = MFD_TBAR_READ;
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &read) == MFD_TBAR_DOOR_POST && epoch == 1); /* unfenced */
	read.fence = true;
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &read) == MFD_TBAR_DOOR_POST && epoch == 2);

	struct mfd_tbar_request move;
	memset(&move, 0, sizeof(move));
	move.kind = MFD_TBAR_MOVE;
	move.epoch = 1;
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &move) == MFD_TBAR_DOOR_STALE);
	move.epoch = 2;
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &move) == MFD_TBAR_DOOR_POST);
	move.epoch = 3; /* ahead is not current either */
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &move) == MFD_TBAR_DOOR_STALE);

	struct mfd_tbar_request rel = move;
	rel.kind = MFD_TBAR_RELEASE;
	rel.epoch = 2;
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &rel) == MFD_TBAR_DOOR_POST);
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &read) == MFD_TBAR_DOOR_POST && epoch == 3);
	REQUIRE(mfd_tbar_door_decide(false, &epoch, &rel) == MFD_TBAR_DOOR_STALE); /* fenced off */

	REQUIRE(mfd_tbar_door_decide(true, &epoch, &read) == MFD_TBAR_DOOR_SHUTTING_DOWN && epoch == 3);
	rel.epoch = 3;
	REQUIRE(mfd_tbar_door_decide(true, &epoch, &rel) == MFD_TBAR_DOOR_SHUTTING_DOWN);
	return 0;
}

int main(void)
{
	REQUIRE(test_whole_numbers() == 0);
	REQUIRE(test_throw_names() == 0);
	REQUIRE(test_move_rules() == 0);
	REQUIRE(test_release_rules() == 0);
	REQUIRE(test_read_rules() == 0);
	REQUIRE(test_zones_and_codes() == 0);
	REQUIRE(test_fence() == 0);
	printf("test-tbar-client: PASS\n");
	return 0;
}
