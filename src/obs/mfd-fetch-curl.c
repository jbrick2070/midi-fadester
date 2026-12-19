/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* macOS libcurl backend for mfd-fetch.h. Drives one easy handle on a multi handle in 100 ms poll slices so a stop
 * signal ends the request promptly without closing handles from another thread. */

#include "obs/mfd-fetch.h"

#include <pthread.h>
#include <string.h>

#include <curl/curl.h>

#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>

struct mfd_fetch_stop {
	volatile bool stopped;
};

struct mfd_fetch_stop *mfd_fetch_stop_create(void)
{
	struct mfd_fetch_stop *stop = bzalloc(sizeof(*stop));
	os_atomic_set_bool(&stop->stopped, false);
	return stop;
}

void mfd_fetch_stop_set(struct mfd_fetch_stop *stop)
{
	if (stop)
		os_atomic_set_bool(&stop->stopped, true);
}

bool mfd_fetch_stop_is_set(const struct mfd_fetch_stop *stop)
{
	return stop && os_atomic_load_bool(&stop->stopped);
}

void mfd_fetch_stop_destroy(struct mfd_fetch_stop *stop)
{
	bfree(stop);
}

static pthread_once_t global_once = PTHREAD_ONCE_INIT;
static CURLcode global_result = CURLE_FAILED_INIT;

static void global_init(void)
{
	global_result = curl_global_init(CURL_GLOBAL_DEFAULT);
}

struct write_state {
	char *body;
	size_t size;
	size_t max_bytes;
	bool too_large;
};

static size_t on_write(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	struct write_state *st = (struct write_state *)userdata;
	size_t len = size * nmemb;
	if (len == 0)
		return 0;
	if (len > st->max_bytes - st->size) {
		st->too_large = true;
		return 0;
	}
	st->body = brealloc(st->body, st->size + len + 1);
	memcpy(st->body + st->size, ptr, len);
	st->size += len;
	st->body[st->size] = '\0';
	return len;
}

enum mfd_fetch_result mfd_fetch_get(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status)
{
	if (body)
		*body = NULL;
	if (size)
		*size = 0;
	if (http_status)
		*http_status = 0;

	if (!req || !body || !size || !http_status || !req->url || !req->url[0] || !req->user_agent ||
	    !req->user_agent[0] || !req->accept || !req->accept[0] || req->connect_ms == 0 || req->total_ms == 0 ||
	    req->max_bytes == 0)
		return MFD_FETCH_REFUSED;

	if (astrcmpi_n(req->url, "http://", 7) != 0 && astrcmpi_n(req->url, "https://", 8) != 0)
		return MFD_FETCH_REFUSED;

	if (mfd_fetch_stop_is_set(req->stop))
		return MFD_FETCH_CANCELLED;

	pthread_once(&global_once, global_init);
	if (global_result != CURLE_OK)
		return MFD_FETCH_NETWORK_ERROR;

	CURL *easy = curl_easy_init();
	CURLM *multi = curl_multi_init();
	struct curl_slist *headers = NULL;
	struct write_state st = {NULL, 0, req->max_bytes, false};
	enum mfd_fetch_result result = MFD_FETCH_NETWORK_ERROR;
	bool added = false;

	if (!easy || !multi)
		goto cleanup;

	struct dstr accept_line = {0};
	dstr_printf(&accept_line, "Accept: %s", req->accept);
	headers = curl_slist_append(NULL, accept_line.array);
	dstr_free(&accept_line);
	if (!headers)
		goto cleanup;

	curl_easy_setopt(easy, CURLOPT_URL, req->url);
	curl_easy_setopt(easy, CURLOPT_USERAGENT, req->user_agent);
	curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L);
	curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, (long)req->connect_ms);
	curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, (long)req->total_ms);
#if LIBCURL_VERSION_NUM >= 0x075500
	curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https");
#else
	curl_easy_setopt(easy, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
#if LIBCURL_VERSION_NUM >= 0x075700
	curl_easy_setopt(easy, CURLOPT_QUICK_EXIT, 1L);
#endif
	curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_write);
	curl_easy_setopt(easy, CURLOPT_WRITEDATA, &st);

	if (curl_multi_add_handle(multi, easy) != CURLM_OK)
		goto cleanup;
	added = true;

	uint64_t deadline_ns = os_gettime_ns() + (uint64_t)req->total_ms * 1000000ULL;
	bool done = false;
	CURLcode done_code = CURLE_OK;

	for (;;) {
		if (mfd_fetch_stop_is_set(req->stop)) {
			result = MFD_FETCH_CANCELLED;
			break;
		}
		if (os_gettime_ns() >= deadline_ns) {
			result = MFD_FETCH_TIMEOUT;
			break;
		}
		int running = 0;
		CURLMcode mc = curl_multi_perform(multi, &running);
		if (mc != CURLM_OK) {
			result = MFD_FETCH_NETWORK_ERROR;
			break;
		}
		int queued = 0;
		CURLMsg *msg;
		while ((msg = curl_multi_info_read(multi, &queued)) != NULL) {
			if (msg->msg == CURLMSG_DONE) {
				done = true;
				done_code = msg->data.result;
			}
		}
		if (done || running == 0)
			break;
		curl_multi_poll(multi, NULL, 0, 100, NULL);
	}

	long code = 0;
	curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
	*http_status = code;

	if (result == MFD_FETCH_CANCELLED || result == MFD_FETCH_TIMEOUT)
		goto cleanup;

	if (code != 0 && (code < 200 || code > 299)) {
		result = MFD_FETCH_HTTP_STATUS;
	} else if (st.too_large) {
		result = MFD_FETCH_TOO_LARGE;
	} else if (done_code == CURLE_OPERATION_TIMEDOUT) {
		result = MFD_FETCH_TIMEOUT;
	} else if (done && done_code == CURLE_OK) {
		result = MFD_FETCH_OK;
	} else {
		result = MFD_FETCH_NETWORK_ERROR;
	}

cleanup:
	if (added)
		curl_multi_remove_handle(multi, easy);
	if (easy)
		curl_easy_cleanup(easy);
	curl_slist_free_all(headers);
	if (multi)
		curl_multi_cleanup(multi);

	if (result == MFD_FETCH_OK) {
		if (!st.body)
			st.body = bzalloc(1);
		*body = st.body;
		*size = st.size;
	} else {
		bfree(st.body);
	}
	return result;
}
