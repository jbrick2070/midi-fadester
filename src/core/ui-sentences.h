/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/midi-types.h"
#include "core/slot-messages.h"
#include "core/takeover.h"
#include "core/tbar-logic.h"
#include "midi/winmm-device.h"

#ifdef __cplusplus
extern "C" {
#endif

enum mfd_ui_severity {
	MFD_UI_SEVERITY_NONE = 0,
	MFD_UI_SEVERITY_AMBER,
	MFD_UI_SEVERITY_RED,
};

enum mfd_ui_strip_action {
	MFD_UI_ACTION_SETUP = 0,
	MFD_UI_ACTION_TURN_ON_STUDIO_MODE,
};

enum mfd_ui_pickup_arrow {
	MFD_UI_ARROW_NONE = 0,
	MFD_UI_ARROW_UP,    /* ↑ (vertical fader) */
	MFD_UI_ARROW_DOWN,  /* ↓ (vertical fader) */
	MFD_UI_ARROW_RIGHT, /* → (horizontal crossfader) */
	MFD_UI_ARROW_LEFT,  /* ← (horizontal crossfader) */
};

struct mfd_ui_controller_presentation {
	char display_name[64];
	bool dot_green;
	char status_sentence[192];
	bool show_reconnect;
	bool neutral; /* no MIDI controller is expected: grey, no warning colour, no Reconnect */
};

/*
 * What the MIDI side says when Midi Fadester is used with any controller, or none (onboarding v2, decision 6). A device
 * is expected when the user chose a port, picked a layout, or a port has opened before; only then is a missing one a
 * warning. "Explicitly" expected (a chosen port or layout) warns even while a controller app (Stream Deck, OpenDeck,
 * Fadester Companion) is connected; one only used before stays quiet then.
 */
enum mfd_ui_midi_tone {
	MFD_UI_MIDI_TONE_OK = 0, /* a MIDI device is open */
	MFD_UI_MIDI_TONE_NEUTRAL,
	MFD_UI_MIDI_TONE_WARN,
};

struct mfd_ui_midi_expect_in {
	bool connected;
	const char *opened_name;
	const char *configured_name; /* the port the user chose; "" = Auto-Detect */
	const char *last_name;       /* the last port that opened, in this or an earlier session; "" = none yet */
	bool layout_chosen;          /* the user picked a controller layout (Generic names no desk: it expects none) */
	int layout;                  /* enum mfd_controller_profile of that layout */
	bool controller_app_present; /* Stream Deck, OpenDeck or Fadester Companion said hello (vendor "presence") */
	enum mfd_winmm_error_kind error_kind; /* why no port is open: a busy or failing port is always said */
	const char *error_device_name;        /* the port that error is about ("" when none) */
};

struct mfd_ui_midi_status {
	enum mfd_ui_midi_tone tone;
	bool expected;          /* some device is expected */
	bool explicit_expected; /* ... because the user chose a port or a layout */
	bool port_trouble;      /* a port is there but busy or failing: Reconnect, with the error's own sentence */
	bool show_reconnect;
	char device[128]; /* the device spoken of ("" when none) */
	char line[192];   /* "X connected" / "No MIDI controller selected" / "X not connected" */
};

void mfd_ui_format_midi_status(const struct mfd_ui_midi_expect_in *in, struct mfd_ui_midi_status *out);

/* The controller bar of the settings window and the controller window, by the same rule as the dock: nothing
 * expected is neutral; a device only used before, while a controller app is connected, is said in grey with
 * Reconnect kept; an expected device missing is the usual warning. A busy or failing port is a warning when that
 * device is expected or no controller app is connected, else its sentence is said in grey with Reconnect. */
void mfd_ui_format_controller_for_midi(const struct mfd_ui_midi_expect_in *in,
				       struct mfd_ui_controller_presentation *out);

struct mfd_ui_strip_input {
	int slot_index;
	const char *slot_label;
	bool is_horizontal;
	bool enabled;
	enum mfd_midi_msg_type addr_type;
	enum mfd_target_type target_type;
	bool auto_follow; /* a fader the plugin filled from the scene on air: it moves to the new scene's source */
	const char *scene_name;
	const char *source_a_name;
	const char *source_b_name;
	const char *filter_name;
	const char *filter_prop;
	const char *filter_prop_label;
	const char *display_value;
	bool available;
	const char *reason;               /* English reason (shown until the UI words it from reason_msg) */
	const struct mfd_msg *reason_msg; /* reason code + arguments; NULL when unknown */
	float raw_norm;
	float applied_val;
	float alpha_a;
	float alpha_b;
	float audio_db;
	bool auto_fade_active;
	enum mfd_tbar_state tbar_state;
	enum mfd_takeover_state takeover_state;
	enum mfd_takeover_hint takeover_hint;
	bool has_last_fader;
	bool polarity_reversed;
	float target_obs;
};

struct mfd_ui_strip_presentation {
	char title[64];
	bool dimmed;
	int bar_percent;
	bool show_pickup_marker;
	int pickup_target_percent;
	enum mfd_ui_pickup_arrow arrow;
	char arrow_glyph[8];
	char state_readout[128];
	bool at_end; /* parked at a rail ("At end.") */
	char assignment_sentence[192];
	char svg_short_label[96];
	char status_sentence[192];
	enum mfd_ui_severity severity;
	bool show_finish_now;
	enum mfd_ui_strip_action bottom_action;
	char bottom_button_text[48];
};

void mfd_ui_strip_title(int slot_index, const char *slot_label, char *out, size_t out_size);
/* The strip as named in a sentence: the short title, but "Fader n" for a numbered fader with a default label. */
void mfd_ui_strip_name(int slot_index, const char *slot_label, char *out, size_t out_size);
/* "-inf dB" / "-6.0 dB" and "65%" in the language OBS runs in. */
void mfd_ui_format_db(float db, char *out, size_t out_size);
void mfd_ui_format_percent(int percent, char *out, size_t out_size);
/* A slot reason or engine error worded in the language OBS runs in (the English stays for logs and the API). */
void mfd_ui_format_msg(const struct mfd_msg *msg, char *out, size_t out_size);
/* The MIDI device error banner from the error's kind and device, in the Strips bar's words; the operation and the
 * WinMM code stay in the log with the English last_error, which the API keeps. Writes "" for MFD_WINMM_OK. */
void mfd_ui_format_device_error(enum mfd_winmm_error_kind kind, enum mfd_winmm_operation operation, uint32_t error_code,
				const char *device_name, char *out, size_t out_size);

void mfd_ui_format_controller_status(bool connected, const char *configured_name, const char *opened_name,
				     enum mfd_winmm_error_kind error_kind, struct mfd_ui_controller_presentation *out);
/* The same, for a controller that may not be expected at all (mfd_ui_format_midi_status): with expected false and
 * nothing open, a neutral "No MIDI controller selected" without Reconnect (a busy or failing port still says so).
 * expected_name names the expected device when no port is configured. The call above is this with expected true. */
void mfd_ui_format_controller_status_ex(bool connected, const char *configured_name, const char *opened_name,
					enum mfd_winmm_error_kind error_kind, bool expected, const char *expected_name,
					struct mfd_ui_controller_presentation *out);

void mfd_ui_format_strip_presentation(const struct mfd_ui_strip_input *in, struct mfd_ui_strip_presentation *out);

void mfd_ui_format_finished_sentence(int slot_index, const char *slot_label, enum mfd_target_type target_type,
				     const char *scene_name, const char *source_a_name, const char *source_b_name,
				     char *out, size_t out_size);

void mfd_ui_format_finished_sentence_ex(int slot_index, const char *slot_label, enum mfd_target_type target_type,
					const char *scene_name, const char *source_a_name, const char *source_b_name,
					const char *filter_name, const char *filter_prop_label, char *out,
					size_t out_size);

void mfd_ui_format_live_scene_note(const char *scene_name, char *out, size_t out_size);

void mfd_ui_format_shared_layer_note(const char *layer_name, const char *const *other_scenes, size_t other_scene_count,
				     char *out, size_t out_size);

void mfd_ui_format_last_move(int last_moved_slot_index, const char *slot_label, bool has_last_midi,
			     const struct mfd_midi_decoded *last_midi, char *out, size_t out_size);

void mfd_ui_format_zone3_status(bool studio_mode_active, const char *preview_scene, const char *program_scene,
				const char *last_move_text, char *out, size_t out_size);

const char *mfd_ui_target_plain_name(enum mfd_target_type target_type);
const char *mfd_ui_curve_plain_name(enum mfd_crossfade_curve curve);
const char *mfd_ui_curve_plain_description(enum mfd_crossfade_curve curve);

#ifdef __cplusplus
}
#endif
