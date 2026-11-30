/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/*
 * The Help button of the filters' Properties (Fadester 1.6.0, help everywhere, design v2 A5): one plain button, the
 * last row of every registered filter's Properties, that opens the filter's topic of Fadester Help's "obs-filters" page
 * in the language OBS runs in. The filters are C and the browser is opened by Qt, so the Qt side registers an opener at
 * UI start (mfd-desk-dock.cpp: mfd_help_open_page_qt, which shows the "No web browser opened" box). Without one (the
 * test programs, which link the filters without Qt) a click only logs the address. This file uses OBS, so it is not in
 * src/core (R-TST-1: core stays pure C); the URL itself is built there (mfd_help_page_anchor_url).
 */

#include <obs-module.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The help home's page with a topic for every filter, and the button's property name (the test checks it is last). */
#define MFD_HELP_FILTERS_PAGE "obs-filters"
#define MFD_HELP_PROPERTY "mfd_help"

/* Opens url in the browser (UI thread). */
typedef void (*mfd_help_opener)(const char *url);

/* Registers the opener (NULL takes it away again: a click then only logs). UI thread. */
void mfd_help_set_opener(mfd_help_opener f);

/* Opens page (file name without ".html") of the help home in OBS's language, at #anchor when anchor is not NULL or "":
 * through the registered opener, else it logs the URL. UI thread (OBS calls a Properties button on it). */
void mfd_help_open_page(const char *page, const char *anchor);

/* Adds the Help button as the next row of props: a click opens MFD_HELP_FILTERS_PAGE at anchor. The button keeps the
 * anchor pointer, so it must live as long as the module: the macro takes only a string literal ("" anchor "" does not
 * compile for anything else). Add it last. Returns the button (NULL without props). */
#define mfd_properties_add_help(props, anchor) mfd_properties_add_help_literal((props), "" anchor "")
obs_property_t *mfd_properties_add_help_literal(obs_properties_t *props, const char *anchor);

#ifdef __cplusplus
}
#endif
