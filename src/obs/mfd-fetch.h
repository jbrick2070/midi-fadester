/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/* One small HTTP(S) GET for the daily update check: WinHTTP on Windows, libcurl on macOS.
 *
 * Rules both backends enforce, in this order before any network call:
 * - When body, size and http_status are not NULL they are set to NULL, 0 and 0 first.
 * - A NULL req, body, size or http_status, a NULL or empty url, user_agent or accept, or a connect_ms, total_ms or
 *   max_bytes of 0 returns MFD_FETCH_REFUSED.
 * - A URL that starts with neither http:// nor https:// returns MFD_FETCH_REFUSED.
 * - A stop that is already set returns MFD_FETCH_CANCELLED (stop may be NULL).
 * - Certificates are always checked. No redirect is followed (any 3xx is MFD_FETCH_HTTP_STATUS). No cookie is kept or
 *   sent.
 * - *http_status receives the status as soon as one was read (0 when none came). Once a status came, a stop or
 *   deadline still wins (MFD_FETCH_CANCELLED or MFD_FETCH_TIMEOUT with *http_status set), and a status outside 200 to
 *   299 is MFD_FETCH_HTTP_STATUS even if the body exceeds max_bytes.
 * - *body is bmalloc'd and NUL-ended on MFD_FETCH_OK only (else NULL); the caller frees it with bfree().
 * - Neither backend calls obs_log.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum mfd_fetch_result {
	MFD_FETCH_OK,
	MFD_FETCH_CANCELLED,
	MFD_FETCH_TIMEOUT,
	MFD_FETCH_HTTP_STATUS,
	MFD_FETCH_TOO_LARGE,
	MFD_FETCH_REFUSED,
	MFD_FETCH_NETWORK_ERROR,
};

/* Short English name for a fetch result, for the OBS log. */
static inline const char *mfd_fetch_result_name(enum mfd_fetch_result result)
{
	switch (result) {
	case MFD_FETCH_OK:
		return "ok";
	case MFD_FETCH_CANCELLED:
		return "cancelled";
	case MFD_FETCH_TIMEOUT:
		return "timeout";
	case MFD_FETCH_HTTP_STATUS:
		return "http status";
	case MFD_FETCH_TOO_LARGE:
		return "too large";
	case MFD_FETCH_REFUSED:
		return "refused";
	case MFD_FETCH_NETWORK_ERROR:
		return "network error";
	default:
		return "unknown";
	}
}

/* Manual-reset cancellation signal shared between the updater and the platform fetch backend. */
struct mfd_fetch_stop;
struct mfd_fetch_stop *mfd_fetch_stop_create(void);
void mfd_fetch_stop_set(struct mfd_fetch_stop *stop);
bool mfd_fetch_stop_is_set(const struct mfd_fetch_stop *stop);
void mfd_fetch_stop_destroy(struct mfd_fetch_stop *stop);

struct mfd_fetch_request {
	const char *url;
	const char *user_agent;
	const char *accept;
	struct mfd_fetch_stop *stop;
	uint32_t connect_ms;
	uint32_t total_ms;
	size_t max_bytes;
};

/* Performs one GET request with no redirects and no cookies. */
enum mfd_fetch_result mfd_fetch_get(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status);

#ifdef __cplusplus
}
#endif
