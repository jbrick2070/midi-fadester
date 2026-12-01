/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-hotkeys.h"

#include "core/mfd-text.h"
#include "obs/mfd-call-gate.h"
#include "obs/mfd-engine.h"
#include "obs/mfd-module-pin.h"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <QCoreApplication>
#include <QMetaObject>

#include <cstdint>
#include <cstdio>

enum mfd_hotkey_action {
	MFD_HK_FADE = 0,
	MFD_HK_BLACKOUT,
	MFD_HK_SCENE_FIRST, /* the five scene buttons */
	MFD_HK_SCENE_LAST = MFD_HK_SCENE_FIRST + (int)MFD_VJ_SCENES - 1,
	MFD_HK_SCENE_FADE_FIRST, /* the top row: pad 0 the cut, pads 1..7 the fades */
	MFD_HK_SCENE_FADE_LAST = MFD_HK_SCENE_FADE_FIRST + (int)MFD_VJ_STRIPS - 1,
	MFD_HK_COUNT
};

/* The top row's fade lengths as its pads are labelled: pad i fades over 32 / 2^(i - 1) beats. */
static const char *const k_pad_beats[MFD_VJ_STRIPS] = {"", "32", "16", "8", "4", "2", "1", "\xC2\xBD"};

static obs_hotkey_id g_ids[MFD_HK_COUNT];
static bool g_registered;
static bool g_frontend_cb; /* UI thread: our frontend event callback is registered */

/* Hotkey callbacks come on the UI thread (a key press) or on obs-websocket's thread (TriggerHotkeyByName), with
 * libobs's hotkey lock held either way; the posted actions run on the UI thread later, maybe after the module has shut
 * down. Both enter this gate first, so neither acts on the engine once mfd_hotkeys_shutdown has closed it. */
static struct mfd_call_gate g_gate = MFD_CALL_GATE_INIT;

/* The internal name OBS saves the keys under (never shown). */
static void hotkey_name(int action, char *out, size_t size)
{
	if (action == MFD_HK_FADE) {
		snprintf(out, size, "midi_fadester_fade_preview");
	} else if (action == MFD_HK_BLACKOUT) {
		snprintf(out, size, "midi_fadester_blackout");
	} else if (action <= MFD_HK_SCENE_LAST) {
		snprintf(out, size, "midi_fadester_scene_%d", action - MFD_HK_SCENE_FIRST + 1);
	} else if (action == MFD_HK_SCENE_FADE_FIRST) {
		snprintf(out, size, "midi_fadester_scene_cut");
	} else {
		snprintf(out, size, "midi_fadester_scene_fade_pad_%d", action - MFD_HK_SCENE_FADE_FIRST);
	}
}

/* What Settings > Hotkeys shows, in the language OBS runs in: the dock's own words for each button. */
static void hotkey_label(int action, char *out, size_t size)
{
	char number[8];
	const char *values[1] = {number};
	if (action == MFD_HK_FADE) {
		snprintf(out, size, "%s", mfd_text("Hotkey.Desk.Fade", "Midi Fadester: Fade Preview on air"));
	} else if (action == MFD_HK_BLACKOUT) {
		snprintf(out, size, "%s",
			 mfd_text("Hotkey.Desk.Blackout",
				  "Midi Fadester: Blackout (the audience sees black; again: back)"));
	} else if (action <= MFD_HK_SCENE_LAST) {
		snprintf(number, sizeof(number), "%d", action - MFD_HK_SCENE_FIRST + 1);
		mfd_text_fill(out, size,
			      mfd_text("Hotkey.Desk.Scene",
				       "Midi Fadester: Scene %1 (to Preview; again: fade it on air)"),
			      values, 1);
	} else if (action == MFD_HK_SCENE_FADE_FIRST) {
		snprintf(out, size, "%s", mfd_text("Hotkey.Desk.Cut", "Midi Fadester: Cut Preview on air at once"));
	} else {
		snprintf(number, sizeof(number), "%s", k_pad_beats[action - MFD_HK_SCENE_FADE_FIRST]);
		mfd_text_fill(out, size,
			      mfd_text("Hotkey.Desk.SceneFade", "Midi Fadester: Fade Preview on air over %1 beats"),
			      values, 1);
	}
}

static void run_action(int action)
{
	if (!mfd_call_gate_enter(&g_gate)) {
		return; /* shut down since it was posted */
	}
	struct mfd_engine *eng = mfd_engine_get();
	if (action == MFD_HK_FADE) {
		mfd_engine_desk_fade(eng);
	} else if (action == MFD_HK_BLACKOUT) {
		mfd_engine_desk_blackout(eng);
	} else if (action <= MFD_HK_SCENE_LAST) {
		(void)mfd_engine_desk_scene(eng, action - MFD_HK_SCENE_FIRST, false);
	} else if (action < MFD_HK_COUNT) {
		mfd_engine_desk_scene_fade(eng, action - MFD_HK_SCENE_FADE_FIRST);
	}
	mfd_call_gate_leave(&g_gate);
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
			app, [action]() { run_action(action); }, Qt::QueuedConnection);
	}
	mfd_call_gate_leave(&g_gate);
}

/* Settings > Hotkeys saves every frontend hotkey in the profile's [Hotkeys] section by name, but OBS reads back only
 * its own; ours are read here, as Visual Sidechain's are (vs-module.c). obs_hotkey_load clears the old keys first. */
static void load_bindings(void)
{
	config_t *profile = obs_frontend_get_profile_config();
	for (int i = 0; i < MFD_HK_COUNT; i++) {
		if (g_ids[i] == OBS_INVALID_HOTKEY_ID) {
			continue;
		}
		char name[64];
		hotkey_name(i, name, sizeof(name));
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
	if (event == OBS_FRONTEND_EVENT_EXIT && g_frontend_cb) {
		/* OBS takes its callbacks away right after EXIT, before modules unload */
		g_frontend_cb = false;
		obs_frontend_remove_event_callback(on_frontend_event, NULL);
	}
}

void mfd_hotkeys_register(void)
{
	if (g_registered) {
		return;
	}
	mfd_call_gate_open(&g_gate);
	mfd_pin_module_for_late_callbacks(); /* an action posted before unload may run after it */
	for (int i = 0; i < MFD_HK_COUNT; i++) {
		char name[64];
		char label[256];
		hotkey_name(i, name, sizeof(name));
		hotkey_label(i, label, sizeof(label));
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
	for (int i = 0; i < MFD_HK_COUNT; i++) {
		if (g_ids[i] != OBS_INVALID_HOTKEY_ID) {
			obs_hotkey_unregister(g_ids[i]);
			g_ids[i] = OBS_INVALID_HOTKEY_ID;
		}
	}
	mfd_call_gate_wait_idle(&g_gate); /* a call from obs-websocket's thread that entered first has left */
}
