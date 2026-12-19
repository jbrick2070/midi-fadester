/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/* Pure OBS-data parts of the once-a-day update check: settings file, schedule, https rule and GitHub reply parser. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Midi Fadester's own values; a copy for another plugin changes only these */
/* GitHub API endpoint that returns the newest published release */
#define MFD_UPDATE_API_URL "https://api.github.com/repos/jbrick2070/midi-fadester/releases/latest"
/* Fixed web page opened when the user clicks Download (never taken from the reply) */
#define MFD_UPDATE_PAGE_URL "https://github.com/jbrick2070/midi-fadester/releases/latest"
/* Product id sent in the User-Agent header ("<agent>/<version>") */
#define MFD_UPDATE_AGENT_NAME "midi-fadester"
/* Product name shown in the update-available line */
#define MFD_UPDATE_PRODUCT "Midi Fadester"

/* Accept header requested by the GitHub REST API */
#define MFD_UPDATE_ACCEPT "application/vnd.github+json"
/* File name inside obs_module_config_path() holding the update check's state */
#define MFD_UPDATE_STORE_FILE "update-check.json"
/* Normal interval between checks (24 hours in seconds) */
#define MFD_UPDATE_DAY_S 86400
/* Retry interval after a check that received no HTTP status at all (1 hour in seconds) */
#define MFD_UPDATE_RETRY_S 3600
/* Maximum accepted GitHub JSON response size (256 KiB) */
#define MFD_UPDATE_MAX_REPLY (256 * 1024)
/* Maximum JSON nesting depth allowed before parsing so a crafted reply cannot exhaust the stack */
#define MFD_UPDATE_MAX_DEPTH 32
/* Connect timeout for the GitHub update request (ms) */
#define MFD_UPDATE_CONNECT_MS 10000
/* Total deadline for the GitHub update request (ms) */
#define MFD_UPDATE_TOTAL_MS 15000

/* Persisted state of the update check (update-check.json) */
struct mfd_update_store {
	bool enabled;
	int64_t last_check;                      /* Unix seconds, UTC; 0 for never */
	char latest_seen[MFD_VERSION_TEXT_SIZE]; /* "x.y.z" or "" */
};

/* Loads the store from path (defaults to {true, 0, ""} when missing, unreadable or invalid). */
void mfd_update_store_load(const char *path, struct mfd_update_store *store);

/* Saves the store atomically to path, creating its parent folders first; false on failure. */
bool mfd_update_store_save(const char *path, const struct mfd_update_store *store);

/* True when 24 hours have passed since store->last_check, or the clock was set back (ignores enabled). */
bool mfd_update_due(const struct mfd_update_store *store, int64_t now_s);

/* Parses tag_name from a GitHub latest-release JSON reply into version ("x.y.z"); false on any fault. */
bool mfd_update_parse_reply(const char *body, size_t size, char *version, size_t version_size);

/* True only when url starts with lower-case "https://" and has at least one character after it. */
bool mfd_update_url_allowed(const char *url);

#ifdef __cplusplus
}
#endif
