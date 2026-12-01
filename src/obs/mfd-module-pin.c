/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* Dl_info, dladdr, RTLD_NOLOAD and RTLD_NODELETE in glibc's <dlfcn.h> */
#endif

#include "obs/mfd-module-pin.h"
#include <obs-module.h>
#include <stdbool.h>
#include "plugin-support.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/* An address inside this module (data, so no function pointer is cast to an object pointer) */
static bool g_pinned = false;

#ifdef MFD_ENGINE_TEST_HOOKS
static bool g_force_failure = false;

void mfd_pin_force_failure_for_test(bool fail)
{
	g_force_failure = fail;
}
#endif

bool mfd_pin_module_for_late_callbacks(void)
{
#ifdef MFD_ENGINE_TEST_HOOKS
	if (g_force_failure) {
		return false;
	}
#endif
	if (g_pinned) {
		return true;
	}
#ifdef _WIN32
	HMODULE self = NULL;
	g_pinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
				      (LPCWSTR)&g_pinned, &self) != 0;
#else
	Dl_info info;
	if (dladdr(&g_pinned, &info) != 0 && info.dli_fname) {
		/* RTLD_NOLOAD: the module is loaded already; this only adds a reference that dlclose never drops */
		g_pinned = dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) != NULL;
	}
#endif
	if (!g_pinned) {
		obs_log(LOG_WARNING, "Could not keep the module loaded for late obs-websocket calls");
	}
	return g_pinned;
}
