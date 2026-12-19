/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>

#include "obs/mfd-update-check.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static void write_raw(const char *path, const char *text)
{
	FILE *f = fopen(path, "wb");
	assert(f != NULL);
	size_t n = strlen(text);
	assert(fwrite(text, 1, n, f) == n);
	assert(fclose(f) == 0);
}

static void clean_store_dir(const char *sub, const char *file)
{
	char side[600];
	os_unlink(file);
	snprintf(side, sizeof(side), "%s.bak", file);
	os_unlink(side);
	snprintf(side, sizeof(side), "%s.tmp", file);
	os_unlink(side);
	os_rmdir(sub);
	os_rmdir(MFD_TEST_STORE_DIR);
}

static void test_reply(void)
{
	char ver[MFD_VERSION_TEXT_SIZE];

	const char *ok1 = "{\"tag_name\":\"1.10.0\",\"name\":\"x\"}";
	assert(mfd_update_parse_reply(ok1, strlen(ok1), ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);

	const char *ok2 = "{\"tag_name\":\"v2.0.0\"}";
	assert(mfd_update_parse_reply(ok2, strlen(ok2), ver, sizeof(ver)));
	assert(strcmp(ver, "2.0.0") == 0);

	/* short output buffer: false and untouched */
	char short_buf[MFD_VERSION_TEXT_SIZE - 1];
	memset(short_buf, 'Z', sizeof(short_buf));
	assert(!mfd_update_parse_reply(ok1, strlen(ok1), short_buf, sizeof(short_buf)));
	for (size_t i = 0; i < sizeof(short_buf); i++)
		assert(short_buf[i] == 'Z');
	assert(!mfd_update_parse_reply(ok1, strlen(ok1), NULL, sizeof(ver)));

	/* non-NUL-terminated slice stopping before '}' */
	char non_nul[20];
	memcpy(non_nul, "{\"tag_name\":\"1.10.0\"", 20);
	assert(!mfd_update_parse_reply(non_nul, 20, ver, sizeof(ver)));

	const char *bad[] = {
		"{\"tag_name\":\"1.10.0-rc1\"}", "{\"tag_name\":\"1.10\"}", "{\"tag_name\":5}", "{}", "[]", "{", "",
		"]{\"tag_name\":\"1.10.0\"}",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		assert(!mfd_update_parse_reply(bad[i], strlen(bad[i]), ver, sizeof(ver)));

	assert(!mfd_update_parse_reply(NULL, 10, ver, sizeof(ver)));
	assert(!mfd_update_parse_reply(ok1, MFD_UPDATE_MAX_REPLY + 1, ver, sizeof(ver)));

	/* embedded NUL before size */
	const char with_nul[] = "{\"tag_name\":\"1.10.0\"}\0extra";
	assert(!mfd_update_parse_reply(with_nul, sizeof(with_nul) - 1, ver, sizeof(ver)));

	/* depth 32 ok vs depth 33 refused */
	struct dstr d = {0};
	dstr_copy(&d, "{\"tag_name\":\"1.10.0\",\"a\":");
	for (int i = 0; i < 31; i++)
		dstr_cat_ch(&d, '[');
	for (int i = 0; i < 31; i++)
		dstr_cat_ch(&d, ']');
	dstr_cat_ch(&d, '}');
	assert(mfd_update_parse_reply(d.array, d.len, ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);
	dstr_free(&d);

	dstr_copy(&d, "{\"tag_name\":\"1.10.0\",\"a\":");
	for (int i = 0; i < 32; i++)
		dstr_cat_ch(&d, '[');
	for (int i = 0; i < 32; i++)
		dstr_cat_ch(&d, ']');
	dstr_cat_ch(&d, '}');
	assert(!mfd_update_parse_reply(d.array, d.len, ver, sizeof(ver)));
	dstr_free(&d);

	/* 2000 '[' refused without crash */
	char deep[2000];
	memset(deep, '[', sizeof(deep));
	assert(!mfd_update_parse_reply(deep, sizeof(deep), ver, sizeof(ver)));

	/* 100 '[' inside a string is depth 1 */
	dstr_copy(&d, "{\"tag_name\":\"1.10.0\",\"s\":\"");
	for (int i = 0; i < 100; i++)
		dstr_cat_ch(&d, '[');
	dstr_cat(&d, "\"}");
	assert(mfd_update_parse_reply(d.array, d.len, ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);
	dstr_free(&d);

	/* escaped backslash ends the string properly: 32 brackets -> depth 33 (refused), 31 -> depth 32 (ok) */
	dstr_copy(&d, "{\"s\":\"\\\\\",\"a\":");
	for (int i = 0; i < 32; i++)
		dstr_cat_ch(&d, '[');
	for (int i = 0; i < 32; i++)
		dstr_cat_ch(&d, ']');
	dstr_cat(&d, ",\"tag_name\":\"1.10.0\"}");
	assert(!mfd_update_parse_reply(d.array, d.len, ver, sizeof(ver)));
	dstr_free(&d);

	dstr_copy(&d, "{\"s\":\"\\\\\",\"a\":");
	for (int i = 0; i < 31; i++)
		dstr_cat_ch(&d, '[');
	for (int i = 0; i < 31; i++)
		dstr_cat_ch(&d, ']');
	dstr_cat(&d, ",\"tag_name\":\"1.10.0\"}");
	assert(mfd_update_parse_reply(d.array, d.len, ver, sizeof(ver)));
	assert(strcmp(ver, "1.10.0") == 0);
	dstr_free(&d);
}

static void test_store(void)
{
	char sub[540];
	char file[580];
	snprintf(sub, sizeof(sub), "%s%snested", MFD_TEST_STORE_DIR, SEP);
	snprintf(file, sizeof(file), "%s%s%s", sub, SEP, MFD_UPDATE_STORE_FILE);
	clean_store_dir(sub, file);
	assert(os_mkdirs(MFD_TEST_STORE_DIR) != MKDIR_ERROR);

	struct mfd_update_store loaded;
	mfd_update_store_load(file, &loaded);
	assert(loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');

	struct mfd_update_store saved = {false, 1800000000, "1.10.0"};
	assert(mfd_update_store_save(file, &saved));
	mfd_update_store_load(file, &loaded);
	assert(!loaded.enabled && loaded.last_check == 1800000000 && strcmp(loaded.latest_seen, "1.10.0") == 0);

	assert(!mfd_update_store_save(file, NULL));
	assert(!mfd_update_store_save(NULL, &saved));
	assert(!mfd_update_store_save("", &saved));

	mfd_update_store_load(NULL, &loaded);
	assert(loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');
	mfd_update_store_load("", &loaded);
	assert(loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');

	write_raw(file, "{\"enabled\": false}");
	mfd_update_store_load(file, &loaded);
	assert(!loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');

	write_raw(file, "{\"latest_seen\": \"1.10\"}");
	mfd_update_store_load(file, &loaded);
	assert(loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');

	write_raw(file, "not json");
	mfd_update_store_load(file, &loaded);
	assert(loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');

	write_raw(file, "{\"last_check\": -9223372036854775807}");
	mfd_update_store_load(file, &loaded);
	assert(loaded.enabled && loaded.last_check == 0 && loaded.latest_seen[0] == '\0');
	assert(mfd_update_due(&loaded, 1800000000));

	clean_store_dir(sub, file);
}

static void test_due(void)
{
	const int64_t now = 1800000000;
	struct mfd_update_store store = {true, 0, ""};
	assert(mfd_update_due(&store, now));
	store.last_check = now - 3600;
	assert(!mfd_update_due(&store, now));
	store.last_check = now - 86399;
	assert(!mfd_update_due(&store, now));
	store.last_check = now - 86400;
	assert(mfd_update_due(&store, now));
	store.last_check = now + 10;
	assert(mfd_update_due(&store, now));
}

static void test_url_allowed(void)
{
	assert(mfd_update_url_allowed(MFD_UPDATE_API_URL));
	assert(!mfd_update_url_allowed("http://api.github.com/x"));
	assert(!mfd_update_url_allowed("HTTPS://api.github.com/x"));
	assert(!mfd_update_url_allowed("https://"));
	assert(!mfd_update_url_allowed("ftp://x"));
	assert(!mfd_update_url_allowed(""));
	assert(!mfd_update_url_allowed(NULL));
}

int main(void)
{
	long allocations = bnum_allocs();
	test_reply();
	test_store();
	test_due();
	test_url_allowed();
	assert(bnum_allocs() == allocations);
	printf("test-update-check: all passed\n");
	return 0;
}
