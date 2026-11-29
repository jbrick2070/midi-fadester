/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/help-url.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define MFD_HELP_BASE "https://jbrick2070.github.io/streamdeck-fadester/help/"

/* The thirteen languages of the suite, named as the existing guides are (tourbox/guide, docs/quickstart). */
static bool same_language(const char *locale, const char *lang)
{
	size_t n = strlen(lang);
	for (size_t i = 0U; i < n; ++i) {
		if (tolower((unsigned char)locale[i]) != lang[i]) {
			return false;
		}
	}
	return locale[n] == '\0' || locale[n] == '-' || locale[n] == '_';
}

/* True when one of the "-" or "_" separated subtags after the language is tag (any case): "zh-Hant-TW" has "Hant" and
 * "TW", "zh-CN" has neither ("CN" is not "MO" and no subtag such as "TWX" counts as "TW"). */
static bool has_subtag(const char *rest, const char *tag)
{
	size_t n = strlen(tag);
	while (*rest) {
		while (*rest == '-' || *rest == '_') {
			++rest;
		}
		size_t len = strcspn(rest, "-_");
		if (len == n) {
			bool same = true;
			for (size_t i = 0U; i < n; ++i) {
				if (tolower((unsigned char)rest[i]) != tolower((unsigned char)tag[i])) {
					same = false;
					break;
				}
			}
			if (same) {
				return true;
			}
		}
		rest += len;
	}
	return false;
}

const char *mfd_help_lang(const char *obs_locale)
{
	if (!obs_locale || obs_locale[0] == '\0') {
		return "en";
	}
	if (same_language(obs_locale, "zh")) {
		/* Traditional for Taiwan, Hong Kong, Macao and an explicit Hant; Simplified otherwise */
		const char *rest = obs_locale + 2;
		if (has_subtag(rest, "TW") || has_subtag(rest, "HK") || has_subtag(rest, "MO") ||
		    has_subtag(rest, "Hant")) {
			return "zh-TW";
		}
		return "zh-CN";
	}
	if (same_language(obs_locale, "pt")) {
		return "pt-BR"; /* the one Portuguese the suite is written in */
	}
	static const char *const k_short[] = {"de", "es", "fr", "it", "ja", "ko", "nl", "ru", "tr"};
	for (size_t i = 0U; i < sizeof(k_short) / sizeof(k_short[0]); ++i) {
		if (same_language(obs_locale, k_short[i])) {
			return k_short[i];
		}
	}
	return "en";
}

void mfd_help_desk_url(const char *obs_locale, char *out, size_t out_size)
{
	if (!out || out_size == 0U) {
		return;
	}
	snprintf(out, out_size, MFD_HELP_BASE "%s/fadester-desk.html", mfd_help_lang(obs_locale));
}

bool mfd_help_desk_web_live(void)
{
	return MFD_HELP_WEB_LIVE != 0;
}
