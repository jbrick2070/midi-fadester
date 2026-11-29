/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * Where the Fadester Desk dock's "?" button leads. The suite's help home (one source for Fadester Companion, the
 * Stream Deck plugin and this dock) is published on GitHub Pages; until its Fadester Desk page is online the dock
 * opens its own guide instead (MFD_HELP_WEB_LIVE 0). This is the one place to change when the page goes live.
 */

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 1 once https://jbrick2070.github.io/streamdeck-fadester/help/<lang>/fadester-desk.html exists */
#define MFD_HELP_WEB_LIVE 0

/* The help home's language folder for an OBS locale ("de-DE" -> "de", "pt-BR" -> "pt-BR", "zh-TW" -> "zh-TW"); "en"
 * for English and for a language the help is not written in. */
const char *mfd_help_lang(const char *obs_locale);

/* The Fadester Desk topic of the help home for that locale. */
void mfd_help_desk_url(const char *obs_locale, char *out, size_t out_size);

/* True when the dock should open that page; false: it opens its own guide (the page is not online yet). */
bool mfd_help_desk_web_live(void);

#ifdef __cplusplus
}
#endif
