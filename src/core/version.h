/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/* Three-part version parsing, formatting and comparison for the update check (R-ID-5). Pure C. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* "65535.65535.65535" and its terminating NUL */
#define MFD_VERSION_TEXT_SIZE 18

/* True only for exactly three non-negative integers joined by ".", optionally after one lower-case "v", each 1 to 5
 * ASCII digits, no leading zero unless "0", each at most 65535, nothing before or after. parts is written only on
 * true. */
bool mfd_version_parse(const char *text, uint32_t parts[3]);

/* Formats parts as "x.y.z" into out. */
void mfd_version_format(const uint32_t parts[3], char *out, size_t size);

/* True when both parse and candidate is strictly greater than own, part by part from the first. */
bool mfd_version_is_newer(const char *candidate, const char *own);

#ifdef __cplusplus
}
#endif
