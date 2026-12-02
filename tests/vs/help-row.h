/*
 * Visual Sidechain tests - the Help row of a filter's Properties
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Fadester 1.7.0 (help everywhere, design v2 A5): every registered filter's Properties end with the Help button,
 * mfd_help, a plain button (not OBS_BUTTON_URL, which asks "Open this link?" first) that opens the filter's topic of
 * Fadester Help's obs-filters page.
 */

#pragma once

#include "obs/mfd-help-open.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char vs_test_help_opened[512];

static void vs_test_help_opener(const char *url)
{
	snprintf(vs_test_help_opened, sizeof(vs_test_help_opened), "%s", url);
}

/* props' last row is the Help button, and a click opens obs-filters.html#<anchor> in OBS's language (en here) */
static void vs_test_assert_help_is_last_row(obs_properties_t *props, const char *anchor)
{
	obs_property_t *last = NULL;
	for (obs_property_t *p = obs_properties_first(props); p; obs_property_next(&p))
		last = p;
	assert(last);
	assert(strcmp(obs_property_name(last), MFD_HELP_PROPERTY) == 0);
	assert(obs_property_get_type(last) == OBS_PROPERTY_BUTTON);
	assert(obs_property_button_type(last) == OBS_BUTTON_DEFAULT);

	char expected[256];
	snprintf(expected, sizeof(expected),
		 "https://jbrick2070.github.io/streamdeck-fadester/help/en/obs-filters.html#%s", anchor);
	vs_test_help_opened[0] = '\0';
	mfd_help_set_opener(vs_test_help_opener);
	assert(!obs_property_button_clicked(last, NULL));
	mfd_help_set_opener(NULL);
	assert(strcmp(vs_test_help_opened, expected) == 0);
}
