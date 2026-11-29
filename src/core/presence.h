/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * Controller-app presence (the obs-websocket vendor request "presence"): Fadester for OBS on a Stream Deck or in
 * OpenDeck, and Fadester Companion, say "I am connected to OBS" every ttlMs / 2. Midi Fadester keeps the last time it
 * heard from each app and treats the app as present until that hello's ttlMs has passed. No timers: presence is
 * worked out from the clock whenever it is read. Plain C, no OBS calls, so the tests run it as is.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MFD_PRESENCE_TTL_MIN_MS 3000
#define MFD_PRESENCE_TTL_MAX_MS 30000
#define MFD_PRESENCE_TTL_DEFAULT_MS 10000
#define MFD_PRESENCE_VERSION_MAX 32

enum mfd_presence_app {
	MFD_PRESENCE_STREAMDECK = 0, /* "streamdeck": Fadester for OBS in the Stream Deck app */
	MFD_PRESENCE_OPENDECK,       /* "opendeck": the same plugin in OpenDeck */
	MFD_PRESENCE_COMPANION,      /* "companion": Fadester Companion */
	MFD_PRESENCE_APP_COUNT
};

enum mfd_presence_error {
	MFD_PRESENCE_OK = 0,
	MFD_PRESENCE_ERR_APP,     /* "app" missing, not a string, or not one of the three */
	MFD_PRESENCE_ERR_VERSION, /* "version" given but not a string */
	MFD_PRESENCE_ERR_TTL,     /* "ttlMs" given but not a number */
};

/* One request as read from its JSON, before validation. */
struct mfd_presence_request_in {
	bool has_app;
	bool app_is_string;
	const char *app;
	bool has_version;
	bool version_is_string;
	const char *version;
	bool has_ttl;
	bool ttl_is_number;
	double ttl_ms;
};

struct mfd_presence_request {
	enum mfd_presence_app app;
	char version[MFD_PRESENCE_VERSION_MAX];
	int ttl_ms; /* clamped to MFD_PRESENCE_TTL_MIN_MS .. MFD_PRESENCE_TTL_MAX_MS */
};

struct mfd_presence_entry {
	bool seen;
	uint64_t last_seen_ns;
	uint64_t ttl_ns;
	char version[MFD_PRESENCE_VERSION_MAX];
};

struct mfd_presence {
	struct mfd_presence_entry apps[MFD_PRESENCE_APP_COUNT];
};

/* "streamdeck" / "opendeck" / "companion" (exact, lower case). */
bool mfd_presence_app_from_id(const char *id, enum mfd_presence_app *out);
const char *mfd_presence_app_id(enum mfd_presence_app app);

/* A ttlMs as asked for, clamped; not finite gives the default. */
int mfd_presence_clamp_ttl_ms(double ttl_ms);

/* Checks one request; on MFD_PRESENCE_OK *out holds the app, the version (cut to fit, "" when left out) and the
 * clamped TTL (the default when left out). */
enum mfd_presence_error mfd_presence_validate(const struct mfd_presence_request_in *in,
					      struct mfd_presence_request *out);
/* The stable error_code for a reply ("invalid_app", "invalid_version", "invalid_parameter"), "" for OK. */
const char *mfd_presence_error_code(enum mfd_presence_error err);

void mfd_presence_init(struct mfd_presence *p);
/* A hello heard at now_ns. Returns true when the app was not present just before (it has just appeared). */
bool mfd_presence_note(struct mfd_presence *p, const struct mfd_presence_request *req, uint64_t now_ns);
bool mfd_presence_is_present(const struct mfd_presence *p, enum mfd_presence_app app, uint64_t now_ns);
/* Bit (1 << app) set for each app present at now_ns. */
unsigned mfd_presence_mask(const struct mfd_presence *p, uint64_t now_ns);

#ifdef __cplusplus
}
#endif
