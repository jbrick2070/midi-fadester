/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-hotkeys.h"

#include "core/desk-hotkeys.h"
#include "obs/mfd-call-gate.h"
#include "obs/mfd-engine.h"
#include "obs/mfd-module-pin.h"
#include "plugin-support.h"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <QCoreApplication>
#include <QMetaObject>

#include <cstdint>

static obs_hotkey_id g_ids[MFD_DESK_HK_COUNT];
static bool g_registered;
static bool g_frontend_cb; /* UI thread: our frontend event callback is registered */

/* Hotkey callbacks come on the UI thread (a key press) or on obs-websocket's thread (TriggerHotkeyByName), with
 * libobs's hotkey lock held either way; the posted actions run on the UI thread later, maybe after OBS has exited or
 * the module has shut down. Both enter this gate first. It closes when OBS sends EXIT (OBS has cleared its scenes by
 * then, and flushes posted events before modules unload, so a Blackout posted just before would build its black
 * source on a scene-less OBS) and at the latest in mfd_hotkeys_shutdown. */
static struct mfd_call_gate g_gate = MFD_CALL_GATE_INIT;

/* True when the action ran (the gate was open). */
static bool run_action(int action)
{
	if (!mfd_call_gate_enter(&g_gate)) {
		return false; /* OBS exited or the module shut down since it was posted */
	}
	struct mfd_engine *eng = mfd_engine_get();
	if (action == MFD_DESK_HK_FADE) {
		mfd_engine_desk_fade(eng);
	} else if (action == MFD_DESK_HK_BLACKOUT) {
		mfd_engine_desk_blackout(eng);
	} else if (action >= MFD_DESK_HK_SCENE_FIRST && action <= MFD_DESK_HK_SCENE_LAST) {
		(void)mfd_engine_hotkey_scene(eng, action - MFD_DESK_HK_SCENE_FIRST);
	} else if (action >= MFD_DESK_HK_SCENE_FADE_FIRST && action <= MFD_DESK_HK_SCENE_FADE_LAST) {
		mfd_engine_desk_scene_fade(eng, action - MFD_DESK_HK_SCENE_FADE_FIRST);
	}
	mfd_call_gate_leave(&g_gate);
	return true;
}

/* Only posts the action: it runs on the UI thread from Qt's event loop, after libobs has let go of its hotkey lock, as
 * the dock's buttons do, so the engine's locks are never taken inside the hotkey lock (see the lock-order note in
 * vs-module.c). Always queued, also from a key press on the UI thread: obs_queue_task would run it in place there,
 * still inside the hotkey lock. */
static void on_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (!pressed || !mfd_call_gate_enter(&g_gate)) {
		return;
	}
	const int action = (int)(uintptr_t)data;
	QCoreApplication *app = QCoreApplication::instance();
	if (app) {
		QMetaObject::invokeMethod(
			app, [action]() { (void)run_action(action); }, Qt::QueuedConnection);
	}
	mfd_call_gate_leave(&g_gate);
}

/* Settings > Hotkeys saves every frontend hotkey in the profile's [Hotkeys] section by name, but OBS reads back only
 * its own; ours are read here, as Visual Sidechain's are (vs-module.c). obs_hotkey_load clears the old keys first. */
static void load_bindings(void)
{
	config_t *profile = obs_frontend_get_profile_config();
	for (int i = 0; i < MFD_DESK_HK_COUNT; i++) {
		if (g_ids[i] == OBS_INVALID_HOTKEY_ID) {
			continue;
		}
		char name[64];
		mfd_desk_hotkey_name(i, name, sizeof(name));
		const char *json = profile ? config_get_string(profile, "Hotkeys", name) : NULL;
		obs_data_t *data = (json && *json) ? obs_data_create_from_json(json) : NULL;
		obs_data_array_t *bindings = data ? obs_data_get_array(data, "bindings") : NULL;
		obs_hotkey_load(g_ids[i], bindings);
		obs_data_array_release(bindings);
		obs_data_release(data);
	}
}

static void on_frontend_event(enum obs_frontend_event event, void *data)
{
	UNUSED_PARAMETER(data);
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING || event == OBS_FRONTEND_EVENT_PROFILE_CHANGED) {
		load_bindings();
	}
	if (event == OBS_FRONTEND_EVENT_EXIT) {
		/* nothing a hotkey posted acts after this (closing does not block); shutdown still unregisters the
		 * hotkeys and waits */
		mfd_call_gate_close(&g_gate);
		if (g_frontend_cb) {
			/* OBS takes its callbacks away right after EXIT, before modules unload */
			g_frontend_cb = false;
			obs_frontend_remove_event_callback(on_frontend_event, NULL);
		}
	}
}

void mfd_hotkeys_register(void)
{
	if (g_registered) {
		return;
	}
	/* an action posted before unload may run after it: no hotkey is registered unless the module stays loaded */
	if (!mfd_pin_module_for_late_callbacks()) {
		obs_log(LOG_WARNING,
			"Could not keep the module loaded; the Fadester Desk's hotkeys are not registered");
		return;
	}
	mfd_call_gate_open(&g_gate);
	for (int i = 0; i < MFD_DESK_HK_COUNT; i++) {
		char name[64];
		char label[256];
		mfd_desk_hotkey_name(i, name, sizeof(name));
		mfd_desk_hotkey_label(i, label, sizeof(label));
		g_ids[i] = obs_hotkey_register_frontend(name, label, on_hotkey, (void *)(uintptr_t)i);
	}
	g_registered = true;
	obs_frontend_add_event_callback(on_frontend_event, NULL);
	g_frontend_cb = true;
}

void mfd_hotkeys_shutdown(void)
{
	if (!g_registered) {
		return;
	}
	g_registered = false;
	mfd_call_gate_close(&g_gate); /* no hotkey call or posted action enters after this */
	if (g_frontend_cb) {          /* already gone when OBS sent EXIT */
		g_frontend_cb = false;
		obs_frontend_remove_event_callback(on_frontend_event, NULL);
	}
	for (int i = 0; i < MFD_DESK_HK_COUNT; i++) {
		if (g_ids[i] != OBS_INVALID_HOTKEY_ID) {
			obs_hotkey_unregister(g_ids[i]);
			g_ids[i] = OBS_INVALID_HOTKEY_ID;
		}
	}
	mfd_call_gate_wait_idle(&g_gate); /* a call from obs-websocket's thread that entered first has left */
}

#ifdef MFD_ENGINE_TEST_HOOKS
void mfd_hotkeys_open_for_test(void)
{
	mfd_call_gate_open(&g_gate);
}

bool mfd_hotkeys_run_for_test(int action)
{
	return run_action(action);
}

void mfd_hotkeys_frontend_event_for_test(int event)
{
	on_frontend_event((enum obs_frontend_event)event, NULL);
}

bool mfd_hotkeys_registered_for_test(void)
{
	return g_registered;
}
#endif
