/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/*
 * OBS hotkeys for the Fadester Desk's whole-scene actions (1.6.0), in Settings > Hotkeys: Fade Preview on air,
 * Blackout, the five scene buttons, the top row's cut and its fades over 32 to 1/2 beats. Each does what the dock's
 * button does, with or without an APC40. Their keys are saved by OBS in the profile and read back here when the
 * frontend has loaded and when the profile changes, as Visual Sidechain's hotkeys are. UI thread (module load).
 */
void mfd_hotkeys_register(void);

/* Unregisters them; no hotkey call or posted action acts on the engine after this returns. UI thread (module unload), before
 * the engine shuts down. */
void mfd_hotkeys_shutdown(void);

#ifdef __cplusplus
}
#endif
