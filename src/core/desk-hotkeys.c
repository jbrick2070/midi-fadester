/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "core/desk-hotkeys.h"

#include "core/mfd-text.h"

#include <stdio.h>

/* The top row's fade lengths in beats as its pads are labelled (pad i: 32 / 2^(i - 1)); pads 6 and 7 (1 and 1/2 beat)
 * have their own texts, so no language shows "1 beats". */
static const char *const k_pad_beats[MFD_VJ_STRIPS] = {"", "32", "16", "8", "4", "2", "", ""};

void mfd_desk_hotkey_name(int action, char *out, size_t size)
{
	if (!out || size == 0) {
		return;
	}
	out[0] = '\0';
	if (action == MFD_DESK_HK_FADE) {
		snprintf(out, size, "midi_fadester_fade_preview");
	} else if (action == MFD_DESK_HK_BLACKOUT) {
		snprintf(out, size, "midi_fadester_blackout");
	} else if (action >= MFD_DESK_HK_SCENE_FIRST && action <= MFD_DESK_HK_SCENE_LAST) {
		snprintf(out, size, "midi_fadester_scene_%d", action - MFD_DESK_HK_SCENE_FIRST + 1);
	} else if (action == MFD_DESK_HK_SCENE_FADE_FIRST) {
		snprintf(out, size, "midi_fadester_scene_cut");
	} else if (action > MFD_DESK_HK_SCENE_FADE_FIRST && action <= MFD_DESK_HK_SCENE_FADE_LAST) {
		snprintf(out, size, "midi_fadester_scene_fade_pad_%d", action - MFD_DESK_HK_SCENE_FADE_FIRST);
	}
}

void mfd_desk_hotkey_label(int action, char *out, size_t size)
{
	if (!out || size == 0) {
		return;
	}
	out[0] = '\0';
	char number[8];
	const char *values[1] = {number};
	const int pad = action - MFD_DESK_HK_SCENE_FADE_FIRST;
	if (action == MFD_DESK_HK_FADE) {
		snprintf(out, size, "%s", mfd_text("Hotkey.Desk.Fade", "Midi Fadester: Fade Preview to Program"));
	} else if (action == MFD_DESK_HK_BLACKOUT) {
		snprintf(out, size, "%s", mfd_text("Hotkey.Desk.Blackout", "Midi Fadester: Blackout (toggle)"));
	} else if (action >= MFD_DESK_HK_SCENE_FIRST && action <= MFD_DESK_HK_SCENE_LAST) {
		snprintf(number, sizeof(number), "%d", action - MFD_DESK_HK_SCENE_FIRST + 1);
		mfd_text_fill(out, size,
			      mfd_text("Hotkey.Desk.Scene",
				       "Midi Fadester: Scene %1 (to Preview, then fade to Program)"),
			      values, 1);
	} else if (pad == 0) {
		snprintf(out, size, "%s", mfd_text("Hotkey.Desk.Cut", "Midi Fadester: Cut Preview to Program"));
	} else if (pad == 6) {
		snprintf(out, size, "%s",
			 mfd_text("Hotkey.Desk.SceneFadeOne", "Midi Fadester: Fade Preview to Program (1 beat)"));
	} else if (pad == 7) {
		snprintf(out, size, "%s",
			 mfd_text("Hotkey.Desk.SceneFadeHalf",
				  "Midi Fadester: Fade Preview to Program (\xC2\xBD beat)"));
	} else if (pad >= 1 && pad <= 5) {
		snprintf(number, sizeof(number), "%s", k_pad_beats[pad]);
		mfd_text_fill(out, size,
			      mfd_text("Hotkey.Desk.SceneFade", "Midi Fadester: Fade Preview to Program (%1 beats)"),
			      values, 1);
	}
}
