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
 * Keeps this module loaded until the process ends. obs-websocket copies a request's callback before it calls it, so a
 * call can still arrive after the request was unregistered, even after obs_module_unload returned; with the module
 * pinned, such a late call runs this module's code, finds its vendor's gate closed (obs/mfd-call-gate.h) and returns,
 * instead of jumping into unloaded memory (Codex review of 1.6.0, finding 1). OBS unloads modules only at exit, so
 * nothing is kept longer. Both vendors (midi-fadester and visual-sidechain) call it once they are registered; only the
 * first call does anything. Main thread (module load). Returns whether the module is pinned. Nothing that can be
 * called after unload is published unless it is: no obs-websocket request of either vendor, no in-process bridge proc
 * (libobs keeps procs until it exits) and no hotkey (T-bar design v7, 3.1; Codex final review, finding 2).
 */
bool mfd_pin_module_for_late_callbacks(void);

#ifdef MFD_ENGINE_TEST_HOOKS /* the test programs only, never the plugin */
/* While set, the pin reports failure, as a system that refuses it would (test-vendor-api). */
void mfd_pin_force_failure_for_test(bool fail);
#endif

#ifdef __cplusplus
}
#endif
