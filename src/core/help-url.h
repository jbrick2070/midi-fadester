/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * Where the Fadester Desk guide's "More help on the web" link leads. The dock's "?" always opens its own built-in
 * guide, What the pads do, which needs no connection (owner decision, 29 November 2026). The suite's help home (one
 * source for Fadester Companion, the Stream Deck plugin and this dock) is published on GitHub Pages, and its Fadester
 * Desk page is live in all thirteen languages (MFD_HELP_WEB_LIVE 1, since 29 November 2026): the link at the top of the
 * guide opens it in OBS's language. Set MFD_HELP_WEB_LIVE back to 0 here to take the link out of the guide.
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

/* A topic on a page of the help home: the page's URL as mfd_help_page_url gives it, then "#" and anchor (no "#" for
 * NULL or ""). The filters' Help buttons use it: page "obs-filters", anchors "fade", "shader", "modulator" and
 * "tubester". */
void mfd_help_page_anchor_url(const char *obs_locale, const char *page, const char *anchor, char *out, size_t out_size);

/* The Fadester Desk topic of the help home for that locale. */
void mfd_help_desk_url(const char *obs_locale, char *out, size_t out_size);

/* True when the dock's guide links to that page (it is online); false: the guide has no web link. */
bool mfd_help_desk_web_live(void);

#ifdef __cplusplus
}
#endif
