/*
 * Visual Sidechain - the hotkeys' gate (vs-hotkey-gate.h)
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Without the module pin the gate stays closed (no hotkey is registered, no task acts); with it, hotkey calls and
 * queued tasks enter until OBS's EXIT closes it, and unload waits for a call inside to leave.
 */

#ifdef NDEBUG
#undef NDEBUG
#endif

#include "vs-hotkey-gate.h"
#include "obs/mfd-module-pin.h"

#include <util/platform.h>
#include <util/threading.h>

#include <assert.h>
#include <stdio.h>

static volatile long g_inside;
static volatile long g_left;

static void *call_inside(void *arg)
{
	(void)arg;
	assert(vs_hotkey_gate_enter());
	os_atomic_set_long(&g_inside, 1);
	os_sleep_ms(100);
	os_atomic_set_long(&g_left, 1);
	vs_hotkey_gate_leave();
	return NULL;
}

int main(void)
{
	/* agy final r1 #2: the pin fails: closed, nothing enters */
	mfd_pin_force_failure_for_test(true);
	assert(!vs_hotkey_gate_open_if_pinned());
	assert(!vs_hotkey_gate_enter());
	mfd_pin_force_failure_for_test(false);

	/* pinned: open; a hotkey call and a task nested in it both enter */
	assert(vs_hotkey_gate_open_if_pinned());
	assert(vs_hotkey_gate_enter());
	assert(vs_hotkey_gate_enter());
	vs_hotkey_gate_leave();
	vs_hotkey_gate_leave();

	/* OBS's EXIT: a task queued before it does nothing when it runs */
	vs_hotkey_gate_close();
	assert(!vs_hotkey_gate_enter());

	/* unload waits for a call that entered first */
	assert(vs_hotkey_gate_open_if_pinned());
	pthread_t th;
	assert(pthread_create(&th, NULL, call_inside, NULL) == 0);
	while (!os_atomic_load_long(&g_inside))
		os_sleep_ms(1);
	vs_hotkey_gate_close_and_drain();
	assert(os_atomic_load_long(&g_left) == 1);
	assert(!vs_hotkey_gate_enter());
	pthread_join(th, NULL);

	puts("test-hotkey-gate: all assertions passed");
	return 0;
}
