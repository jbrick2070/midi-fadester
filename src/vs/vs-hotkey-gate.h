/*
 * Visual Sidechain, part of Midi Fadester since 0.9.0
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The gate of Visual Sidechain's five frontend hotkeys (Panic, Restore, Tap Tempo, Lock BPM, Resync Downbeat) and of
 * the tasks they and the vendor requests queue on OBS's UI thread. A hotkey can be triggered from obs-websocket's
 * thread and a queued task runs later, possibly after unload, so the hotkeys are registered only while the module
 * stays loaded (obs/mfd-module-pin.h), and every callback and task enters the gate and does nothing once it is closed:
 * at OBS's EXIT, and at unload, which also waits for every call inside to leave.
 */

/* Module load: pins the module and opens the gate. False (the gate stays closed): register no hotkey. */
bool vs_hotkey_gate_open_if_pinned(void);
/* True: the call goes on and must call vs_hotkey_gate_leave. False: return at once. */
bool vs_hotkey_gate_enter(void);
void vs_hotkey_gate_leave(void);
/* OBS's EXIT: nothing enters after this (does not wait). */
void vs_hotkey_gate_close(void);
/* Unload: closes the gate and waits until every call inside has left. */
void vs_hotkey_gate_close_and_drain(void);

#ifdef __cplusplus
}
#endif
