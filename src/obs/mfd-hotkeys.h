/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * OBS hotkeys for the Fadester Desk's whole-scene actions (1.6.0), in Settings > Hotkeys: Fade Preview to Program,
 * Blackout, the five scene buttons, the top row's cut and its fades over 32 to 1/2 beats (core/desk-hotkeys.h). Each
 * does what the dock's button does, with or without an APC40. Their keys are saved by OBS in the profile and read back
 * here when the frontend has loaded and when the profile changes, as Visual Sidechain's hotkeys are. Registers nothing
 * when the module cannot be kept loaded (obs/mfd-module-pin.h). UI thread (module load).
 */
void mfd_hotkeys_register(void);

/* Unregisters them; no hotkey call or posted action acts on the engine after this returns. UI thread (module unload),
 * before the engine shuts down. */
void mfd_hotkeys_shutdown(void);

#ifdef MFD_ENGINE_TEST_HOOKS
/* Tests: open the gate without registering (no OBS), run an action as a posted hotkey would (false when the gate turned
 * it back), and pass a frontend event. */
void mfd_hotkeys_open_for_test(void);
bool mfd_hotkeys_run_for_test(int action);
void mfd_hotkeys_frontend_event_for_test(int event);
/* Whether mfd_hotkeys_register registered them (it does not when the module pin fails). */
bool mfd_hotkeys_registered_for_test(void);
#endif

#ifdef __cplusplus
}
#endif
