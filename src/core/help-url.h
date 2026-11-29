/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * Where the Fadester Desk dock's "?" button leads. The suite's help home (one source for Fadester Companion, the
 * Stream Deck plugin and this dock) is published on GitHub Pages, and its Fadester Desk page is live in all thirteen
 * languages (MFD_HELP_WEB_LIVE 1, since 29 November 2026). The dock opens it in OBS's language and falls back to its own
 * guide when no browser can be opened. Set MFD_HELP_WEB_LIVE back to 0 here to send "?" to the dock's own guide only.
 */

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Live: https://jbrick2070.github.io/streamdeck-fadester/help/<lang>/fadester-desk.html answers for all 13 languages */
#define MFD_HELP_WEB_LIVE 1

/* The help home's language folder for an OBS locale ("de-DE" -> "de", "pt-BR" -> "pt-BR", "zh-TW" -> "zh-TW"; "_" is
 * read as "-"); "en" for English, for NULL or "" and for a language the help is not written in. */
const char *mfd_help_lang(const char *obs_locale);

/* A page of the help home for that locale: page is its file name without ".html" ("midi" for Midi Fadester's own page,
 * "stream-deck" for Fadester for OBS, "fadester-desk" for the dock). */
void mfd_help_page_url(const char *obs_locale, const char *page, char *out, size_t out_size);

/* The Fadester Desk topic of the help home for that locale. */
void mfd_help_desk_url(const char *obs_locale, char *out, size_t out_size);

/* True when the dock should open that page (it is online); false: it opens its own guide. */
bool mfd_help_desk_web_live(void);

#ifdef __cplusplus
}
#endif
