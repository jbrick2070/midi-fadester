/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <util/bmem.h>

#include "core/version.h"

static void test_parse(void)
{
	uint32_t parts[3] = {9, 9, 9};
	assert(mfd_version_parse("1.9.0", parts));
	assert(parts[0] == 1 && parts[1] == 9 && parts[2] == 0);

	assert(mfd_version_parse("v1.9.0", parts));
	assert(parts[0] == 1 && parts[1] == 9 && parts[2] == 0);

	assert(mfd_version_parse("0.0.0", parts));
	assert(parts[0] == 0 && parts[1] == 0 && parts[2] == 0);

	assert(mfd_version_parse("65535.65535.65535", parts));
	assert(parts[0] == 65535 && parts[1] == 65535 && parts[2] == 65535);

	const char *bad[] = {
		"1.9",       "1.9.0.1", "1.9.0-rc1", "v",      "",     NULL,     "01.2.3",  "1.02.3",
		"65536.0.0", " 1.9.0",  "1.9.0 ",    "V1.9.0", "1..0", "-1.0.0", "1.9.0\n",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		uint32_t kept[3] = {7, 8, 9};
		assert(!mfd_version_parse(bad[i], kept));
		assert(kept[0] == 7 && kept[1] == 8 && kept[2] == 9);
	}
}

static void test_format_and_compare(void)
{
	uint32_t parts[3] = {1, 10, 0};
	char out[MFD_VERSION_TEXT_SIZE];
	mfd_version_format(parts, out, sizeof(out));
	assert(strcmp(out, "1.10.0") == 0);

	assert(mfd_version_is_newer("1.10.0", "1.9.0"));
	assert(!mfd_version_is_newer("1.9.0", "1.9.0"));
	assert(!mfd_version_is_newer("v1.9.0", "1.9.0"));
	assert(mfd_version_is_newer("2.0.0", "1.99.99"));
	assert(!mfd_version_is_newer("1.9.0", "1.10.0"));
	assert(!mfd_version_is_newer("1.9", "1.0.0"));
	assert(!mfd_version_is_newer("1.10.0", "bad"));
}

int main(void)
{
	long allocations = bnum_allocs();
	test_parse();
	test_format_and_compare();
	assert(bnum_allocs() == allocations);
	printf("test-version: all passed\n");
	return 0;
}
