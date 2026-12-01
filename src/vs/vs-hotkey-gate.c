/*
 * Visual Sidechain, part of Midi Fadester since 0.9.0
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "vs-hotkey-gate.h"
#include "obs/mfd-call-gate.h"
#include "obs/mfd-module-pin.h"

static struct mfd_call_gate g_gate = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, true};

bool vs_hotkey_gate_open_if_pinned(void)
{
	if (!mfd_pin_module_for_late_callbacks())
		return false;
	mfd_call_gate_open(&g_gate);
	return true;
}

bool vs_hotkey_gate_enter(void)
{
	return mfd_call_gate_enter(&g_gate);
}

void vs_hotkey_gate_leave(void)
{
	mfd_call_gate_leave(&g_gate);
}

void vs_hotkey_gate_close(void)
{
	mfd_call_gate_close(&g_gate);
}

void vs_hotkey_gate_close_and_drain(void)
{
	mfd_call_gate_close(&g_gate);
	mfd_call_gate_wait_idle(&g_gate);
}
