/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

/* The Fadester Desk's OBS hotkeys (1.7.0): which actions there are, the names OBS saves their keys under and the labels
 * Settings > Hotkeys shows. Pure C17 with no OBS headers (R-TST-1): obs/mfd-hotkeys.cpp registers them, and
 * tests/test-desk-hotkeys.c checks this table. */

#include <stddef.h>

#include "core/vj-pads.h"

#ifdef __cplusplus
extern "C" {
#endif

enum mfd_desk_hotkey {
	MFD_DESK_HK_FADE = 0,    /* Fade Preview to Program (the dock's Fade) */
	MFD_DESK_HK_BLACKOUT,    /* Blackout on or off */
	MFD_DESK_HK_SCENE_FIRST, /* the five scene buttons */
	MFD_DESK_HK_SCENE_LAST = MFD_DESK_HK_SCENE_FIRST + (int)MFD_VJ_SCENES - 1,
	MFD_DESK_HK_SCENE_FADE_FIRST, /* the top row: pad 0 the cut, pads 1..7 the fades over 32 .. 1/2 beats */
	MFD_DESK_HK_SCENE_FADE_LAST = MFD_DESK_HK_SCENE_FADE_FIRST + (int)MFD_VJ_STRIPS - 1,
	MFD_DESK_HK_COUNT
};

/* The internal name OBS saves the keys under (never shown, never translated). "" for an action out of range. */
void mfd_desk_hotkey_name(int action, char *out, size_t size);

/* The label in the language OBS runs in (mfd_text), with OBS's own words for Preview and Program. "" for an action
 * out of range. */
void mfd_desk_hotkey_label(int action, char *out, size_t size);

#ifdef __cplusplus
}
#endif
