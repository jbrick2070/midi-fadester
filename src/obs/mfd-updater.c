/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-updater.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include <util/base.h>
#include <util/bmem.h>
#include <util/task.h>
#include <util/threading.h>

#include "core/version.h"
#include "obs/mfd-update-check.h"
#include "plugin-support.h"

static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t save_lock = PTHREAD_MUTEX_INITIALIZER;

static bool g_open;
static struct mfd_update_store g_store;
static char *g_path;
static char g_own[MFD_VERSION_TEXT_SIZE];
static char g_agent[64];
static bool g_checking;
static int64_t g_check_start;
static os_task_queue_t *g_queue;
static struct mfd_fetch_stop *g_stop;
static struct mfd_update_fetch_api g_fetch_api = {mfd_fetch_get};
static int64_t (*g_clock)(void);
#ifdef MFD_ENGINE_TEST_HOOKS
static void (*g_before_fetch)(void);
#endif
static void (*g_on_change)(void *data);
static void *g_on_change_data;

static int64_t now_seconds_locked(void)
{
	return g_clock ? g_clock() : (int64_t)time(NULL);
}

static void save_store(void)
{
	pthread_mutex_lock(&save_lock);
	pthread_mutex_lock(&state_lock);
	if (!g_path) {
		pthread_mutex_unlock(&state_lock);
		pthread_mutex_unlock(&save_lock);
		return;
	}
	struct mfd_update_store copy = g_store;
	char *path_copy = bstrdup(g_path);
	pthread_mutex_unlock(&state_lock);

	bool ok = mfd_update_store_save(path_copy, &copy);
	if (!ok)
		obs_log(LOG_WARNING, "update check: could not write %s", path_copy);
	bfree(path_copy);
	pthread_mutex_unlock(&save_lock);
}

static void check_task(void *unused)
{
	UNUSED_PARAMETER(unused);

	pthread_mutex_lock(&state_lock);
	struct mfd_fetch_stop *stop = g_stop;
	if (!g_open || !g_store.enabled || !stop || mfd_fetch_stop_is_set(stop)) {
		g_checking = false;
		pthread_mutex_unlock(&state_lock);
		return;
	}
	int64_t previous = g_store.last_check;
	int64_t started = g_check_start;
	g_store.last_check = started;
	char agent[sizeof(g_agent)];
	memcpy(agent, g_agent, sizeof(agent));
	struct mfd_update_fetch_api api = g_fetch_api;
#ifdef MFD_ENGINE_TEST_HOOKS
	void (*before_fetch)(void) = g_before_fetch;
#endif
	void (*on_change)(void *data) = g_on_change;
	void *on_change_data = g_on_change_data;
	pthread_mutex_unlock(&state_lock);

	save_store();

#ifdef MFD_ENGINE_TEST_HOOKS
	if (before_fetch)
		before_fetch();
#endif
	/* If the user opted out during the save, the unsent check must stay due. */
	pthread_mutex_lock(&state_lock);
	if (!g_open || !g_store.enabled) {
		g_store.last_check = previous;
		g_checking = false;
		pthread_mutex_unlock(&state_lock);
		save_store();
		return;
	}
	pthread_mutex_unlock(&state_lock);

	if (!mfd_update_url_allowed(MFD_UPDATE_API_URL)) {
		obs_log(LOG_WARNING, "update check: refused a URL that is not https");
		pthread_mutex_lock(&state_lock);
		g_checking = false;
		pthread_mutex_unlock(&state_lock);
		save_store();
		return;
	}

	obs_log(LOG_INFO, "update check: asking GitHub for the newest version");

	struct mfd_fetch_request req = {
		MFD_UPDATE_API_URL,   agent, MFD_UPDATE_ACCEPT, stop, MFD_UPDATE_CONNECT_MS, MFD_UPDATE_TOTAL_MS,
		MFD_UPDATE_MAX_REPLY,
	};
	char *body = NULL;
	size_t body_size = 0;
	long status = 0;
	enum mfd_fetch_result res = api.get(&req, &body, &body_size, &status);

	bool latest_changed = false;
	if (res == MFD_FETCH_CANCELLED) {
		pthread_mutex_lock(&state_lock);
		if (status == 0)
			g_store.last_check = started - MFD_UPDATE_DAY_S + MFD_UPDATE_RETRY_S;
		g_checking = false;
		pthread_mutex_unlock(&state_lock);
	} else if (res != MFD_FETCH_OK) {
		if (status == 0) {
			pthread_mutex_lock(&state_lock);
			g_store.last_check = started - MFD_UPDATE_DAY_S + MFD_UPDATE_RETRY_S;
			g_checking = false;
			pthread_mutex_unlock(&state_lock);
			obs_log(LOG_WARNING, "update check: no answer; trying again in an hour");
		} else {
			pthread_mutex_lock(&state_lock);
			g_checking = false;
			pthread_mutex_unlock(&state_lock);
			obs_log(LOG_WARNING, "update check: failed (%s, HTTP status %ld)", mfd_fetch_result_name(res),
				status);
		}
	} else {
		char parsed[MFD_VERSION_TEXT_SIZE];
		if (!mfd_update_parse_reply(body, body_size, parsed, sizeof(parsed))) {
			pthread_mutex_lock(&state_lock);
			g_checking = false;
			pthread_mutex_unlock(&state_lock);
			obs_log(LOG_WARNING, "update check: the reply had no usable version");
		} else {
			obs_log(LOG_INFO, "update check: the newest version is %s", parsed);
			pthread_mutex_lock(&state_lock);
			if (g_store.enabled && !mfd_fetch_stop_is_set(stop)) {
				if (strcmp(g_store.latest_seen, parsed) != 0) {
					memcpy(g_store.latest_seen, parsed, sizeof(g_store.latest_seen));
					latest_changed = true;
				}
			}
			g_checking = false;
			pthread_mutex_unlock(&state_lock);
		}
	}

	bfree(body);
	save_store();
	if (latest_changed && on_change && !mfd_fetch_stop_is_set(stop))
		on_change(on_change_data);
}

bool mfd_updater_open(const char *store_path, const char *own_version, void (*on_change)(void *data),
		      void *on_change_data)
{
	pthread_mutex_lock(&state_lock);
	if (g_open) {
		pthread_mutex_unlock(&state_lock);
		return true;
	}
	pthread_mutex_unlock(&state_lock);

	uint32_t parts[3];
	if (!store_path || store_path[0] == '\0' || !own_version || own_version[0] == '\0' ||
	    strlen(own_version) >= MFD_VERSION_TEXT_SIZE || !mfd_version_parse(own_version, parts)) {
		obs_log(LOG_WARNING, "update check: could not start");
		return false;
	}

	struct mfd_update_store loaded;
	mfd_update_store_load(store_path, &loaded);

	char own_norm[MFD_VERSION_TEXT_SIZE];
	mfd_version_format(parts, own_norm, sizeof(own_norm));
	char agent[sizeof(g_agent)];
	snprintf(agent, sizeof(agent), "%s/%s", MFD_UPDATE_AGENT_NAME, own_norm);

	char *path_copy = bstrdup(store_path);
	struct mfd_fetch_stop *stop = mfd_fetch_stop_create();
	if (!stop) {
		bfree(path_copy);
		obs_log(LOG_WARNING, "update check: could not start");
		return false;
	}

	pthread_mutex_lock(&state_lock);
	if (g_open) {
		pthread_mutex_unlock(&state_lock);
		mfd_fetch_stop_destroy(stop);
		bfree(path_copy);
		return true;
	}
	g_store = loaded;
	g_path = path_copy;
	memcpy(g_own, own_norm, sizeof(g_own));
	memcpy(g_agent, agent, sizeof(g_agent));
	g_checking = false;
	g_check_start = 0;
	g_queue = NULL;
	g_stop = stop;
	g_on_change = on_change;
	g_on_change_data = on_change_data;
	g_open = true;
	pthread_mutex_unlock(&state_lock);
	return true;
}

bool mfd_updater_is_open(void)
{
	pthread_mutex_lock(&state_lock);
	bool open = g_open;
	pthread_mutex_unlock(&state_lock);
	return open;
}

void mfd_updater_moment(void)
{
	pthread_mutex_lock(&state_lock);
	int64_t now = now_seconds_locked();
	if (!g_open || !g_store.enabled || g_checking || !mfd_update_due(&g_store, now)) {
		pthread_mutex_unlock(&state_lock);
		return;
	}
	if (!g_queue) {
		g_queue = os_task_queue_create();
		if (!g_queue) {
			pthread_mutex_unlock(&state_lock);
			obs_log(LOG_WARNING, "update check: could not start its thread");
			return;
		}
	}
	g_checking = true;
	g_check_start = now;
	if (!os_task_queue_queue_task(g_queue, check_task, NULL)) {
		g_checking = false;
		pthread_mutex_unlock(&state_lock);
		obs_log(LOG_WARNING, "update check: could not queue the check");
		return;
	}
	pthread_mutex_unlock(&state_lock);
}

bool mfd_updater_enabled(void)
{
	pthread_mutex_lock(&state_lock);
	bool enabled = g_open && g_store.enabled;
	pthread_mutex_unlock(&state_lock);
	return enabled;
}

void mfd_updater_set_enabled(bool on)
{
	bool changed = false;
	pthread_mutex_lock(&state_lock);
	if (g_open && g_store.enabled != on) {
		g_store.enabled = on;
		changed = true;
	}
	pthread_mutex_unlock(&state_lock);
	if (changed)
		save_store();
}

bool mfd_updater_newer(char *version, size_t size)
{
	if (!version || size < MFD_VERSION_TEXT_SIZE)
		return false;
	version[0] = '\0';

	pthread_mutex_lock(&state_lock);
	bool newer = g_open && g_store.enabled && mfd_version_is_newer(g_store.latest_seen, g_own);
	if (newer)
		memcpy(version, g_store.latest_seen, sizeof(g_store.latest_seen));
	pthread_mutex_unlock(&state_lock);
	return newer;
}

void mfd_updater_close(void)
{
	pthread_mutex_lock(&state_lock);
	if (!g_open) {
		pthread_mutex_unlock(&state_lock);
		return;
	}
	g_open = false;
	os_task_queue_t *queue = g_queue;
	g_queue = NULL;
	struct mfd_fetch_stop *stop = g_stop;
	pthread_mutex_unlock(&state_lock);

	if (stop)
		mfd_fetch_stop_set(stop);
	os_task_queue_destroy(queue);

	pthread_mutex_lock(&save_lock);
	pthread_mutex_lock(&state_lock);
	bfree(g_path);
	g_path = NULL;
	g_stop = NULL;
	g_on_change = NULL;
	g_on_change_data = NULL;
	memset(&g_store, 0, sizeof(g_store));
	memset(g_own, 0, sizeof(g_own));
	memset(g_agent, 0, sizeof(g_agent));
	g_checking = false;
	g_check_start = 0;
	pthread_mutex_unlock(&state_lock);
	pthread_mutex_unlock(&save_lock);

	mfd_fetch_stop_destroy(stop);
}

#ifdef MFD_ENGINE_TEST_HOOKS
static const struct mfd_update_fetch_api platform_api = {mfd_fetch_get};

void mfd_updater_use_fetch_api(const struct mfd_update_fetch_api *api)
{
	pthread_mutex_lock(&state_lock);
	g_fetch_api = api ? *api : platform_api;
	pthread_mutex_unlock(&state_lock);
}

void mfd_updater_set_clock_for_test(int64_t (*clock)(void))
{
	pthread_mutex_lock(&state_lock);
	g_clock = clock;
	pthread_mutex_unlock(&state_lock);
}

void mfd_updater_set_before_fetch_for_test(void (*callback)(void))
{
	pthread_mutex_lock(&state_lock);
	g_before_fetch = callback;
	pthread_mutex_unlock(&state_lock);
}

void mfd_updater_wait_for_test(void)
{
	pthread_mutex_lock(&state_lock);
	os_task_queue_t *queue = g_queue;
	pthread_mutex_unlock(&state_lock);
	if (queue)
		os_task_queue_wait(queue);
}

void mfd_updater_set_latest_for_test(const char *version)
{
	pthread_mutex_lock(&state_lock);
	if (!version || version[0] == '\0') {
		g_store.latest_seen[0] = '\0';
	} else {
		uint32_t parts[3];
		if (mfd_version_parse(version, parts))
			mfd_version_format(parts, g_store.latest_seen, sizeof(g_store.latest_seen));
		else
			g_store.latest_seen[0] = '\0';
	}
	pthread_mutex_unlock(&state_lock);
}
#endif
