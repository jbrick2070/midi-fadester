/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/presence.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *const k_app_ids[MFD_PRESENCE_APP_COUNT] = {
	[MFD_PRESENCE_STREAMDECK] = "streamdeck",
	[MFD_PRESENCE_OPENDECK] = "opendeck",
	[MFD_PRESENCE_COMPANION] = "companion",
};

bool mfd_presence_app_from_id(const char *id, enum mfd_presence_app *out)
{
	if (!id) {
		return false;
	}
	for (int i = 0; i < (int)MFD_PRESENCE_APP_COUNT; ++i) {
		if (strcmp(id, k_app_ids[i]) == 0) {
			if (out) {
				*out = (enum mfd_presence_app)i;
			}
			return true;
		}
	}
	return false;
}

const char *mfd_presence_app_id(enum mfd_presence_app app)
{
	return ((int)app >= 0 && app < MFD_PRESENCE_APP_COUNT) ? k_app_ids[app] : "";
}

int mfd_presence_clamp_ttl_ms(double ttl_ms)
{
	if (!isfinite(ttl_ms)) {
		return MFD_PRESENCE_TTL_DEFAULT_MS;
	}
	if (ttl_ms <= (double)MFD_PRESENCE_TTL_MIN_MS) {
		return MFD_PRESENCE_TTL_MIN_MS;
	}
	if (ttl_ms >= (double)MFD_PRESENCE_TTL_MAX_MS) {
		return MFD_PRESENCE_TTL_MAX_MS;
	}
	return (int)ttl_ms;
}

/* Cuts a version to fit without ending inside a UTF-8 character. */
static void copy_version(char *dst, size_t dst_size, const char *src)
{
	snprintf(dst, dst_size, "%s", src ? src : "");
	size_t len = strlen(dst);
	if (src && strlen(src) > len) {
		while (len > 0U && ((unsigned char)src[len] & 0xC0U) == 0x80U) {
			--len; /* the first byte cut off continues a character: cut before that character */
		}
		dst[len] = '\0';
	}
}

enum mfd_presence_error mfd_presence_validate(const struct mfd_presence_request_in *in,
					      struct mfd_presence_request *out)
{
	if (!in || !out) {
		return MFD_PRESENCE_ERR_APP;
	}
	memset(out, 0, sizeof(*out));
	if (!in->has_app || !in->app_is_string || !mfd_presence_app_from_id(in->app, &out->app)) {
		return MFD_PRESENCE_ERR_APP;
	}
	if (in->has_version && !in->version_is_string) {
		return MFD_PRESENCE_ERR_VERSION;
	}
	if (in->has_ttl && !in->ttl_is_number) {
		return MFD_PRESENCE_ERR_TTL;
	}
	copy_version(out->version, sizeof(out->version), in->has_version ? in->version : "");
	out->ttl_ms = in->has_ttl ? mfd_presence_clamp_ttl_ms(in->ttl_ms) : MFD_PRESENCE_TTL_DEFAULT_MS;
	return MFD_PRESENCE_OK;
}

const char *mfd_presence_error_code(enum mfd_presence_error err)
{
	switch (err) {
	case MFD_PRESENCE_OK:
		return "";
	case MFD_PRESENCE_ERR_APP:
		return "invalid_app";
	case MFD_PRESENCE_ERR_VERSION:
		return "invalid_version";
	case MFD_PRESENCE_ERR_TTL:
	default:
		return "invalid_parameter";
	}
}

void mfd_presence_init(struct mfd_presence *p)
{
	if (p) {
		memset(p, 0, sizeof(*p));
	}
}

bool mfd_presence_is_present(const struct mfd_presence *p, enum mfd_presence_app app, uint64_t now_ns)
{
	if (!p || (int)app < 0 || app >= MFD_PRESENCE_APP_COUNT) {
		return false;
	}
	const struct mfd_presence_entry *e = &p->apps[app];
	if (!e->seen) {
		return false;
	}
	if (now_ns < e->last_seen_ns) {
		return true; /* a clock read before the hello was stored: it was just heard */
	}
	return now_ns - e->last_seen_ns < e->ttl_ns;
}

bool mfd_presence_note(struct mfd_presence *p, const struct mfd_presence_request *req, uint64_t now_ns)
{
	if (!p || !req || (int)req->app < 0 || req->app >= MFD_PRESENCE_APP_COUNT) {
		return false;
	}
	const bool was_present = mfd_presence_is_present(p, req->app, now_ns);
	struct mfd_presence_entry *e = &p->apps[req->app];
	e->seen = true;
	e->last_seen_ns = now_ns;
	e->ttl_ns = (uint64_t)mfd_presence_clamp_ttl_ms((double)req->ttl_ms) * 1000000ULL;
	copy_version(e->version, sizeof(e->version), req->version);
	return !was_present;
}

unsigned mfd_presence_mask(const struct mfd_presence *p, uint64_t now_ns)
{
	unsigned mask = 0U;
	for (int i = 0; i < (int)MFD_PRESENCE_APP_COUNT; ++i) {
		if (mfd_presence_is_present(p, (enum mfd_presence_app)i, now_ns)) {
			mask |= 1U << (unsigned)i;
		}
	}
	return mask;
}
