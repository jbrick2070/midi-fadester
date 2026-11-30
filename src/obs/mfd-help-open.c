/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-help-open.h"
#include "core/help-url.h"
#include "plugin-support.h"

static mfd_help_opener g_opener = NULL;

void mfd_help_set_opener(mfd_help_opener f)
{
	g_opener = f;
}

void mfd_help_open_page(const char *page, const char *anchor)
{
	char url[512];
	/* obs_get_locale reads OBS's core: a test program without it running gets English */
	mfd_help_page_anchor_url(obs_initialized() ? obs_get_locale() : NULL, page, anchor, url, sizeof(url));
	if (g_opener) {
		g_opener(url);
		return;
	}
	obs_log(LOG_INFO, "Help: no browser opener, the help is at %s", url);
}

static bool help_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(property);
	mfd_help_open_page(MFD_HELP_FILTERS_PAGE, (const char *)data);
	return false; /* nothing in the window changes */
}

obs_property_t *mfd_properties_add_help_literal(obs_properties_t *props, const char *anchor)
{
	if (!props) {
		return NULL;
	}
	/* a plain button, not OBS_BUTTON_URL: that one asks "Open this link?" first, and Help is one click */
	obs_property_t *p = obs_properties_add_button2(props, MFD_HELP_PROPERTY, obs_module_text("Dialog.Help"),
						       help_clicked, (void *)anchor);
	obs_property_set_long_description(p, obs_module_text("Filter.HelpTip"));
	return p;
}
