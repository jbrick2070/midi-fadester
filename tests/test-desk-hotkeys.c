/*
 * Midi Fadester — test-desk-hotkeys
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The Fadester Desk's OBS hotkeys (core/desk-hotkeys.c): the names OBS saves their keys under stay as they are, and the
 * labels read right in English and in each of the 13 languages (every action labelled, the numbers filled in, no
 * placeholder left, no two alike, and no "1 beats").
 */

#include "core/desk-hotkeys.h"
#include "core/mfd-text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(cond)                                                                   \
	do {                                                                            \
		if (!(cond)) {                                                          \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1;                                                       \
		}                                                                       \
	} while (0)

/* A small key="value" reader for one locale file: enough for these keys, which hold no quotes. */
#define MAX_ENTRIES 2048
static char *g_keys[MAX_ENTRIES];
static char *g_values[MAX_ENTRIES];
static size_t g_count;

static void free_locale(void)
{
	for (size_t i = 0; i < g_count; i++) {
		free(g_keys[i]);
		free(g_values[i]);
	}
	g_count = 0;
}

static int load_locale(const char *path)
{
	free_locale();
	FILE *f = fopen(path, "rb");
	if (!f) {
		return 0;
	}
	static char line[8192];
	while (fgets(line, sizeof(line), f) && g_count < MAX_ENTRIES) {
		char *eq = strchr(line, '=');
		if (!eq || line[0] == '#' || eq[1] != '"') {
			continue;
		}
		*eq = '\0';
		char *value = eq + 2;
		char *end = strrchr(value, '"');
		if (!end) {
			continue;
		}
		*end = '\0';
		g_keys[g_count] = strdup(line);
		g_values[g_count] = strdup(value);
		g_count++;
	}
	fclose(f);
	return 1;
}

static const char *lookup(const char *key)
{
	for (size_t i = 0; i < g_count; i++) {
		if (strcmp(g_keys[i], key) == 0) {
			return g_values[i];
		}
	}
	return NULL;
}

static int check_english(void)
{
	static const char *const names[MFD_DESK_HK_COUNT] = {
		"midi_fadester_fade_preview",     "midi_fadester_blackout",         "midi_fadester_scene_1",
		"midi_fadester_scene_2",          "midi_fadester_scene_3",          "midi_fadester_scene_4",
		"midi_fadester_scene_5",          "midi_fadester_scene_cut",        "midi_fadester_scene_fade_pad_1",
		"midi_fadester_scene_fade_pad_2", "midi_fadester_scene_fade_pad_3", "midi_fadester_scene_fade_pad_4",
		"midi_fadester_scene_fade_pad_5", "midi_fadester_scene_fade_pad_6", "midi_fadester_scene_fade_pad_7",
	};
	static const char *const labels[MFD_DESK_HK_COUNT] = {
		"Midi Fadester: Fade Preview to Program",
		"Midi Fadester: Blackout (toggle)",
		"Midi Fadester: Scene 1 (to Preview, then fade to Program)",
		"Midi Fadester: Scene 2 (to Preview, then fade to Program)",
		"Midi Fadester: Scene 3 (to Preview, then fade to Program)",
		"Midi Fadester: Scene 4 (to Preview, then fade to Program)",
		"Midi Fadester: Scene 5 (to Preview, then fade to Program)",
		"Midi Fadester: Cut Preview to Program",
		"Midi Fadester: Fade Preview to Program (32 beats)",
		"Midi Fadester: Fade Preview to Program (16 beats)",
		"Midi Fadester: Fade Preview to Program (8 beats)",
		"Midi Fadester: Fade Preview to Program (4 beats)",
		"Midi Fadester: Fade Preview to Program (2 beats)",
		"Midi Fadester: Fade Preview to Program (1 beat)",
		"Midi Fadester: Fade Preview to Program (\xC2\xBD beat)",
	};
	mfd_text_set_lookup(NULL);
	char out[256];
	for (int i = 0; i < MFD_DESK_HK_COUNT; i++) {
		mfd_desk_hotkey_name(i, out, sizeof(out));
		REQUIRE(strcmp(out, names[i]) == 0);
		mfd_desk_hotkey_label(i, out, sizeof(out));
		if (strcmp(out, labels[i]) != 0) {
			fprintf(stderr, "action %d: '%s'\n", i, out);
		}
		REQUIRE(strcmp(out, labels[i]) == 0);
	}
	/* out of range: nothing */
	mfd_desk_hotkey_name(-1, out, sizeof(out));
	REQUIRE(out[0] == '\0');
	mfd_desk_hotkey_name(MFD_DESK_HK_COUNT, out, sizeof(out));
	REQUIRE(out[0] == '\0');
	mfd_desk_hotkey_label(MFD_DESK_HK_COUNT, out, sizeof(out));
	REQUIRE(out[0] == '\0');
	return 0;
}

static int check_language(const char *lang)
{
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s.ini", MFD_TEST_LOCALE_DIR, lang);
	REQUIRE(load_locale(path));
	static const char *const keys[] = {"Hotkey.Desk.Fade",         "Hotkey.Desk.Blackout",
					   "Hotkey.Desk.Scene",        "Hotkey.Desk.Cut",
					   "Hotkey.Desk.SceneFade",    "Hotkey.Desk.SceneFadeOne",
					   "Hotkey.Desk.SceneFadeHalf"};
	for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
		const char *t = lookup(keys[k]);
		if (!t || !t[0]) {
			fprintf(stderr, "%s: %s missing\n", lang, keys[k]);
		}
		REQUIRE(t && t[0]);
	}
	mfd_text_set_lookup(lookup);
	char labels[MFD_DESK_HK_COUNT][256];
	for (int i = 0; i < MFD_DESK_HK_COUNT; i++) {
		mfd_desk_hotkey_label(i, labels[i], sizeof(labels[i]));
		REQUIRE(strncmp(labels[i], "Midi Fadester: ", 15) ==
			0);                              /* the product name stays as it is (R-I18N-4) */
		REQUIRE(strchr(labels[i], '%') == NULL); /* every placeholder filled */
		for (int j = 0; j < i; j++) {
			if (strcmp(labels[i], labels[j]) == 0) {
				fprintf(stderr, "%s: actions %d and %d both '%s'\n", lang, j, i, labels[i]);
			}
			REQUIRE(strcmp(labels[i], labels[j]) != 0);
		}
	}
	/* the numbers are in the labels */
	for (int s = 0; s < (int)MFD_VJ_SCENES; s++) {
		char digit[4];
		snprintf(digit, sizeof(digit), "%d", s + 1);
		REQUIRE(strstr(labels[MFD_DESK_HK_SCENE_FIRST + s], digit) != NULL);
	}
	static const char *const beats[] = {"32", "16", "8", "4", "2", "1", "\xC2\xBD"};
	for (int p = 1; p < (int)MFD_VJ_STRIPS; p++) {
		REQUIRE(strstr(labels[MFD_DESK_HK_SCENE_FADE_FIRST + p], beats[p - 1]) != NULL);
	}
	/* The beat labels are one family: the N-beats text is the template with N in place of %1, and the 1-beat and
	 * 1/2-beat texts read the same up to the number (their own noun form may follow), with each other's number swapped
	 * the only difference between them. */
	const char *tmpl = lookup("Hotkey.Desk.SceneFade");
	const char *at = strstr(tmpl, "%1");
	REQUIRE(at != NULL);
	const size_t head = (size_t)(at - tmpl);
	const char *tail = at + 2;
	for (int p = 1; p <= 5; p++) {
		char want[256];
		snprintf(want, sizeof(want), "%.*s%s%s", (int)head, tmpl, beats[p - 1], tail);
		if (strcmp(labels[MFD_DESK_HK_SCENE_FADE_FIRST + p], want) != 0) {
			fprintf(stderr, "%s: pad %d '%s', expected '%s'\n", lang, p,
				labels[MFD_DESK_HK_SCENE_FADE_FIRST + p], want);
		}
		REQUIRE(strcmp(labels[MFD_DESK_HK_SCENE_FADE_FIRST + p], want) == 0);
	}
	const char *one = labels[MFD_DESK_HK_SCENE_FADE_FIRST + 6];
	const char *half = labels[MFD_DESK_HK_SCENE_FADE_FIRST + 7];
	REQUIRE(strncmp(one, tmpl, head) == 0 && one[head] == '1' && !(one[head + 1] >= '0' && one[head + 1] <= '9'));
	REQUIRE(strncmp(half, tmpl, head) == 0 && strncmp(half + head, "\xC2\xBD", 2) == 0);
	REQUIRE(strcmp(one + head + 1, half + head + 2) == 0); /* the same after the number */
	REQUIRE(strstr(one, "\xC2\xBD") == NULL);
	if (strcmp(lang, "en-US") == 0) { /* English: singular after 1 and 1/2 */
		REQUIRE(strstr(one, "1 beats") == NULL && strstr(half, "\xC2\xBD beats") == NULL);
	}
	/* the Fadester Desk dock's pad tips, the same family */
	const char *dtmpl = lookup("Desk.Tip.SceneFade");
	const char *done = lookup("Desk.Tip.SceneFadeOne");
	const char *dhalf = lookup("Desk.Tip.SceneFadeHalf");
	REQUIRE(dtmpl && done && dhalf);
	const char *dat = strstr(dtmpl, "%1");
	REQUIRE(dat != NULL);
	const size_t dhead = (size_t)(dat - dtmpl);
	REQUIRE(strncmp(done, dtmpl, dhead) == 0 && done[dhead] == '1' &&
		!(done[dhead + 1] >= '0' && done[dhead + 1] <= '9'));
	REQUIRE(strncmp(dhalf, dtmpl, dhead) == 0 && strncmp(dhalf + dhead, "\xC2\xBD", 2) == 0);
	REQUIRE(strcmp(done + dhead + 1, dhalf + dhead + 2) == 0);
	mfd_text_set_lookup(NULL);
	free_locale();
	return 0;
}

int main(void)
{
	if (check_english()) {
		return 1;
	}
	static const char *const langs[] = {"en-US", "de-DE", "es-ES", "fr-FR", "it-IT", "ja-JP", "ko-KR",
					    "nl-NL", "pt-BR", "ru-RU", "tr-TR", "zh-CN", "zh-TW"};
	for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); i++) {
		if (check_language(langs[i])) {
			fprintf(stderr, "language %s failed\n", langs[i]);
			return 1;
		}
	}
	printf("test-desk-hotkeys: all passed\n");
	return 0;
}
