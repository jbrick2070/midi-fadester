/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/* Runs the daily GitHub update check on libobs's task queue without timers (R-ID-5). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "obs/mfd-fetch.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The fetch function the updater calls: the platform's, or a test's stand-in */
struct mfd_update_fetch_api {
	enum mfd_fetch_result (*get)(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status);
};

/* Opens the updater, reads the store file and creates its stop signal; starts no thread yet */
bool mfd_updater_open(const char *store_path, const char *own_version, void (*on_change)(void *data),
		      void *on_change_data);

/* True while the updater is open */
bool mfd_updater_is_open(void);

/* A moment that may queue a check when open, enabled, idle and due; never waits */
void mfd_updater_moment(void);

/* True when open and the update check switch is on */
bool mfd_updater_enabled(void);

/* Turns the update check switch on or off and saves the store on the calling thread */
void mfd_updater_set_enabled(bool on);

/* True with "x.y.z" in version when open, enabled and latest_seen is newer than the own version */
bool mfd_updater_newer(char *version, size_t size);

/* Stops any running check, destroys and joins the task queue, and frees state; safe to call any number of times */
void mfd_updater_close(void);

#ifdef MFD_ENGINE_TEST_HOOKS
/* Replaces the fetch function for tests; NULL restores the platform's and stays set across close/open */
void mfd_updater_use_fetch_api(const struct mfd_update_fetch_api *api);

/* Replaces the wall clock (Unix seconds) for tests; NULL restores time(NULL) */
void mfd_updater_set_clock_for_test(int64_t (*clock)(void));

/* Runs on the worker after saving the check time and before deciding whether to send. */
void mfd_updater_set_before_fetch_for_test(void (*callback)(void));

/* Waits until every task currently queued has finished; returns at once when no queue exists */
void mfd_updater_wait_for_test(void);

/* Sets latest_seen directly under the state lock for UI tests; NULL clears it */
void mfd_updater_set_latest_for_test(const char *version);
#endif

#ifdef __cplusplus
}
#endif
