/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* Tests mfd-updater on libobs's task queue through a stand-in fetcher: no request leaves the test. */

#undef NDEBUG
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <util/base.h>
#include <util/bmem.h>
#include <util/platform.h>
#include <util/threading.h>

#include "core/version.h"
#include "obs/mfd-update-check.h"
#include "obs/mfd-updater.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static pthread_mutex_t stub_lock = PTHREAD_MUTEX_INITIALIZER;
static long stub_calls;
static enum mfd_fetch_result stub_result = MFD_FETCH_OK;
static long stub_status = 200;
static const char *stub_body = "";
static bool stub_hang;
static bool stub_entered;
static bool stub_saw_stop;

static char last_url[256];
static char last_agent[128];
static char last_accept[128];
static uint32_t last_connect_ms;
static uint32_t last_total_ms;
static size_t last_max_bytes;
static bool last_had_stop;

static int64_t g_test_now = 1800000000;
static volatile long g_changes;
static volatile long g_warnings;

static void count_warnings(int log_level, const char *format, va_list args, void *param)
{
	(void)format;
	(void)args;
	(void)param;
	if (log_level == LOG_WARNING)
		os_atomic_inc_long(&g_warnings);
}

static void on_change_count(void *data)
{
	(void)data;
	os_atomic_inc_long(&g_changes);
}

static int64_t test_clock(void)
{
	pthread_mutex_lock(&stub_lock);
	int64_t now = g_test_now;
	pthread_mutex_unlock(&stub_lock);
	return now;
}

static void set_clock(int64_t now)
{
	pthread_mutex_lock(&stub_lock);
	g_test_now = now;
	pthread_mutex_unlock(&stub_lock);
}

static void set_stub(enum mfd_fetch_result res, long status, const char *body, bool hang)
{
	pthread_mutex_lock(&stub_lock);
	stub_result = res;
	stub_status = status;
	stub_body = body ? body : "";
	stub_hang = hang;
	stub_entered = false;
	stub_saw_stop = false;
	pthread_mutex_unlock(&stub_lock);
}

static long get_calls(void)
{
	pthread_mutex_lock(&stub_lock);
	long n = stub_calls;
	pthread_mutex_unlock(&stub_lock);
	return n;
}

static bool wait_entered(void)
{
	for (int i = 0; i < 500; i++) {
		pthread_mutex_lock(&stub_lock);
		bool entered = stub_entered;
		pthread_mutex_unlock(&stub_lock);
		if (entered)
			return true;
		os_sleep_ms(10);
	}
	return false;
}

static enum mfd_fetch_result stub_get(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status)
{
	*body = NULL;
	*size = 0;
	*http_status = 0;

	pthread_mutex_lock(&stub_lock);
	stub_calls++;
	stub_entered = true;
	snprintf(last_url, sizeof(last_url), "%s", req && req->url ? req->url : "");
	snprintf(last_agent, sizeof(last_agent), "%s", req && req->user_agent ? req->user_agent : "");
	snprintf(last_accept, sizeof(last_accept), "%s", req && req->accept ? req->accept : "");
	last_connect_ms = req ? req->connect_ms : 0;
	last_total_ms = req ? req->total_ms : 0;
	last_max_bytes = req ? req->max_bytes : 0;
	last_had_stop = req && req->stop != NULL;

	bool hang = stub_hang;
	enum mfd_fetch_result res = stub_result;
	long status = stub_status;
	const char *src = stub_body;
	pthread_mutex_unlock(&stub_lock);

	if (hang) {
		bool stopped = false;
		/* os_sleep_ms(1) subtracts 1 on Windows 8+ (Sleep(0)), so wait against a real clock with >= 2 ms */
		uint64_t deadline = os_gettime_ns() + 30000000000ULL;
		while (os_gettime_ns() < deadline) {
			if (mfd_fetch_stop_is_set(req->stop)) {
				stopped = true;
				break;
			}
			os_sleep_ms(2);
		}
		pthread_mutex_lock(&stub_lock);
		stub_saw_stop = stopped;
		pthread_mutex_unlock(&stub_lock);
		*http_status = 0;
		return MFD_FETCH_CANCELLED;
	}

	*http_status = status;
	if (res == MFD_FETCH_OK) {
		size_t len = strlen(src);
		*body = bstrdup(src);
		*size = len;
	}
	return res;
}

static const struct mfd_update_fetch_api stub_api = {stub_get};

static void disable_before_fetch(void)
{
	mfd_updater_set_enabled(false);
}

static void write_file(const char *path, const char *text)
{
	FILE *f = fopen(path, "wb");
	assert(f != NULL);
	size_t n = strlen(text);
	assert(fwrite(text, 1, n, f) == n);
	assert(fclose(f) == 0);
}

static void remove_store_files(const char *path)
{
	char side[600];
	os_unlink(path);
	snprintf(side, sizeof(side), "%s.bak", path);
	os_unlink(side);
	snprintf(side, sizeof(side), "%s.tmp", path);
	os_unlink(side);
}

int main(void)
{
	long allocs_before = bnum_allocs();
	base_set_log_handler(count_warnings, NULL);

	char store_path[580];
	snprintf(store_path, sizeof(store_path), "%s%s%s", MFD_TEST_STORE_DIR, SEP, MFD_UPDATE_STORE_FILE);
	remove_store_files(store_path);
	os_rmdir(MFD_TEST_STORE_DIR);
	assert(os_mkdirs(MFD_TEST_STORE_DIR) != MKDIR_ERROR);

	mfd_updater_use_fetch_api(&stub_api);
	mfd_updater_set_clock_for_test(test_clock);

	char ver[MFD_VERSION_TEXT_SIZE];

	/* 1. Off: disabled store does not call the fetcher */
	write_file(store_path, "{\"enabled\": false}");
	assert(mfd_updater_open(store_path, "1.9.0", on_change_count, NULL));
	assert(mfd_updater_is_open());
	assert(!mfd_updater_enabled());
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == 0);
	assert(!mfd_updater_newer(ver, sizeof(ver)));
	assert(ver[0] == '\0');
	mfd_updater_close();

	/* 2. Fresh: missing file, asks GitHub with exact options, sees 1.10.0, calls on_change once */
	remove_store_files(store_path);
	int64_t t = 1800000000;
	set_clock(t);
	set_stub(MFD_FETCH_OK, 200, "{\"tag_name\":\"1.10.0\"}", false);
	assert(mfd_updater_open(store_path, "1.9.0", on_change_count, NULL));
	assert(mfd_updater_enabled());
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == 1);
	assert(strcmp(last_url, MFD_UPDATE_API_URL) == 0);
	assert(strcmp(last_agent, "midi-fadester/1.9.0") == 0);
	assert(strcmp(last_accept, MFD_UPDATE_ACCEPT) == 0);
	assert(last_connect_ms == 10000);
	assert(last_total_ms == 15000);
	assert(last_max_bytes == MFD_UPDATE_MAX_REPLY);
	assert(last_had_stop);
	assert(mfd_updater_newer(ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);
	assert(os_atomic_load_long(&g_changes) == 1);

	/* 3. 24-hour rule and clock set back */
	set_clock(t + 3600);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == 1);

	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == 2);

	t -= 10;
	set_clock(t);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == 3);

	/* 4. Errors with HTTP status, CANCELLED with status 200 (0 warnings!), or unusable body keep latest_seen */
	struct {
		enum mfd_fetch_result res;
		long status;
		const char *body;
		bool check_no_warning;
	} error_cases[] = {
		{MFD_FETCH_HTTP_STATUS, 403, "", false},
		{MFD_FETCH_HTTP_STATUS, 429, "", false},
		{MFD_FETCH_HTTP_STATUS, 302, "", false},
		{MFD_FETCH_TOO_LARGE, 200, "", false},
		{MFD_FETCH_CANCELLED, 200, "", true},
		{MFD_FETCH_OK, 200, "{", false},
		{MFD_FETCH_OK, 200, "{\"tag_name\":\"1.10\"}", false},
	};
	long expected_calls = 3;
	long changes_before = os_atomic_load_long(&g_changes);
	for (size_t i = 0; i < sizeof(error_cases) / sizeof(error_cases[0]); i++) {
		t += MFD_UPDATE_DAY_S;
		set_clock(t);
		set_stub(error_cases[i].res, error_cases[i].status, error_cases[i].body, false);
		long warnings_before = os_atomic_load_long(&g_warnings);
		mfd_updater_moment();
		mfd_updater_wait_for_test();
		expected_calls++;
		assert(get_calls() == expected_calls);
		assert(mfd_updater_newer(ver, sizeof(ver)));
		assert(strcmp(ver, "1.10.0") == 0);
		assert(os_atomic_load_long(&g_changes) == changes_before);
		if (error_cases[i].check_no_warning)
			assert(os_atomic_load_long(&g_warnings) == warnings_before);
	}

	/* 5. No answer (status 0): retry in an hour; an HTTP status keeps the full day */
	t += MFD_UPDATE_DAY_S;
	int64_t s = t;
	set_clock(s);
	set_stub(MFD_FETCH_NETWORK_ERROR, 0, "", false);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);
	struct mfd_update_store loaded;
	mfd_update_store_load(store_path, &loaded);
	assert(loaded.last_check == s - MFD_UPDATE_DAY_S + MFD_UPDATE_RETRY_S);

	set_clock(s + 3599);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == expected_calls);

	set_clock(s + 3600);
	set_stub(MFD_FETCH_HTTP_STATUS, 403, "", false);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);

	t = s + 7200;
	set_clock(t);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == expected_calls);

	/* 6. Same and older versions clear newer */
	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	set_stub(MFD_FETCH_OK, 200, "{\"tag_name\":\"1.9.0\"}", false);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);
	assert(!mfd_updater_newer(ver, sizeof(ver)));

	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	set_stub(MFD_FETCH_OK, 200, "{\"tag_name\":\"v1.8.5\"}", false);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);
	assert(!mfd_updater_newer(ver, sizeof(ver)));

	/* 7. Restart preserves last_check and latest_seen */
	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	set_stub(MFD_FETCH_OK, 200, "{\"tag_name\":\"1.10.0\"}", false);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);
	mfd_updater_close();

	mfd_update_store_load(store_path, &loaded);
	assert(loaded.last_check == t);
	assert(strcmp(loaded.latest_seen, "1.10.0") == 0);

	t += 60;
	set_clock(t);
	assert(mfd_updater_open(store_path, "1.9.0", on_change_count, NULL));
	assert(mfd_updater_newer(ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == expected_calls);

	/* 8. Switch off saves immediately, hides newer, skips checks; switch back on restores newer and checks */
	mfd_updater_set_enabled(false);
	assert(!mfd_updater_newer(ver, sizeof(ver)));
	mfd_update_store_load(store_path, &loaded);
	assert(!loaded.enabled);

	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == expected_calls);

	mfd_updater_close();
	assert(mfd_updater_open(store_path, "1.9.0", on_change_count, NULL));
	assert(!mfd_updater_enabled());
	mfd_updater_set_enabled(true);
	assert(mfd_updater_newer(ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);
	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);

	/* 9. Deep JSON: 2000 '[' refused without crash */
	char deep[2001];
	memset(deep, '[', 2000);
	deep[2000] = '\0';
	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	set_stub(MFD_FETCH_OK, 200, deep, false);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	expected_calls++;
	assert(get_calls() == expected_calls);
	assert(mfd_updater_newer(ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);

	/* 10. Stop during hang ends within 1 s and sets retry in an hour */
	t += MFD_UPDATE_DAY_S;
	int64_t h = t;
	set_clock(h);
	set_stub(MFD_FETCH_OK, 0, "", true);
	mfd_updater_moment();
	assert(wait_entered());
	uint64_t close_start = os_gettime_ns();
	mfd_updater_close();
	uint64_t close_ns = os_gettime_ns() - close_start;
	assert(close_ns < 1000000000ULL);
	expected_calls++;
	assert(get_calls() == expected_calls);
	pthread_mutex_lock(&stub_lock);
	bool saw_stop = stub_saw_stop;
	pthread_mutex_unlock(&stub_lock);
	assert(saw_stop);
	mfd_update_store_load(store_path, &loaded);
	assert(loaded.last_check == h - MFD_UPDATE_DAY_S + MFD_UPDATE_RETRY_S);

	/* 11. After close: moment and newer do nothing, second close is safe */
	t += MFD_UPDATE_DAY_S;
	set_clock(t);
	mfd_updater_moment();
	assert(get_calls() == expected_calls);
	assert(!mfd_updater_newer(ver, sizeof(ver)));
	mfd_updater_close();

	/* 12. Lazy queue: disabled updater never creates a queue */
	remove_store_files(store_path);
	write_file(store_path, "{\"enabled\": false}");
	assert(mfd_updater_open(store_path, "1.9.0", NULL, NULL));
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	mfd_updater_close();
	assert(get_calls() == expected_calls);

	/* 13. Opting out while queued cancels the check without using up the day's request. */
	write_file(store_path, "{\"enabled\":true,\"last_check\":1234,\"latest_seen\":\"1.10.0\"}");
	set_stub(MFD_FETCH_OK, 200, "{\"tag_name\":\"1.11.0\"}", false);
	assert(mfd_updater_open(store_path, "1.9.0", on_change_count, NULL));
	mfd_updater_set_before_fetch_for_test(disable_before_fetch);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	mfd_updater_set_before_fetch_for_test(NULL);
	assert(get_calls() == expected_calls);
	assert(!mfd_updater_enabled());
	mfd_update_store_load(store_path, &loaded);
	assert(!loaded.enabled && loaded.last_check == 1234);
	assert(strcmp(loaded.latest_seen, "1.10.0") == 0);
	mfd_updater_set_enabled(true);
	mfd_updater_moment();
	mfd_updater_wait_for_test();
	assert(get_calls() == expected_calls + 1);
	assert(mfd_updater_newer(ver, sizeof(ver)));
	assert(strcmp(ver, "1.11.0") == 0);
	mfd_updater_close();

	/* 14. Clean up temp files/folder and check allocations */
	base_set_log_handler(NULL, NULL);
	remove_store_files(store_path);
	os_rmdir(MFD_TEST_STORE_DIR);
	assert(bnum_allocs() == allocs_before);

	printf("test-updater: all passed\n");
	return 0;
}
