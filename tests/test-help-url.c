/*
 * Midi Fadester — test-help-url
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Fadester Help from the filters (help everywhere, design v2 A0 and A5): the language pick against the suite's shared
 * vector file (tests/vectors/help-lang.tsv, the same file in streamdeck-fadester and obs-playlister), the topic URL,
 * the opener hook (with none registered a click only logs the address), and the Help button as the last row of the
 * Midi Fadester fade filter's Properties, opening obs-filters.html#fade, right under the version row.
 */

#include "core/help-url.h"
#include "obs/mfd-help-open.h"
#include "obs/mfd-layer-filter.h"
#include "plugin-support.h"

#include <obs-module.h>
#include <util/base.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

OBS_DECLARE_MODULE()

/* The key itself: the locale checks (check-locale-keys, check-locale-files) test the real texts. */
const char *obs_module_text(const char *key)
{
	return key;
}

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

#define BASE "https://jbrick2070.github.io/streamdeck-fadester/help/"

/* Every row of the shared vector file gives its folder; the file has every row the design lists. */
static int test_vectors(void)
{
	FILE *f = fopen(MFD_HELP_VECTORS_FILE, "rb");
	REQUIRE(f != NULL);
	char line[256];
	int rows = 0;
	bool saw_null = false, saw_empty = false;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '#' || line[0] == '\0') {
			continue;
		}
		char *tab = strchr(line, '\t');
		REQUIRE(tab != NULL);
		*tab = '\0';
		const char *input = line;
		const char *expected = tab + 1;
		if (strcmp(input, "<null>") == 0) {
			input = NULL;
			saw_null = true;
		} else if (strcmp(input, "<empty>") == 0) {
			input = "";
			saw_empty = true;
		}
		const char *got = mfd_help_lang(input);
		if (strcmp(got, expected) != 0) {
			fprintf(stderr, "FAIL help-lang.tsv: %s -> %s, expected %s\n", input ? input : "<null>", got,
				expected);
			fclose(f);
			return 1;
		}
		++rows;
	}
	fclose(f);
	REQUIRE(rows == 23); /* the 13 languages and the 10 awkward inputs of design v2 A0 */
	REQUIRE(saw_null && saw_empty);
	return 0;
}

static int test_anchor_url(void)
{
	char url[256];
	mfd_help_page_anchor_url("de-DE", MFD_HELP_FILTERS_PAGE, "tubester", url, sizeof(url));
	REQUIRE(strcmp(url, BASE "de/obs-filters.html#tubester") == 0);
	mfd_help_page_anchor_url("zh_Hant_HK", MFD_HELP_FILTERS_PAGE, "shader", url, sizeof(url));
	REQUIRE(strcmp(url, BASE "zh-TW/obs-filters.html#shader") == 0);
	mfd_help_page_anchor_url(NULL, MFD_HELP_FILTERS_PAGE, "modulator", url, sizeof(url));
	REQUIRE(strcmp(url, BASE "en/obs-filters.html#modulator") == 0);
	mfd_help_page_anchor_url("pt-PT", MFD_HELP_FILTERS_PAGE, NULL, url, sizeof(url)); /* no anchor: no "#" */
	REQUIRE(strcmp(url, BASE "pt-BR/obs-filters.html") == 0);
	mfd_help_page_anchor_url("ja-JP", MFD_HELP_FILTERS_PAGE, "", url, sizeof(url));
	REQUIRE(strcmp(url, BASE "ja/obs-filters.html") == 0);
	char tiny[8];
	mfd_help_page_anchor_url("en-US", MFD_HELP_FILTERS_PAGE, "fade", tiny, sizeof(tiny)); /* cut, never overrun */
	REQUIRE(strlen(tiny) == sizeof(tiny) - 1U);
	mfd_help_page_anchor_url("en-US", MFD_HELP_FILTERS_PAGE, "fade", NULL, 16U); /* no buffer: nothing happens */
	return 0;
}

/* What OBS's log received last, and what the test opener was given */
static char g_logged[1024];
static char g_opened[1024];
static int g_opened_count;

static void capture_log(int level, const char *format, va_list args, void *param)
{
	(void)level;
	(void)param;
	vsnprintf(g_logged, sizeof(g_logged), format, args);
}

static void test_opener(const char *url)
{
	snprintf(g_opened, sizeof(g_opened), "%s", url);
	++g_opened_count;
}

/* Before OBS's core runs (the help is in English) and with no opener: the address is logged, nothing else happens. */
static int test_no_opener_only_logs(void)
{
	mfd_help_set_opener(NULL);
	g_logged[0] = '\0';
	g_opened_count = 0;
	mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "fade");
	REQUIRE(strstr(g_logged, BASE "en/obs-filters.html#fade") != NULL);
	REQUIRE(g_opened_count == 0);
	return 0;
}

static obs_property_t *last_property(obs_properties_t *props)
{
	obs_property_t *last = NULL;
	for (obs_property_t *p = obs_properties_first(props); p; obs_property_next(&p)) {
		last = p;
	}
	return last;
}

/* The row right before the last one. */
static obs_property_t *second_last_property(obs_properties_t *props)
{
	obs_property_t *prev = NULL, *last = NULL;
	for (obs_property_t *p = obs_properties_first(props); p; obs_property_next(&p)) {
		prev = last;
		last = p;
	}
	return prev;
}

/* With OBS's core in German: the fade filter's last row is the Help button, and a click opens its topic once. */
static int test_fade_filter_help_button(void)
{
	mfd_help_set_opener(test_opener);
	g_opened_count = 0;
	mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "fade");
	REQUIRE(g_opened_count == 1);
	REQUIRE(strcmp(g_opened, BASE "de/obs-filters.html#fade") == 0);

	obs_properties_t *props = obs_get_source_properties(MFD_LAYER_FILTER_ID);
	REQUIRE(props != NULL);
	obs_property_t *help = last_property(props);
	REQUIRE(help != NULL);
	REQUIRE(strcmp(obs_property_name(help), MFD_HELP_PROPERTY) == 0);
	REQUIRE(obs_property_get_type(help) == OBS_PROPERTY_BUTTON);
	REQUIRE(obs_property_button_type(help) == OBS_BUTTON_DEFAULT); /* not OBS_BUTTON_URL: no "Open this link?" */
	REQUIRE(strcmp(obs_property_description(help), "Dialog.Help") == 0);
	REQUIRE(strcmp(obs_property_long_description(help), "Filter.HelpTip") == 0);
	/* the version row right above Help, as on the other Midi Fadester filters: "Midi Fadester <version>" */
	obs_property_t *version = second_last_property(props);
	REQUIRE(version != NULL);
	REQUIRE(strcmp(obs_property_name(version), MFD_LAYER_VERSION_PROPERTY) == 0);
	REQUIRE(obs_property_get_type(version) == OBS_PROPERTY_TEXT);
	REQUIRE(obs_property_text_type(version) == OBS_TEXT_INFO);
	char expected_version[96];
	snprintf(expected_version, sizeof(expected_version), "Midi Fadester %s", PLUGIN_VERSION);
	REQUIRE(strcmp(obs_property_description(version), expected_version) == 0);
	REQUIRE(strlen(PLUGIN_VERSION) >= 5U && strcmp(PLUGIN_VERSION, "0.0.0") != 0);
	g_opened_count = 0;
	REQUIRE(!obs_property_button_clicked(help, NULL)); /* false: the window is not rebuilt */
	REQUIRE(g_opened_count == 1);
	REQUIRE(strcmp(g_opened, BASE "de/obs-filters.html#fade") == 0);
	obs_properties_destroy(props);

	/* the opener taken away again (the dock's shutdown): a click only logs */
	mfd_help_set_opener(NULL);
	g_opened_count = 0;
	g_logged[0] = '\0';
	props = obs_get_source_properties(MFD_LAYER_FILTER_ID);
	REQUIRE(!obs_property_button_clicked(last_property(props), NULL));
	REQUIRE(g_opened_count == 0);
	REQUIRE(strstr(g_logged, BASE "de/obs-filters.html#fade") != NULL);
	obs_properties_destroy(props);

	REQUIRE(mfd_properties_add_help(NULL, "fade") == NULL);
	return 0;
}

int main(void)
{
	base_set_log_handler(capture_log, NULL);
	if (test_vectors() || test_anchor_url() || test_no_opener_only_logs()) {
		return 1;
	}
	/* Headless libobs only: no OBS executable, modules, video or audio. */
	if (!obs_startup("de-DE", NULL, NULL)) {
		fprintf(stderr, "FAIL obs_startup\n");
		return 1;
	}
	mfd_register_layer_filter();
	int rc = test_fade_filter_help_button();
	obs_shutdown();
	base_set_log_handler(NULL, NULL);
	if (rc == 0) {
		printf("test-help-url: all passed\n");
	}
	return rc;
}
