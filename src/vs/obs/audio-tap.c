/*
 * Visual Sidechain - OBS 33 Audio Tap Manager & Shared GPU FFT Textures
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "audio-tap.h"
#include "plugin-support.h"
#include "text.h"
#include "vendor-api.h"

#include <media-io/audio-io.h>
#include <util/threading.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define S_TAP_STATUS_WARNING "tap_status_warning"
#define S_TAP_REFRESH_STATUS "tap_refresh_status"

/* Guards the live tap list so a late source audio callback cannot touch a tap being destroyed (BUG-5).
 * Taken inside source_audio_capture_callback (under OBS's audio-callback lock); never held across libobs calls. */
static pthread_mutex_t g_tap_live_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct vs_audio_tap *g_tap_live_head = NULL;

static void tap_live_add(struct vs_audio_tap *tap)
{
	if (!tap)
		return;
	pthread_mutex_lock(&g_tap_live_mutex);
	if (!tap->live_listed) {
		tap->live_next = g_tap_live_head;
		g_tap_live_head = tap;
		tap->live_listed = true;
	}
	pthread_mutex_unlock(&g_tap_live_mutex);
}

static bool tap_live_contains_locked(const struct vs_audio_tap *tap)
{
	for (const struct vs_audio_tap *cur = g_tap_live_head; cur; cur = cur->live_next) {
		if (cur == tap)
			return true;
	}
	return false;
}

static void tap_live_remove_locked(struct vs_audio_tap *tap)
{
	struct vs_audio_tap **pp = &g_tap_live_head;
	while (*pp) {
		if (*pp == tap) {
			*pp = tap->live_next;
			break;
		}
		pp = &(*pp)->live_next;
	}
	tap->live_next = NULL;
	tap->live_listed = false;
}

static void sync_tap_status_atomics(struct vs_audio_tap *tap)
{
	if (!tap)
		return;
	const bool present = tap->analyzer.has_seen_audio && tap->analyzer.silent_or_starved_sec < VS_SILENCE_HOLD_SEC;
	long silent_sec = (long)floorf(tap->analyzer.silent_or_starved_sec);
	if (silent_sec < 0)
		silent_sec = 0;
	os_atomic_set_long(&tap->status_mode, (long)tap->mode);
	os_atomic_set_bool(&tap->status_has_stepped,
			   tap->analyzer.has_seen_audio || tap->analyzer.silent_or_starved_sec > 0.0f);
	os_atomic_set_bool(&tap->status_audio_present, present);
	os_atomic_set_long(&tap->status_silent_seconds, silent_sec);
}

static void raw_audio_callback(void *param, size_t mix_idx, struct audio_data *frames)
{
	UNUSED_PARAMETER(mix_idx);
	struct vs_audio_tap *tap = (struct vs_audio_tap *)param;
	if (!tap || !frames || frames->frames == 0)
		return;

	vs_analyzer_push_planar(&tap->analyzer, (const float *const *)frames->data, tap->channels, frames->frames,
				false, true, frames->timestamp);
}

static void source_audio_capture_callback(void *param, obs_source_t *source, const struct audio_data *audio_data,
					  bool muted)
{
	UNUSED_PARAMETER(source);
	struct vs_audio_tap *tap = (struct vs_audio_tap *)param;
	if (!tap || !audio_data || audio_data->frames == 0)
		return;

	pthread_mutex_lock(&g_tap_live_mutex);
	if (tap_live_contains_locked(tap)) {
		vs_analyzer_push_planar(&tap->analyzer, (const float *const *)audio_data->data, tap->channels,
					audio_data->frames, muted, os_atomic_load_bool(&tap->react_when_muted),
					audio_data->timestamp);
	}
	pthread_mutex_unlock(&g_tap_live_mutex);
}

static void detach_tap_callbacks(struct vs_audio_tap *tap)
{
	if (!tap)
		return;

	if (tap->raw_cb_active) {
		obs_remove_raw_audio_callback(tap->active_mix_idx, raw_audio_callback, tap);
		tap->raw_cb_active = false;
	}

	if (tap->weak_capture_source) {
		if (tap->source_cb_active) {
			obs_source_t *src = obs_weak_source_get_source(tap->weak_capture_source);
			if (src) {
				obs_source_remove_audio_capture_callback(src, source_audio_capture_callback, tap);
				obs_source_release(src);
			}
			tap->source_cb_active = false;
		}
		obs_weak_source_release(tap->weak_capture_source);
		tap->weak_capture_source = NULL;
	}
}

/* lookup, when not NULL, is a Named Source lookup made for tap->source_name: it replaces obs_get_source_by_name. */
static bool try_attach_tap_callbacks_with(struct vs_audio_tap *tap, obs_source_t *filter_source,
					  const struct vs_audio_tap_named_lookup *lookup)
{
	if (!tap)
		return false;

	if (tap->mode >= VS_TAP_TRACK_1 && tap->mode <= VS_TAP_TRACK_6) {
		const size_t mix_idx = (size_t)(tap->mode - VS_TAP_TRACK_1);
		obs_add_raw_audio_callback(mix_idx, NULL, raw_audio_callback, tap);
		tap->active_mix_idx = mix_idx;
		tap->raw_cb_active = true;
		tap->warned_attachment_failure = false;
		obs_log(LOG_INFO, "Attached audio tap to Track %u (mix_idx=%zu)", (unsigned)(mix_idx + 1u), mix_idx);
		return true;
	}

	if (tap->mode == VS_TAP_PARENT_SOURCE) {
		if (!filter_source)
			return false;
		obs_source_t *parent = obs_filter_get_parent(filter_source);
		if (!parent)
			return false;

		const uint32_t flags = obs_source_get_output_flags(parent);
		if ((flags & OBS_SOURCE_AUDIO) == 0) {
			if (!tap->warned_attachment_failure) {
				obs_log(LOG_WARNING, "Parent source '%s' has no audio output capability",
					obs_source_get_name(parent));
				tap->warned_attachment_failure = true;
			}
			return false;
		}

		tap->weak_capture_source = obs_source_get_weak_source(parent);
		obs_source_add_audio_capture_callback(parent, source_audio_capture_callback, tap);
		tap->source_cb_active = true;
		tap->warned_attachment_failure = false;
		obs_log(LOG_INFO, "Attached audio tap to parent source '%s'", obs_source_get_name(parent));
		return true;
	}

	if (tap->mode == VS_TAP_NAMED_SOURCE) {
		if (tap->source_name[0] == '\0')
			return false;
		obs_source_t *src = !lookup          ? obs_get_source_by_name(tap->source_name)
				    : lookup->source ? obs_source_get_ref(lookup->source)
						     : NULL;
		if (!src) {
			if (!tap->warned_attachment_failure) {
				obs_log(LOG_WARNING,
					"Named audio source '%s' not found; waiting for source to become available",
					tap->source_name);
				tap->warned_attachment_failure = true;
			}
			return false;
		}

		const uint32_t flags = obs_source_get_output_flags(src);
		if ((flags & OBS_SOURCE_AUDIO) == 0) {
			if (!tap->warned_attachment_failure) {
				obs_log(LOG_WARNING, "Named source '%s' has no audio output capability",
					tap->source_name);
				tap->warned_attachment_failure = true;
			}
			obs_source_release(src);
			return false;
		}

		tap->weak_capture_source = obs_source_get_weak_source(src);
		obs_source_add_audio_capture_callback(src, source_audio_capture_callback, tap);
		tap->source_cb_active = true;
		tap->warned_attachment_failure = false;
		obs_log(LOG_INFO, "Attached audio tap to named source '%s'", tap->source_name);
		obs_source_release(src);
		return true;
	}

	return false;
}

static bool try_attach_tap_callbacks(struct vs_audio_tap *tap, obs_source_t *filter_source)
{
	return try_attach_tap_callbacks_with(tap, filter_source, NULL);
}

bool vs_audio_tap_init(struct vs_audio_tap *tap, bool upload_gpu_textures)
{
	if (!tap)
		return false;

	memset(tap, 0, sizeof(*tap));
	tap->mode = VS_TAP_TRACK_1;
	tap->upload_gpu_textures = upload_gpu_textures;
	tap->sample_rate = 48000u;
	tap->channels = 2u;

	audio_t *obs_audio = obs_get_audio();
	if (obs_audio) {
		const uint32_t sr = audio_output_get_sample_rate(obs_audio);
		const size_t ch = audio_output_get_channels(obs_audio);
		if (sr > 0)
			tap->sample_rate = sr;
		if (ch > 0)
			tap->channels = ch;
	}

	struct vs_analyzer_config cfg;
	vs_analyzer_default_config(&cfg);
	cfg.sample_rate = tap->sample_rate;
	if (!vs_analyzer_init(&tap->analyzer, &cfg))
		return false;

	for (uint32_t i = 0; i < VS_FFT_TEX_BINS; i++)
		tap->current_frame.waveform[i] = 0.5f;

	sync_tap_status_atomics(tap);
	tap->analysis_ready = true;
	tap_live_add(tap);
	return true;
}

void vs_audio_tap_destroy(struct vs_audio_tap *tap)
{
	if (!tap)
		return;

	pthread_mutex_lock(&g_tap_live_mutex);
	tap_live_remove_locked(tap);
	pthread_mutex_unlock(&g_tap_live_mutex);

	detach_tap_callbacks(tap);

	if (tap->tex_spectrum || tap->tex_fft) {
		obs_enter_graphics();
		if (tap->tex_spectrum) {
			gs_texture_destroy(tap->tex_spectrum);
			tap->tex_spectrum = NULL;
		}
		if (tap->tex_fft) {
			gs_texture_destroy(tap->tex_fft);
			tap->tex_fft = NULL;
		}
		obs_leave_graphics();
	}

	vs_analyzer_free(&tap->analyzer);
}

void vs_audio_tap_configure(struct vs_audio_tap *tap, obs_source_t *filter_source, enum vs_tap_mode mode,
			    const char *source_name, bool react_when_muted, const struct vs_analyzer_config *ana_cfg)
{
	if (!tap || !tap->analysis_ready)
		return;

	const char *safe_name = source_name ? source_name : "";
	const bool selection_changed = (tap->mode != mode) ||
				       (strncmp(tap->source_name, safe_name, sizeof(tap->source_name) - 1u) != 0);
	/* The same filter object may have moved to another source: a Parent Source tap follows its current parent. */
	const bool parent_moved =
		mode == VS_TAP_PARENT_SOURCE && tap->source_cb_active && filter_source &&
		!obs_weak_source_references_source(tap->weak_capture_source, obs_filter_get_parent(filter_source));
	const bool target_changed = selection_changed || parent_moved ||
				    (!tap->raw_cb_active && !tap->source_cb_active);

	os_atomic_set_bool(&tap->react_when_muted, react_when_muted);
	if (ana_cfg)
		vs_analyzer_update_config(&tap->analyzer, ana_cfg);

	if (selection_changed)
		tap->warned_attachment_failure = false;

	if (target_changed) {
		detach_tap_callbacks(tap);
		tap->mode = mode;
		strncpy(tap->source_name, safe_name, sizeof(tap->source_name) - 1u);
		tap->source_name[sizeof(tap->source_name) - 1u] = '\0';
		tap->retry_accum_sec = 0.0f;
		vs_analyzer_reset(&tap->analyzer);
		sync_tap_status_atomics(tap);
		if (!(tap->defer_named_attach && mode == VS_TAP_NAMED_SOURCE))
			try_attach_tap_callbacks(tap, filter_source);
		else
			tap->retry_accum_sec = 1.0f; /* due now: the next tick's planned lookup attaches it (R-THR-5) */
	}
}

void vs_audio_tap_detach_parent(struct vs_audio_tap *tap)
{
	if (!tap || tap->mode != VS_TAP_PARENT_SOURCE)
		return;
	detach_tap_callbacks(tap);
	tap->retry_accum_sec = 0.0f;
	tap->warned_attachment_failure = false;
	vs_analyzer_reset(&tap->analyzer);
	sync_tap_status_atomics(tap);
}

static void upload_tap_textures(struct vs_audio_tap *tap)
{
	if (!tap || !tap->upload_gpu_textures)
		return;
	if (tap->upload_paused) {
		tap->textures_stale = true;
		return;
	}
	tap->textures_stale = false;

	obs_enter_graphics();
	if (!tap->tex_spectrum) {
		tap->tex_spectrum = gs_texture_create(VS_SPECTRUM_BANDS, 1u, GS_R32F, 1u, NULL, GS_DYNAMIC);
	}
	if (!tap->tex_fft) {
		tap->tex_fft = gs_texture_create(VS_FFT_TEX_BINS, 2u, GS_R32F, 1u, NULL, GS_DYNAMIC);
	}

	if (tap->tex_spectrum) {
		gs_texture_set_image(tap->tex_spectrum, (const uint8_t *)tap->current_frame.spectrum,
				     VS_SPECTRUM_BANDS * sizeof(float), false);
	}
	if (tap->tex_fft) {
		memcpy(&tap->fft_tex_staging[0], tap->current_frame.fft_bins, VS_FFT_TEX_BINS * sizeof(float));
		memcpy(&tap->fft_tex_staging[VS_FFT_TEX_BINS], tap->current_frame.waveform,
		       VS_FFT_TEX_BINS * sizeof(float));
		gs_texture_set_image(tap->tex_fft, (const uint8_t *)tap->fft_tex_staging,
				     VS_FFT_TEX_BINS * sizeof(float), false);
	}
	obs_leave_graphics();
}

void vs_audio_tap_plan_named_lookup(const struct vs_audio_tap *tap, float seconds,
				    struct vs_audio_tap_named_lookup *lookup)
{
	if (!lookup)
		return;
	memset(lookup, 0, sizeof(*lookup));
	if (!tap || tap->mode != VS_TAP_NAMED_SOURCE || tap->source_name[0] == '\0' || tap->raw_cb_active)
		return;
	/* Mirrors the tick: an expired attachment is cleared first and restarts the retry timer. */
	float accum = tap->retry_accum_sec;
	if (tap->source_cb_active) {
		if (!tap->weak_capture_source || !obs_weak_source_expired(tap->weak_capture_source))
			return;
		accum = 0.0f;
	}
	if (accum + seconds < 1.0f)
		return;
	lookup->planned = true;
	snprintf(lookup->name, sizeof(lookup->name), "%s", tap->source_name);
}

void vs_audio_tap_resolve_named_lookup(struct vs_audio_tap_named_lookup *lookup)
{
	if (lookup && lookup->planned && !lookup->source)
		lookup->source = obs_get_source_by_name(lookup->name);
}

void vs_audio_tap_release_named_lookup(struct vs_audio_tap_named_lookup *lookup)
{
	if (!lookup)
		return;
	obs_source_release(lookup->source);
	lookup->source = NULL;
}

static void tap_tick(struct vs_audio_tap *tap, obs_source_t *filter_source, float seconds,
		     const struct vs_audio_tap_named_lookup *lookup)
{
	if (!tap || !tap->analysis_ready)
		return;

	/* A removed source leaves only our weak reference. Clear the old attachment
	 * so a named source recreated with the same name can use the existing retry. */
	if (tap->source_cb_active && tap->weak_capture_source && obs_weak_source_expired(tap->weak_capture_source)) {
		detach_tap_callbacks(tap);
		tap->warned_attachment_failure = false;
		tap->retry_accum_sec = 0.0f;
		vs_analyzer_reset(&tap->analyzer);
		sync_tap_status_atomics(tap);
	}

	/* Retry attachment once per second if a named or parent source was not ready at load time. */
	if (!tap->raw_cb_active && !tap->source_cb_active) {
		tap->retry_accum_sec += seconds;
		const bool lookup_misses = lookup && tap->mode == VS_TAP_NAMED_SOURCE && tap->source_name[0] != '\0' &&
					   (!lookup->planned || strcmp(lookup->name, tap->source_name) != 0);
		if (tap->retry_accum_sec >= 1.0f && !lookup_misses) {
			tap->retry_accum_sec = 0.0f;
			try_attach_tap_callbacks_with(tap, filter_source,
						      lookup && tap->mode == VS_TAP_NAMED_SOURCE ? lookup : NULL);
		}
	}

	/* D-16: the tap holds its Named Source by reference and goes on hearing it after a rename, but the filter's
	 * settings still held the old name, so after the next start the lookup by name failed and the effect was
	 * silent. Once a second the attached source's name is compared with the stored one; a new name is written to
	 * the filter's settings. This takes no libobs list lock (a weak reference and a name read). */
	if (tap->mode == VS_TAP_NAMED_SOURCE && tap->source_cb_active && tap->weak_capture_source) {
		tap->rename_check_accum_sec += seconds;
		if (tap->rename_check_accum_sec >= 1.0f) {
			tap->rename_check_accum_sec = 0.0f;
			obs_source_t *src = obs_weak_source_get_source(tap->weak_capture_source);
			const char *live_name = src ? obs_source_get_name(src) : NULL;
			if (live_name && live_name[0] != '\0' && strcmp(live_name, tap->source_name) != 0) {
				obs_log(LOG_INFO, "Named audio source '%s' is now called '%s'", tap->source_name,
					live_name);
				snprintf(tap->source_name, sizeof(tap->source_name), "%s", live_name);
				obs_data_t *settings = filter_source ? obs_source_get_settings(filter_source) : NULL;
				if (settings) {
					obs_data_set_string(settings, "tap_source_name", tap->source_name);
					obs_data_release(settings);
				}
			}
			obs_source_release(src);
		}
	}

	const uint64_t video_ts = obs_get_video_frame_time();
	if (video_ts != 0 && video_ts == tap->last_video_frame_ts)
		return;
	tap->last_video_frame_ts = video_ts;

	vs_analyzer_step(&tap->analyzer, seconds, &tap->current_frame);
	sync_tap_status_atomics(tap);
	vs_vendor_api_on_tick(video_ts, seconds, &tap->current_frame, tap->mode == VS_TAP_TRACK_1);
	upload_tap_textures(tap);
}

void vs_audio_tap_tick(struct vs_audio_tap *tap, obs_source_t *filter_source, float seconds)
{
	tap_tick(tap, filter_source, seconds, NULL);
}

void vs_audio_tap_upload_if_stale(struct vs_audio_tap *tap)
{
	if (!tap || !tap->analysis_ready || !tap->textures_stale)
		return;
	const bool paused = tap->upload_paused;
	tap->upload_paused = false;
	upload_tap_textures(tap);
	tap->upload_paused = paused;
}

void vs_audio_tap_tick_with_lookup(struct vs_audio_tap *tap, obs_source_t *filter_source, float seconds,
				   const struct vs_audio_tap_named_lookup *lookup)
{
	tap_tick(tap, filter_source, seconds, lookup);
}

void vs_audio_tap_get_defaults(obs_data_t *settings)
{
	if (!settings)
		return;
	obs_data_set_default_int(settings, "tap_mode", (int)VS_TAP_TRACK_1);
	obs_data_set_default_string(settings, "tap_source_name", "");
	obs_data_set_default_bool(settings, "react_when_muted", false);
	obs_data_set_default_double(settings, "sync_offset_ms", 0.0);
	obs_data_set_default_bool(settings, "auto_gain", true);
	obs_data_set_default_double(settings, "gate_db", (double)VS_ENV_DEFAULT_GATE_DB);
	obs_data_set_default_double(settings, "floor_db", (double)VS_ENV_DEFAULT_FLOOR_DB);
	obs_data_set_default_double(settings, "ceiling_db", (double)VS_ENV_DEFAULT_CEILING_DB);
	obs_data_set_default_double(settings, "attack_ms", (double)VS_ENV_DEFAULT_ATTACK_MS);
	obs_data_set_default_double(settings, "release_ms", (double)VS_ENV_DEFAULT_RELEASE_MS);
	obs_data_set_default_double(settings, "kick_sensitivity", 0.5);
	obs_data_set_default_double(settings, "snare_sensitivity", 0.5);
	obs_data_set_default_bool(settings, "show_advanced_analysis", false);
}

void vs_audio_tap_update_from_settings(struct vs_audio_tap *tap, obs_source_t *filter_source, obs_data_t *settings)
{
	if (!tap || !settings)
		return;

	int mode_int = (int)obs_data_get_int(settings, "tap_mode");
	if (mode_int < (int)VS_TAP_TRACK_1 || mode_int > (int)VS_TAP_NAMED_SOURCE)
		mode_int = (int)VS_TAP_TRACK_1;

	const char *source_name = obs_data_get_string(settings, "tap_source_name");
	const bool react_when_muted = obs_data_get_bool(settings, "react_when_muted");

	struct vs_analyzer_config cfg;
	vs_analyzer_default_config(&cfg);
	cfg.sample_rate = tap->sample_rate;
	cfg.sync_offset_ms = (float)obs_data_get_double(settings, "sync_offset_ms");
	cfg.auto_gain = obs_data_get_bool(settings, "auto_gain");
	cfg.gate_db = (float)obs_data_get_double(settings, "gate_db");
	cfg.floor_db = (float)obs_data_get_double(settings, "floor_db");
	cfg.ceiling_db = (float)obs_data_get_double(settings, "ceiling_db");
	cfg.attack_ms = (float)obs_data_get_double(settings, "attack_ms");
	cfg.release_ms = (float)obs_data_get_double(settings, "release_ms");
	cfg.kick_sensitivity = (float)obs_data_get_double(settings, "kick_sensitivity");
	cfg.snare_sensitivity = (float)obs_data_get_double(settings, "snare_sensitivity");

	vs_audio_tap_configure(tap, filter_source, (enum vs_tap_mode)mode_int, source_name, react_when_muted, &cfg);
}

static bool enum_audio_sources_cb(void *data, obs_source_t *source)
{
	obs_property_t *list = (obs_property_t *)data;
	if (!list || !source)
		return true;

	const uint32_t flags = obs_source_get_output_flags(source);
	if ((flags & OBS_SOURCE_AUDIO) != 0) {
		const char *name = obs_source_get_name(source);
		if (name && name[0] != '\0')
			obs_property_list_add_string(list, name, name);
	}
	return true;
}

static const char *evaluate_tap_warning_text(obs_source_t *filter_source, obs_data_t *settings)
{
	if (!settings)
		return NULL;

	const int mode = (int)obs_data_get_int(settings, "tap_mode");
	if (mode == (int)VS_TAP_PARENT_SOURCE) {
		if (!filter_source)
			return NULL;
		obs_source_t *parent = obs_filter_get_parent(filter_source);
		if (parent && (obs_source_get_output_flags(parent) & OBS_SOURCE_AUDIO) == 0)
			return obs_module_text("AudioTap.Warning.ParentNoAudio");
		return NULL;
	}

	if (mode == (int)VS_TAP_NAMED_SOURCE) {
		const char *src_name = obs_data_get_string(settings, "tap_source_name");
		if (!src_name || src_name[0] == '\0')
			return obs_module_text("AudioTap.Warning.NamedEmpty");

		obs_source_t *src = obs_get_source_by_name(src_name);
		if (!src)
			return obs_module_text("AudioTap.Warning.NamedMissing");

		const uint32_t flags = obs_source_get_output_flags(src);
		obs_source_release(src);
		if ((flags & OBS_SOURCE_AUDIO) == 0)
			return obs_module_text("AudioTap.Warning.NamedNoAudio");
	}

	return NULL;
}

static bool refresh_tap_status_cb(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(property);
	obs_source_t *filter_source = (obs_source_t *)data;
	if (filter_source)
		obs_source_update_properties(filter_source);
	return false;
}

static bool apply_tap_properties_state(obs_source_t *filter_source, const struct vs_audio_tap *tap,
				       obs_properties_t *props, obs_data_t *settings)
{
	if (!props || !settings)
		return false;

	const int mode = (int)obs_data_get_int(settings, "tap_mode");
	const bool is_named = (mode == (int)VS_TAP_NAMED_SOURCE);
	const bool is_source = (mode == (int)VS_TAP_NAMED_SOURCE || mode == (int)VS_TAP_PARENT_SOURCE);
	const bool auto_gain = obs_data_get_bool(settings, "auto_gain");
	const bool advanced = obs_data_get_bool(settings, "show_advanced_analysis");
	const char *warn_text = evaluate_tap_warning_text(filter_source, settings);

	static const char *const k_track_keys[] = {
		"AudioTap.Mode.Track1", "AudioTap.Mode.Track2", "AudioTap.Mode.Track3",
		"AudioTap.Mode.Track4", "AudioTap.Mode.Track5", "AudioTap.Mode.Track6",
	};

	const char *target_label = obs_module_text("AudioTap.Mode.Track1");
	if (mode >= (int)VS_TAP_TRACK_1 && mode <= (int)VS_TAP_TRACK_6) {
		target_label = obs_module_text(k_track_keys[mode - (int)VS_TAP_TRACK_1]);
	} else if (mode == (int)VS_TAP_PARENT_SOURCE) {
		obs_source_t *parent = filter_source ? obs_filter_get_parent(filter_source) : NULL;
		const char *parent_name = parent ? obs_source_get_name(parent) : NULL;
		target_label = (parent_name && parent_name[0] != '\0') ? parent_name
								       : obs_module_text("AudioTap.Mode.ParentSource");
	} else if (mode == (int)VS_TAP_NAMED_SOURCE) {
		const char *src_name = obs_data_get_string(settings, "tap_source_name");
		target_label = (src_name && src_name[0] != '\0') ? src_name
								 : obs_module_text("AudioTap.Mode.NamedSource");
	}

	char status_buf[768] = "";
	bool is_warning = (warn_text != NULL);
	if (!warn_text && tap && os_atomic_load_bool(&tap->status_has_stepped) &&
	    (int)os_atomic_load_long(&tap->status_mode) == mode) {
		const bool hearing = os_atomic_load_bool(&tap->status_audio_present);
		if (hearing) {
			snprintf(status_buf, sizeof(status_buf),
				 vs_text_format("AudioTap.Status.Hearing", "Hearing audio on %s."), target_label);
		} else {
			const int silent_sec = (int)os_atomic_load_long(&tap->status_silent_seconds);
			snprintf(status_buf, sizeof(status_buf),
				 vs_text_format("AudioTap.Status.SilentFor", "No audio on %s for %d s."), target_label,
				 silent_sec);
			is_warning = true;
		}
	} else if (!warn_text && mode >= (int)VS_TAP_TRACK_1 && mode <= (int)VS_TAP_TRACK_6) {
		/* Before the first video tick, or when inspecting without a live tap instance, describe the track. */
		snprintf(
			status_buf, sizeof(status_buf),
			vs_text_format(
				"AudioTap.Status.ListensTo",
				"Listens to %s. If nothing moves, play some sound. Then check that the sound goes to this track (Audio Mixer, Advanced Audio Properties, Tracks). You can choose another Audio Input below."),
			target_label);
	}
	const char *status_text = warn_text ? warn_text : status_buf;

	obs_property_t *p_src = obs_properties_get(props, "tap_source_name");
	obs_property_t *p_warn = obs_properties_get(props, S_TAP_STATUS_WARNING);
	obs_property_t *p_refresh = obs_properties_get(props, S_TAP_REFRESH_STATUS);
	obs_property_t *p_mute = obs_properties_get(props, "react_when_muted");
	obs_property_t *p_floor = obs_properties_get(props, "floor_db");
	obs_property_t *p_ceil = obs_properties_get(props, "ceiling_db");

	if (p_src)
		obs_property_set_visible(p_src, is_named);
	if (p_warn) {
		obs_data_set_string(settings, S_TAP_STATUS_WARNING, status_text);
		obs_property_text_set_info_type(p_warn, is_warning ? OBS_TEXT_INFO_WARNING : OBS_TEXT_INFO_NORMAL);
		obs_property_set_visible(p_warn, status_text[0] != '\0');
	}
	if (p_refresh)
		obs_property_set_visible(p_refresh, filter_source != NULL);
	if (p_mute)
		obs_property_set_visible(p_mute, is_source);
	if (p_floor)
		obs_property_set_visible(p_floor, advanced && !auto_gain);
	if (p_ceil)
		obs_property_set_visible(p_ceil, advanced && !auto_gain);

	/* Envelope and onset tuning stay hidden until requested; defaults suit most sources. */
	static const char *const k_advanced_keys[] = {
		"gate_db", "attack_ms", "release_ms", "kick_sensitivity", "snare_sensitivity",
	};
	for (size_t i = 0; i < sizeof(k_advanced_keys) / sizeof(k_advanced_keys[0]); i++) {
		obs_property_t *p = obs_properties_get(props, k_advanced_keys[i]);
		if (p)
			obs_property_set_visible(p, advanced);
	}

	return true;
}

static bool tap_mode_modified_cb(void *priv, obs_properties_t *props, obs_property_t *property, obs_data_t *settings)
{
	UNUSED_PARAMETER(property);
	return apply_tap_properties_state((obs_source_t *)priv, NULL, props, settings);
}

static bool tap_mode_modified_with_tap_cb(void *priv, obs_properties_t *props, obs_property_t *property,
					  obs_data_t *settings)
{
	UNUSED_PARAMETER(property);
	const struct vs_audio_tap *tap = (const struct vs_audio_tap *)priv;
	return apply_tap_properties_state(tap ? tap->ui_filter_source : NULL, tap, props, settings);
}

void vs_audio_tap_add_status_property_for_source(obs_properties_t *props, obs_source_t *filter_source)
{
	if (!props || obs_properties_get(props, S_TAP_STATUS_WARNING))
		return;
	obs_property_t *p_warn =
		obs_properties_add_text(props, S_TAP_STATUS_WARNING, obs_module_text("AudioTap.Status"), OBS_TEXT_INFO);
	obs_property_text_set_info_type(p_warn, OBS_TEXT_INFO_WARNING);
	obs_property_set_visible(p_warn, false);

	if (filter_source) {
		obs_properties_add_button2(props, S_TAP_REFRESH_STATUS, obs_module_text("AudioTap.RefreshStatus"),
					   refresh_tap_status_cb, filter_source);
	}
}

void vs_audio_tap_add_properties_with_tap(obs_properties_t *props, obs_source_t *filter_source,
					  struct vs_audio_tap *tap)
{
	if (!props)
		return;

	if (tap)
		tap->ui_filter_source = filter_source;

	obs_property_modified2_t mod_cb = tap ? tap_mode_modified_with_tap_cb : tap_mode_modified_cb;
	void *mod_priv = tap ? (void *)tap : (void *)filter_source;

	obs_properties_t *grp = obs_properties_create();

	obs_property_t *mode_list = obs_properties_add_list(grp, "tap_mode", obs_module_text("AudioTap.Mode"),
							    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.Track1"), (int)VS_TAP_TRACK_1);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.Track2"), (int)VS_TAP_TRACK_2);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.Track3"), (int)VS_TAP_TRACK_3);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.Track4"), (int)VS_TAP_TRACK_4);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.Track5"), (int)VS_TAP_TRACK_5);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.Track6"), (int)VS_TAP_TRACK_6);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.ParentSource"), (int)VS_TAP_PARENT_SOURCE);
	obs_property_list_add_int(mode_list, obs_module_text("AudioTap.Mode.NamedSource"), (int)VS_TAP_NAMED_SOURCE);
	obs_property_set_modified_callback2(mode_list, mod_cb, mod_priv);

	obs_property_t *src_list = obs_properties_add_list(grp, "tap_source_name", obs_module_text("AudioTap.Source"),
							   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(src_list, obs_module_text("AudioTap.Source.None"), "");
	obs_enum_sources(enum_audio_sources_cb, src_list);
	obs_property_set_modified_callback2(src_list, mod_cb, mod_priv);

	/* Filters that hoist the status row to the top of their panel add it before this group. */
	if (!obs_properties_get(props, S_TAP_STATUS_WARNING)) {
		obs_property_t *p_warn = obs_properties_add_text(grp, S_TAP_STATUS_WARNING,
								 obs_module_text("AudioTap.Status"), OBS_TEXT_INFO);
		obs_property_text_set_info_type(p_warn, OBS_TEXT_INFO_WARNING);
		obs_property_set_visible(p_warn, false);
		if (filter_source) {
			obs_properties_add_button2(grp, S_TAP_REFRESH_STATUS, obs_module_text("AudioTap.RefreshStatus"),
						   refresh_tap_status_cb, filter_source);
		}
	}

	obs_property_t *p_mute =
		obs_properties_add_bool(grp, "react_when_muted", obs_module_text("AudioTap.ReactWhenMuted"));
	obs_property_set_long_description(p_mute, obs_module_text("AudioTap.ReactWhenMuted.Tooltip"));

	obs_property_t *p_sync = obs_properties_add_float_slider(
		grp, "sync_offset_ms", obs_module_text("AudioTap.SyncOffsetMs"), -200.0, 500.0, 1.0);
	obs_property_float_set_suffix(p_sync, " ms");
	obs_property_set_long_description(p_sync, obs_module_text("AudioTap.SyncOffsetMs.Tooltip"));

	obs_property_t *p_ag = obs_properties_add_bool(grp, "auto_gain", obs_module_text("AudioTap.AutoGain"));
	obs_property_set_long_description(p_ag, obs_module_text("AudioTap.AutoGain.Tooltip"));
	obs_property_set_modified_callback2(p_ag, mod_cb, mod_priv);

	obs_property_t *p_adv =
		obs_properties_add_bool(grp, "show_advanced_analysis", obs_module_text("AudioTap.AdvancedAnalysis"));
	obs_property_set_long_description(p_adv, obs_module_text("AudioTap.AdvancedAnalysis.Tooltip"));
	obs_property_set_modified_callback2(p_adv, mod_cb, mod_priv);

	obs_property_t *p_gate =
		obs_properties_add_float_slider(grp, "gate_db", obs_module_text("AudioTap.GateDb"), -80.0, -20.0, 1.0);
	obs_property_float_set_suffix(p_gate, " dBFS");

	obs_property_t *p_floor = obs_properties_add_float_slider(grp, "floor_db", obs_module_text("AudioTap.FloorDb"),
								  -80.0, -12.0, 1.0);
	obs_property_float_set_suffix(p_floor, " dBFS");

	obs_property_t *p_ceil = obs_properties_add_float_slider(
		grp, "ceiling_db", obs_module_text("AudioTap.CeilingDb"), -36.0, 0.0, 1.0);
	obs_property_float_set_suffix(p_ceil, " dBFS");

	obs_property_t *p_att = obs_properties_add_float_slider(grp, "attack_ms", obs_module_text("AudioTap.AttackMs"),
								0.0, 500.0, 1.0);
	obs_property_float_set_suffix(p_att, " ms");

	obs_property_t *p_rel = obs_properties_add_float_slider(
		grp, "release_ms", obs_module_text("AudioTap.ReleaseMs"), 0.0, 2000.0, 5.0);
	obs_property_float_set_suffix(p_rel, " ms");

	obs_property_t *p_kick = obs_properties_add_float_slider(
		grp, "kick_sensitivity", obs_module_text("AudioTap.KickSensitivity"), 0.0, 1.0, 0.01);
	obs_property_set_long_description(p_kick, obs_module_text("AudioTap.KickSensitivity.Tooltip"));
	obs_property_t *p_snare = obs_properties_add_float_slider(
		grp, "snare_sensitivity", obs_module_text("AudioTap.SnareSensitivity"), 0.0, 1.0, 0.01);
	obs_property_set_long_description(p_snare, obs_module_text("AudioTap.SnareSensitivity.Tooltip"));

	obs_properties_add_group(props, "audio_tap_group", obs_module_text("AudioTap.Group"), OBS_GROUP_NORMAL, grp);

	if (filter_source) {
		obs_data_t *settings = obs_source_get_settings(filter_source);
		if (settings) {
			apply_tap_properties_state(filter_source, tap, props, settings);
			obs_data_release(settings);
		}
	}
}
