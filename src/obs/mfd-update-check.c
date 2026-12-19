/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-update-check.h"

#include <string.h>

#include <obs-data.h>
#include <util/bmem.h>
#include <util/platform.h>

void mfd_update_store_load(const char *path, struct mfd_update_store *store)
{
	if (!store)
		return;
	store->enabled = true;
	store->last_check = 0;
	store->latest_seen[0] = '\0';
	if (!path || !*path)
		return;

	obs_data_t *data = obs_data_create_from_json_file_safe(path, "bak");
	if (!data)
		return;

	obs_data_set_default_bool(data, "enabled", true);
	store->enabled = obs_data_get_bool(data, "enabled");
	long long last = obs_data_get_int(data, "last_check");
	store->last_check = last < 0 ? 0 : (int64_t)last;
	const char *seen = obs_data_get_string(data, "latest_seen");
	uint32_t parts[3];
	if (mfd_version_parse(seen, parts))
		mfd_version_format(parts, store->latest_seen, sizeof(store->latest_seen));
	obs_data_release(data);
}

bool mfd_update_store_save(const char *path, const struct mfd_update_store *store)
{
	if (!store || !path || !*path)
		return false;

	char *dir = bstrdup(path);
	char *slash = strrchr(dir, '/');
	char *backslash = strrchr(dir, '\\');
	char *cut = slash && backslash ? (slash > backslash ? slash : backslash) : (slash ? slash : backslash);
	if (cut) {
		*cut = '\0';
		if (dir[0] != '\0')
			os_mkdirs(dir);
	}
	bfree(dir);

	obs_data_t *data = obs_data_create();
	obs_data_set_bool(data, "enabled", store->enabled);
	obs_data_set_int(data, "last_check", (long long)store->last_check);
	obs_data_set_string(data, "latest_seen", store->latest_seen);
	bool ok = obs_data_save_json_safe(data, path, "tmp", "bak");
	obs_data_release(data);
	return ok;
}

bool mfd_update_due(const struct mfd_update_store *store, int64_t now_s)
{
	if (!store)
		return false;
	if (now_s < store->last_check)
		return true;
	return (uint64_t)now_s - (uint64_t)store->last_check >= (uint64_t)MFD_UPDATE_DAY_S;
}

static bool nesting_too_deep(const char *body, size_t size)
{
	size_t depth = 0;
	bool in_string = false;
	bool escaped = false;
	for (size_t i = 0; i < size; i++) {
		unsigned char c = (unsigned char)body[i];
		if (in_string) {
			if (escaped) {
				escaped = false;
			} else if (c == '\\') {
				escaped = true;
			} else if (c == '"') {
				in_string = false;
			}
			continue;
		}
		if (c == '"') {
			in_string = true;
		} else if (c == '[' || c == '{') {
			depth++;
			if (depth > MFD_UPDATE_MAX_DEPTH)
				return true;
		} else if (c == ']' || c == '}') {
			if (depth == 0)
				return true;
			depth--;
		}
	}
	return false;
}

bool mfd_update_parse_reply(const char *body, size_t size, char *version, size_t version_size)
{
	if (!version || version_size < MFD_VERSION_TEXT_SIZE)
		return false;
	if (!body || size == 0 || size > MFD_UPDATE_MAX_REPLY)
		return false;
	if (memchr(body, '\0', size) != NULL)
		return false;
	if (nesting_too_deep(body, size))
		return false;

	char *text = bmalloc(size + 1);
	memcpy(text, body, size);
	text[size] = '\0';
	obs_data_t *data = obs_data_create_from_json(text);
	bfree(text);
	if (!data)
		return false;

	const char *tag = obs_data_get_string(data, "tag_name");
	uint32_t parts[3];
	bool ok = mfd_version_parse(tag, parts);
	if (ok)
		mfd_version_format(parts, version, version_size);
	obs_data_release(data);
	return ok;
}

bool mfd_update_url_allowed(const char *url)
{
	return url && strncmp(url, "https://", 8) == 0 && url[8] != '\0';
}
