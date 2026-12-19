/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "version.h"

#include <stdio.h>

bool mfd_version_parse(const char *text, uint32_t parts[3])
{
	if (!text || !*text)
		return false;

	const char *p = text;
	if (*p == 'v')
		p++;

	uint32_t parsed[3] = {0, 0, 0};
	for (int i = 0; i < 3; i++) {
		if (*p < '0' || *p > '9')
			return false;
		if (*p == '0' && p[1] >= '0' && p[1] <= '9')
			return false;
		uint32_t value = 0;
		int digits = 0;
		while (*p >= '0' && *p <= '9') {
			if (++digits > 5)
				return false;
			value = value * 10u + (uint32_t)(*p - '0');
			p++;
		}
		if (value > 65535u)
			return false;
		parsed[i] = value;
		if (i < 2) {
			if (*p != '.')
				return false;
			p++;
		}
	}
	if (*p != '\0')
		return false;

	if (parts) {
		parts[0] = parsed[0];
		parts[1] = parsed[1];
		parts[2] = parsed[2];
	}
	return true;
}

void mfd_version_format(const uint32_t parts[3], char *out, size_t size)
{
	if (!out || size == 0)
		return;
	if (!parts) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%u.%u.%u", parts[0], parts[1], parts[2]);
}

bool mfd_version_is_newer(const char *candidate, const char *own)
{
	uint32_t a[3];
	uint32_t b[3];
	if (!mfd_version_parse(candidate, a) || !mfd_version_parse(own, b))
		return false;
	for (int i = 0; i < 3; i++) {
		if (a[i] != b[i])
			return a[i] > b[i];
	}
	return false;
}
