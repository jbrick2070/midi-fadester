/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/tbar-client.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *const k_codes[MFD_TBAR_STATUS_COUNT] = {
	"",
	"tbar_moved",
	"tbar_no_throw",
	"tbar_no_studio_mode",
	"tbar_no_slider",
	"tbar_busy",
	"tbar_no_start",
	"tbar_stale",
	"tbar_timeout",
	"shutting_down",
	"missing_parameter",
	"invalid_parameter",
	"tbar_unconfirmed",
	"tbar_nested",
};

static const char *const k_sentences[MFD_TBAR_STATUS_COUNT] = {
	"",
	"The T-bar is not where the request says it is.",
	"No throw of that name is open.",
	"Studio Mode is off.",
	"The T-bar slider was not found or is disabled in this OBS.",
	"A transition is under way.",
	"The transition did not start: Preview and Program are the same, or OBS did not start it.",
	"The request's epoch is not the current one.",
	"OBS did not take the request in time.",
	"Midi Fadester is shutting down.",
	"A parameter is missing.",
	"A parameter is not valid.",
	"The T-bar may have been written, and it is not known where it ended.",
	"Another T-bar request is still in the middle of a call into OBS; read again.",
};

const char *mfd_tbar_status_code(enum mfd_tbar_status status)
{
	return ((int)status >= 0 && status < MFD_TBAR_STATUS_COUNT) ? k_codes[status] : "";
}

const char *mfd_tbar_status_sentence(enum mfd_tbar_status status)
{
	return ((int)status >= 0 && status < MFD_TBAR_STATUS_COUNT) ? k_sentences[status] : "";
}

/* True for MFD_TBAR_NESTED too: its work did not run, so nothing was written. That is not "safe to skip the fence":
 * Fadester's apps know no such code and treat a move or release answered so as unclear (a fenced read next). */
bool mfd_tbar_status_wrote_nothing(enum mfd_tbar_status status)
{
	return status != MFD_TBAR_OK && status != MFD_TBAR_UNCONFIRMED && (int)status >= 0 &&
	       status < MFD_TBAR_STATUS_COUNT;
}

bool mfd_tbar_whole_number(const struct mfd_tbar_number_in *n, double lo, double hi, long long *out)
{
	if (!n || !n->present || !n->is_number) {
		return false;
	}
	double v;
	if (n->is_int) {
		/* every range here lies within +-2^53, where a long long and a double hold the same whole numbers */
		if (n->int_value < -9007199254740992LL || n->int_value > 9007199254740992LL) {
			return false;
		}
		v = (double)n->int_value;
	} else {
		v = n->double_value;
		if (!isfinite(v) || floor(v) != v) {
			return false;
		}
	}
	if (v < lo || v > hi) {
		return false;
	}
	if (out) {
		*out = (long long)v;
	}
	return true;
}

/* Valid UTF-8 (shortest forms, no surrogates, at most U+10FFFF), 1..64 characters, none below U+0020. */
bool mfd_tbar_throw_name_valid(const char *name)
{
	if (!name || !*name) {
		return false;
	}
	const unsigned char *p = (const unsigned char *)name;
	int chars = 0;
	while (*p) {
		const unsigned char c = *p;
		int len;
		unsigned cp;
		if (c < 0x20U) {
			return false;
		}
		if (c < 0x80U) {
			len = 1;
			cp = c;
		} else if (c >= 0xC2U && c <= 0xDFU) {
			len = 2;
			cp = c & 0x1FU;
		} else if (c >= 0xE0U && c <= 0xEFU) {
			len = 3;
			cp = c & 0x0FU;
		} else if (c >= 0xF0U && c <= 0xF4U) {
			len = 4;
			cp = c & 0x07U;
		} else {
			return false;
		}
		for (int i = 1; i < len; ++i) {
			if ((p[i] & 0xC0U) != 0x80U) {
				return false;
			}
			cp = (cp << 6) | (p[i] & 0x3FU);
		}
		if ((len == 3 && (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU))) ||
		    (len == 4 && (cp < 0x10000U || cp > 0x10FFFFU))) {
			return false;
		}
		p += len;
		if (++chars > MFD_TBAR_THROW_MAX_CHARS) {
			return false;
		}
	}
	return chars >= 1;
}

bool mfd_tbar_in_end_zone(int tick, enum mfd_tbar_end end)
{
	if (end == MFD_TBAR_END_TAKE) {
		return tick >= MFD_TBAR_TAKE_ZONE_MIN && tick <= MFD_TBAR_MAX_TICK;
	}
	if (end == MFD_TBAR_END_CANCEL) {
		return tick >= 1 && tick <= MFD_TBAR_CANCEL_ZONE_MAX;
	}
	return false;
}

static enum mfd_tbar_status number_param(const struct mfd_tbar_number_in *n, const char *name, double lo, double hi,
					 long long *out, const char **out_param)
{
	if (!n->present) {
		*out_param = name;
		return MFD_TBAR_MISSING_PARAMETER;
	}
	if (!mfd_tbar_whole_number(n, lo, hi, out)) {
		*out_param = name;
		return MFD_TBAR_INVALID_PARAMETER;
	}
	return MFD_TBAR_OK;
}

static enum mfd_tbar_status throw_param(const struct mfd_tbar_string_in *s, char *out, size_t out_size,
					const char **out_param)
{
	if (!s->present) {
		*out_param = "throw";
		return MFD_TBAR_MISSING_PARAMETER;
	}
	if (!s->is_string || !mfd_tbar_throw_name_valid(s->value) || strlen(s->value) >= out_size) {
		*out_param = "throw";
		return MFD_TBAR_INVALID_PARAMETER;
	}
	snprintf(out, out_size, "%s", s->value);
	return MFD_TBAR_OK;
}

enum mfd_tbar_status mfd_tbar_parse_request(const struct mfd_tbar_request_in *in, struct mfd_tbar_request *out,
					    const char **out_param)
{
	const char *param_sink = NULL;
	const char **param = out_param ? out_param : &param_sink;
	*param = NULL;
	if (!in || !out) {
		return MFD_TBAR_INVALID_PARAMETER;
	}
	memset(out, 0, sizeof(*out));
	out->kind = in->kind;

	if (in->kind == MFD_TBAR_READ) {
		if (in->fence.present) {
			if (!in->fence.is_bool) {
				*param = "fence";
				return MFD_TBAR_INVALID_PARAMETER;
			}
			out->fence = in->fence.value;
		}
		return MFD_TBAR_OK;
	}
	if (in->kind != MFD_TBAR_MOVE && in->kind != MFD_TBAR_RELEASE) {
		return MFD_TBAR_INVALID_PARAMETER;
	}

	long long v = 0;
	enum mfd_tbar_status st = number_param(&in->epoch, "epoch", 0.0, MFD_TBAR_EPOCH_MAX, &v, param);
	if (st != MFD_TBAR_OK) {
		return st;
	}
	out->epoch = (uint64_t)v;
	st = throw_param(&in->throw_name, out->throw_name, sizeof(out->throw_name), param);
	if (st != MFD_TBAR_OK) {
		return st;
	}

	if (in->kind == MFD_TBAR_MOVE) {
		st = number_param(&in->from, "from", 0.0, (double)MFD_TBAR_MAX_TICK, &v, param);
		if (st != MFD_TBAR_OK) {
			return st;
		}
		out->from = (int)v;
		st = number_param(&in->to, "to", 1.0, (double)MFD_TBAR_MAX_TICK, &v, param);
		if (st != MFD_TBAR_OK) {
			return st;
		}
		out->to = (int)v;
		if (out->to == out->from) {
			*param = "to";
			return MFD_TBAR_INVALID_PARAMETER;
		}
		return MFD_TBAR_OK;
	}

	st = number_param(&in->from, "from", 1.0, (double)MFD_TBAR_MAX_TICK, &v, param);
	if (st != MFD_TBAR_OK) {
		return st;
	}
	out->from = (int)v;
	if (!in->end.present) {
		*param = "end";
		return MFD_TBAR_MISSING_PARAMETER;
	}
	if (in->end.is_string && in->end.value && strcmp(in->end.value, "take") == 0) {
		out->end = MFD_TBAR_END_TAKE;
	} else if (in->end.is_string && in->end.value && strcmp(in->end.value, "cancel") == 0) {
		out->end = MFD_TBAR_END_CANCEL;
	} else {
		*param = "end";
		return MFD_TBAR_INVALID_PARAMETER;
	}
	return MFD_TBAR_OK;
}

enum mfd_tbar_door mfd_tbar_door_decide(bool closed, uint64_t *epoch, const struct mfd_tbar_request *req)
{
	if (closed || !epoch || !req) {
		return MFD_TBAR_DOOR_SHUTTING_DOWN;
	}
	if (req->kind == MFD_TBAR_READ) {
		if (req->fence) {
			++*epoch;
		}
		return MFD_TBAR_DOOR_POST;
	}
	return req->epoch == *epoch ? MFD_TBAR_DOOR_POST : MFD_TBAR_DOOR_STALE;
}
