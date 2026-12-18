/*
 * Visual Sidechain - OBS 33 FFT-Reactive GPU Shader Filter
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Clean-room OBS 33 shader filter host supporting `.shader` uniform annotation
 * conventions compatible with obs-shaderfilter (GPL-2.0-only, Copyright
 * 2016-2017 nleseul, 2017-2022 Charles Fettinger, 2022-2026 Exeldro).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "shader-filter.h"

#include "audio-tap.h"
#include "property-status.h"
#include "core/fader-bridge.h"
#include "core/shader-parse.h"
#include "text.h"

#include <graphics/graphics.h>
#include <graphics/image-file.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <obs-module.h>
#include <util/darray.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S_PRESET_SHADER "preset_shader"
#define S_SHADER_FILE_PATH "shader_file_path"
#define S_OVERRIDE_EFFECT "override_entire_effect"
#define S_SHADER_TEXT "shader_text"
#define S_RELOAD_SHADER "reload_shader"
#define S_COMPILE_STATUS "compile_status"
#define S_CUSTOM_LOW_HZ "custom_low_hz"
#define S_CUSTOM_HIGH_HZ "custom_high_hz"
#define S_CUSTOM_MODE "custom_mode"
#define S_MIX_FADER_SLOT "mix_fader_slot"
#define S_REACTIVITY_FADER_SLOT "reactivity_fader_slot"
#define S_MIX_FADER_STATUS "vs_mix_fader_status"
#define S_REACTIVITY_FADER_STATUS "vs_reactivity_fader_status"
#define S_EFFECT_MIX "vs_effect_mix_pct"
#define S_AUDIO_REACTIVITY "vs_audio_reactivity_pct"
#define S_FADER_NOT_LOADED "vs_shader_fader_not_loaded"
#define S_PANIC_HINT "vs_panic_hint"
/* "More settings": the window opens on the few controls most people need (the effect, Effect Mix, Audio Reactivity, the
 * effect's own parameters, Audio Input); the Custom Band controls and the Fader Control group wait behind this. */
#define S_SHOW_MORE "vs_show_more"
#define S_FADER_GROUP "vs_shader_fader_group"
#define S_FLASH_LIMIT_STATUS "vs_flash_limit_status"
#define S_CUSTOM_FLASH_NOTICE "vs_custom_shader_flash_notice"
/* The last compiled shader's image inputs, saved with the filter so that Missing Files can name their files while the
 * shader itself is missing too (an array of {"name": ...}) */
#define S_IMAGE_INPUTS "vs_image_inputs"

#define PRESET_CUSTOM_FILE "__custom_file__"
#define PRESET_CUSTOM_TEXT "__custom_text__"
/* the flash limiter's rate parameter, as the strobe shader names it */
#define FLASH_RATE_PARAM "max_flash_rate_hz"

struct vs_shader_param_fader_cfg {
	char target_param[64];
	int fader_slot;
	double min_val;
	double max_val;
};

struct vs_user_uniform_binding {
	gs_eparam_t *eparam;
	enum vs_shader_param_type type;
	float f_val;
	int i_val;
	bool b_val;
	struct vec4 c_val;
	gs_image_file_ex_t image_file;
	char image_path[512];
	bool image_loaded;
};

/* Shader time starts over after this many seconds (9.1 hours; a power of two, so whole seconds stay exact). A float
 * resolves 2 ms there: 8 steps per frame at 60 fps. The one phase jump at the wrap is the price of a clock that
 * runs at the right speed for as long as OBS is up. */
#define VS_SHADER_TIME_WRAP_SEC 32768.0

struct vs_shader_filter {
	obs_source_t *context;
	struct vs_audio_tap tap;
	/* Graphics thread only. Whether this filter is being drawn (D-05, D-11). */
	struct vs_render_watch render_watch;
	bool on_screen;         /* the last tick's answer */
	bool custom_band_stale; /* the tick skipped the custom band: the first draw reads it */

	/* Requests from other threads to the graphics thread, the only one that compiles or touches the tap */
	volatile bool reload_requested;      /* Reload & Recompile: the next update compiles */
	volatile bool tap_refresh_requested; /* filter_add: the next tick reconfigures the tap */
	volatile bool tap_detach_requested;  /* filter_remove: the next tick lets go of the old parent */

	char preset_shader[128];
	char shader_file_path[512];
	char *shader_text;
	bool override_entire_effect;
	char last_compiled_signature[1024];
	bool in_create;
	bool rebuilding_props;

	float custom_low_hz;
	float custom_high_hz;
	enum vs_hz_band_mode custom_mode;
	float current_custom_band;

	gs_effect_t *effect;
	bool uses_feedback;
	char compile_error[1024];

	struct vs_shader_parse_result parsed;
	struct vs_user_uniform_binding user_bindings[VS_SHADER_MAX_UNIFORMS];
	bool panic_passthrough;
	struct vs_panic_param_slot panic_slots[VS_SHADER_MAX_UNIFORMS];
	/* What shader_filter_save writes: the float parameters Panic zeroed, with their pre-panic values. Published under
	 * save_mutex by the code that changes panic_slots (inside the graphics lock); save reads it under save_mutex
	 * alone. save_mutex is innermost: nothing else is locked while it is held (D-01). */
	pthread_mutex_t save_mutex;
	struct vs_panic_param_slot save_slots[VS_SHADER_MAX_UNIFORMS];
	size_t save_slot_count;
	/* The compiled shader's image inputs (texture uniforms), published with save_slots under save_mutex, so OBS's
	 * Missing Files dialog reads them without the graphics lock: it asks with the parent's filter mutex held, and
	 * the graphics thread takes that mutex inside the graphics lock (D-01). */
	char texture_names[VS_SHADER_MAX_UNIFORMS][64];
	size_t texture_name_count;
	/* texture_names come from a shader that was read and parsed (else S_IMAGE_INPUTS in the settings stands in) */
	bool texture_names_known;
	/* The image inputs' setting names handed to OBS's Missing Files dialog, which may call back long after the shader
	 * changed: copies that live as long as the filter. Under save_mutex (UI thread in practice). */
	DARRAY(char *) missing_keys;

	/* Built-in effect parameter handles */
	gs_eparam_t *p_image;
	gs_eparam_t *p_previous_image;
	gs_eparam_t *p_previous_output;
	gs_eparam_t *p_uv_offset;
	gs_eparam_t *p_uv_scale;
	gs_eparam_t *p_uv_pixel_interval;
	gs_eparam_t *p_uv_size;
	gs_eparam_t *p_elapsed_time;
	gs_eparam_t *p_loops;
	gs_eparam_t *p_loop_second;
	gs_eparam_t *p_rand_f;
	gs_eparam_t *p_rand_instance_f;
	gs_eparam_t *p_rand_activation_f;

	/* Visual Sidechain audio uniform handles (R-SHD-1, R-SHD-2) */
	gs_eparam_t *p_audio_level;
	gs_eparam_t *p_audio_sub_bass;
	gs_eparam_t *p_audio_bass;
	gs_eparam_t *p_audio_mid;
	gs_eparam_t *p_audio_high;
	gs_eparam_t *p_audio_kick;
	gs_eparam_t *p_audio_snare;
	gs_eparam_t *p_audio_beat;
	gs_eparam_t *p_audio_spectral_centroid;
	gs_eparam_t *p_audio_spectral_flux;
	gs_eparam_t *p_audio_kick_safe;
	gs_eparam_t *p_audio_snare_safe;
	gs_eparam_t *p_audio_spectral_flux_safe;
	gs_eparam_t *p_audio_flux_safe;
	gs_eparam_t *p_audio_custom_band;
	gs_eparam_t *p_audio_peak;
	gs_eparam_t *p_audio_magnitude;
	gs_eparam_t *p_audio_spectrum;
	gs_eparam_t *p_audio_fft;

	/* Fader slot uniform handles & live Fadester control bindings (R-MOD-7) */
	gs_eparam_t *p_fader[VS_FADER_SLOT_COUNT];
	gs_eparam_t *p_vs_effect_mix;
	gs_eparam_t *p_vs_reactivity_scale;
	float effect_mix;       /* 0..1 slider; a bound Fadester slot scales it */
	float audio_reactivity; /* 0..1 slider; a bound Fadester slot scales it */
	int mix_fader_slot;
	int reactivity_fader_slot;
	struct vs_shader_param_fader_cfg param_faders[VS_SHADER_PARAM_FADER_SLOTS];

	/* Photosensitivity flash limiter (R-SHD-3 (8), P0-1): per-channel clients share the process-wide <= 3 Hz clock */
	struct vs_flash_limiter flash_limiter;
	struct vs_flash_limiter kick_safe_limiter;
	struct vs_flash_limiter snare_safe_limiter;
	struct vs_flash_limiter flux_safe_limiter;
	float flash_envelope;
	float kick_safe_envelope;
	float snare_safe_envelope;
	float flux_safe_envelope;
	bool uses_flash_envelope;
	bool uses_kick_safe;
	bool uses_snare_safe;
	bool uses_flux_safe;
	gs_eparam_t *p_vs_flash_envelope;
	int flash_threshold_param; /* index of the FLOAT parameter onset_threshold, or -1 */
	int flash_rate_param;      /* index of the FLOAT parameter max_flash_rate_hz, or -1 */

	/* Ping-pong render targets for feedback shaders (R-UP-5, fft-feedback-trails.shader) */
	gs_texrender_t *input_texrender[2];
	gs_texrender_t *output_texrender[2];
	int ping_pong_idx;
	bool feedback_seeded;
	uint64_t feedback_frame_time; /* video frame of the last feedback pass (D-06) */
	uint32_t feedback_width;
	uint32_t feedback_height;
	enum gs_color_space feedback_space;

	/* Seconds since the filter was made, kept in a double and wrapped (D-13). As a float that only grows, the 1/60 s
	 * added per frame is rounded to the float's step: after 18 hours the clock ran 6 % slow, and after six days it
	 * stopped. The shaders get a float below VS_SHADER_TIME_WRAP_SEC, where a frame is always many steps. */
	double elapsed_time;
	float rand_f;
	float rand_instance_f;
	float rand_activation_f;
};

static float next_unit_rand(void)
{
	return (float)rand() / (float)RAND_MAX;
}

static uint64_t fnv1a_64(const char *s, size_t *out_len)
{
	uint64_t hash = 14695981039346656037ULL;
	size_t len = 0u;
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
			hash ^= (uint64_t)(*p);
			hash *= 1099511628211ULL;
			len++;
		}
	}
	if (out_len)
		*out_len = len;
	return hash;
}

static uint32_t vec4_to_abgr_u32(const double rgba[4])
{
	const uint32_t r = (uint32_t)(fmin(fmax(rgba[0], 0.0), 1.0) * 255.0 + 0.5);
	const uint32_t g = (uint32_t)(fmin(fmax(rgba[1], 0.0), 1.0) * 255.0 + 0.5);
	const uint32_t b = (uint32_t)(fmin(fmax(rgba[2], 0.0), 1.0) * 255.0 + 0.5);
	const uint32_t a = (uint32_t)(fmin(fmax(rgba[3], 0.0), 1.0) * 255.0 + 0.5);
	return (a << 24) | (b << 16) | (g << 8) | r;
}

/* Caller must hold obs_enter_graphics(). */
static void destroy_feedback_targets_locked(struct vs_shader_filter *sf)
{
	for (int i = 0; i < 2; i++) {
		gs_texrender_destroy(sf->input_texrender[i]);
		gs_texrender_destroy(sf->output_texrender[i]);
		sf->input_texrender[i] = NULL;
		sf->output_texrender[i] = NULL;
	}
	sf->feedback_seeded = false;
	sf->ping_pong_idx = 0;
	sf->feedback_width = 0;
	sf->feedback_height = 0;
}

/* Caller must hold obs_enter_graphics(). Copies the float parameters Panic saved into save_slots for
 * shader_filter_save, which must not take the graphics lock. */
static void publish_save_slots_locked(struct vs_shader_filter *sf)
{
	pthread_mutex_lock(&sf->save_mutex);
	size_t n = 0;
	for (size_t i = 0; i < sf->parsed.param_count && i < VS_SHADER_MAX_UNIFORMS; i++) {
		if (sf->panic_slots[i].saved_valid && sf->parsed.params[i].type == VS_SHADER_PARAM_FLOAT) {
			sf->save_slots[n] = sf->panic_slots[i];
			snprintf(sf->save_slots[n].name, sizeof(sf->save_slots[n].name), "%s",
				 sf->parsed.params[i].name);
			n++;
		}
	}
	sf->save_slot_count = n;
	/* the image inputs' names, for OBS's Missing Files dialog, which must not take the graphics lock either */
	size_t t = 0;
	for (size_t i = 0; i < sf->parsed.param_count && i < VS_SHADER_MAX_UNIFORMS; i++) {
		if (sf->parsed.params[i].type == VS_SHADER_PARAM_TEXTURE)
			snprintf(sf->texture_names[t++], sizeof(sf->texture_names[0]), "%s", sf->parsed.params[i].name);
	}
	sf->texture_name_count = t;
	pthread_mutex_unlock(&sf->save_mutex);
}

/* Caller must hold obs_enter_graphics(). */
static void destroy_shader_effect_locked(struct vs_shader_filter *sf)
{
	destroy_feedback_targets_locked(sf);
	for (size_t i = 0; i < VS_SHADER_MAX_UNIFORMS; i++) {
		if (sf->user_bindings[i].image_loaded) {
			gs_image_file_ex_free(&sf->user_bindings[i].image_file);
			sf->user_bindings[i].image_loaded = false;
			sf->user_bindings[i].image_path[0] = '\0';
		}
	}
	if (sf->effect) {
		gs_effect_destroy(sf->effect);
		sf->effect = NULL;
	}
	vs_shader_parse_result_free(&sf->parsed);
	memset(sf->user_bindings, 0, sizeof(sf->user_bindings));
	memset(sf->panic_slots, 0, sizeof(sf->panic_slots));
	pthread_mutex_lock(&sf->save_mutex);
	sf->save_slot_count = 0;
	sf->texture_name_count = 0;
	sf->texture_names_known = false;
	pthread_mutex_unlock(&sf->save_mutex);
	/* The effect is really freed now (it is not cached, D-03): no handle into it may survive. */
	sf->p_image = NULL;
	sf->p_previous_image = NULL;
	sf->p_previous_output = NULL;
	sf->p_uv_offset = NULL;
	sf->p_uv_scale = NULL;
	sf->p_uv_pixel_interval = NULL;
	sf->p_uv_size = NULL;
	sf->p_elapsed_time = NULL;
	sf->p_loops = NULL;
	sf->p_loop_second = NULL;
	sf->p_rand_f = NULL;
	sf->p_rand_instance_f = NULL;
	sf->p_rand_activation_f = NULL;
	sf->p_audio_level = NULL;
	sf->p_audio_sub_bass = NULL;
	sf->p_audio_bass = NULL;
	sf->p_audio_mid = NULL;
	sf->p_audio_high = NULL;
	sf->p_audio_kick = NULL;
	sf->p_audio_snare = NULL;
	sf->p_audio_beat = NULL;
	sf->p_audio_spectral_centroid = NULL;
	sf->p_audio_spectral_flux = NULL;
	sf->p_audio_peak = NULL;
	sf->p_audio_magnitude = NULL;
	sf->p_audio_spectrum = NULL;
	sf->p_audio_fft = NULL;
	for (int i = 0; i < VS_FADER_SLOT_COUNT; i++)
		sf->p_fader[i] = NULL;
	sf->p_audio_custom_band = NULL;
	sf->p_audio_kick_safe = NULL;
	sf->p_audio_snare_safe = NULL;
	sf->p_audio_spectral_flux_safe = NULL;
	sf->p_audio_flux_safe = NULL;
	sf->p_vs_effect_mix = NULL;
	sf->p_vs_reactivity_scale = NULL;
	sf->p_vs_flash_envelope = NULL;
	sf->flash_threshold_param = -1;
	sf->flash_rate_param = -1;
	sf->flash_envelope = 0.0f;
	sf->kick_safe_envelope = 0.0f;
	sf->snare_safe_envelope = 0.0f;
	sf->flux_safe_envelope = 0.0f;
	sf->uses_flash_envelope = false;
	sf->uses_kick_safe = false;
	sf->uses_snare_safe = false;
	sf->uses_flux_safe = false;
	/* The flash limiter survives recompiles: resetting it here would let a Reload or an inline edit start a flash
	 * before the photosensitivity cap allows (R-SHD-3 (8)). create starts it at zero. */
}

/* Caller must hold obs_enter_graphics(). Copies the panic slots into `out` (VS_SHADER_MAX_UNIFORMS entries) before
 * a compile resets them, keeping `saved_valid` only on float parameters: the only ones Panic, Restore and the settings
 * writer write. Returns how many slots were copied. */
static size_t keep_saved_float_slots_locked(const struct vs_shader_filter *sf, struct vs_panic_param_slot *out)
{
	const size_t count = sf->parsed.param_count;
	for (size_t i = 0; i < count; i++) {
		out[i] = sf->panic_slots[i];
		if (sf->parsed.params[i].type != VS_SHADER_PARAM_FLOAT)
			out[i].saved_valid = false;
	}
	return count;
}

static void destroy_shader_effect(struct vs_shader_filter *sf)
{
	obs_enter_graphics();
	destroy_shader_effect_locked(sf);
	obs_leave_graphics();
}

static bool is_ident_char(char c)
{
	return isalnum((unsigned char)c) || c == '_';
}

/* True when `ident` appears in HLSL code outside comments and string literals, so only shaders that read a limited
 * transient uniform draw from the shared process-wide flash clock. */
static bool shader_code_uses_ident(const char *src, const char *ident)
{
	if (!src || !ident || ident[0] == '\0')
		return false;
	const size_t ident_len = strlen(ident);
	for (size_t i = 0; src[i] != '\0';) {
		if (src[i] == '/' && src[i + 1] == '/') {
			while (src[i] != '\0' && src[i] != '\n')
				i++;
			continue;
		}
		if (src[i] == '/' && src[i + 1] == '*') {
			const char *end = strstr(src + i + 2, "*/");
			if (!end)
				return false;
			i = (size_t)(end - src) + 2u;
			continue;
		}
		if (src[i] == '"') {
			i++;
			while (src[i] != '\0' && src[i] != '"') {
				if (src[i] == '\\' && src[i + 1] != '\0')
					i += 2u;
				else
					i++;
			}
			if (src[i] == '"')
				i++;
			continue;
		}
		if (strncmp(src + i, ident, ident_len) == 0 && (i == 0 || !is_ident_char(src[i - 1])) &&
		    !is_ident_char(src[i + ident_len])) {
			return true;
		}
		i++;
	}
	return false;
}

static char *read_text_file_utf8(const char *path)
{
	if (!path || path[0] == '\0')
		return NULL;
	return os_quick_read_utf8_file(path);
}

/* The #include loader: OBS's UTF-8 path reader, as for the main file (plain fopen takes the ANSI code page on
 * Windows, so a folder with a non-ASCII name failed) and its byte-order mark dropped the same way (G-05).
 * shader-parse frees the text with free(), so it is copied out of OBS's allocation. */
static char *load_include_utf8(const char *path, void *user_data)
{
	UNUSED_PARAMETER(user_data);
	char *text = read_text_file_utf8(path);
	if (!text)
		return NULL;
	const size_t len = strlen(text);
	char *out = (char *)malloc(len + 1u);
	if (out)
		memcpy(out, text, len + 1u);
	bfree(text);
	return out;
}

static void resolve_shader_path_and_base_dir(const struct vs_shader_filter *sf, char *out_file_path, size_t file_cap,
					     char *out_base_dir, size_t dir_cap)
{
	out_file_path[0] = '\0';
	out_base_dir[0] = '\0';

	if (strcmp(sf->preset_shader, PRESET_CUSTOM_FILE) == 0) {
		snprintf(out_file_path, file_cap, "%s", sf->shader_file_path);
	} else if (strcmp(sf->preset_shader, PRESET_CUSTOM_TEXT) != 0) {
		char rel[256];
		snprintf(rel, sizeof(rel), "shaders/%s", sf->preset_shader);
		char *mod_file = obs_module_file(rel);
		if (mod_file) {
			snprintf(out_file_path, file_cap, "%s", mod_file);
			bfree(mod_file);
		}
	}

	if (out_file_path[0] != '\0') {
		snprintf(out_base_dir, dir_cap, "%s", out_file_path);
		char *slash1 = strrchr(out_base_dir, '/');
		char *slash2 = strrchr(out_base_dir, '\\');
		char *slash = slash1;
		if (!slash || (slash2 && slash2 > slash))
			slash = slash2;
		if (slash)
			*slash = '\0';
		else
			out_base_dir[0] = '\0';
	} else {
		char *mod_dir = obs_module_file("shaders");
		if (mod_dir) {
			snprintf(out_base_dir, dir_cap, "%s", mod_dir);
			bfree(mod_dir);
		}
	}
}

/* Caller must hold obs_enter_graphics(). */
static void update_user_uniform_values_locked(struct vs_shader_filter *sf, obs_data_t *settings)
{
	if (!settings)
		return;

	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		const struct vs_shader_param_info *info = &sf->parsed.params[i];
		struct vs_user_uniform_binding *b = &sf->user_bindings[i];

		if (info->type == VS_SHADER_PARAM_FLOAT) {
			if (info->has_default)
				obs_data_set_default_double(settings, info->name, info->default_val[0]);
			b->f_val = (float)obs_data_get_double(settings, info->name);
		} else if (info->type == VS_SHADER_PARAM_INT) {
			if (info->has_default)
				obs_data_set_default_int(settings, info->name,
							 (long long)llround(info->default_val[0]));
			b->i_val = (int)obs_data_get_int(settings, info->name);
		} else if (info->type == VS_SHADER_PARAM_BOOL) {
			if (info->has_default)
				obs_data_set_default_bool(settings, info->name, info->default_val[0] != 0.0);
			b->b_val = obs_data_get_bool(settings, info->name);
		} else if (info->type == VS_SHADER_PARAM_COLOR) {
			if (info->has_default)
				obs_data_set_default_int(settings, info->name,
							 (long long)vec4_to_abgr_u32(info->default_val));
			const uint32_t abgr = (uint32_t)obs_data_get_int(settings, info->name);
			vec4_from_rgba(&b->c_val, abgr);
		} else if (info->type == VS_SHADER_PARAM_TEXTURE) {
			const char *path = obs_data_get_string(settings, info->name);
			if (!path)
				path = "";
			/* the same path is read again when its image failed to load and the file is there now (put back,
			 * or found by OBS's Missing Files dialog at the path already saved) */
			const bool retry = path[0] != '\0' && strcmp(b->image_path, path) == 0 && b->image_loaded &&
					   !b->image_file.loaded && os_file_exists(path);
			if (retry || strcmp(b->image_path, path) != 0) {
				if (b->image_loaded) {
					gs_image_file_ex_free(&b->image_file);
					b->image_loaded = false;
				}
				snprintf(b->image_path, sizeof(b->image_path), "%s", path);
				if (path[0] != '\0') {
					gs_image_file_ex_init(&b->image_file, path, GS_IMAGE_ALPHA_PREMULTIPLY);
					gs_image_file_ex_init_texture(&b->image_file);
					b->image_loaded = true;
				}
			}
		}
	}
}

/* Caller holds the graphics lock. The old percent keys can also be ordinary shader uniforms.
 * Resolve their ownership only after successful compilation, and initialize the new keys once so switching away
 * from a shader that owns a legacy name cannot later reinterpret its uniform as a host control. */
static void sync_static_controls_from_settings_locked(struct vs_shader_filter *sf, obs_data_t *settings)
{
	if (!sf || !settings)
		return;
	const char *const current_keys[] = {S_EFFECT_MIX, S_AUDIO_REACTIVITY};
	const char *const legacy_keys[] = {"effect_mix", "audio_reactivity"};
	if (sf->effect && sf->parsed.full_effect_source) {
		for (size_t k = 0; k < 2u; k++) {
			if (obs_data_has_user_value(settings, current_keys[k]))
				continue;
			bool shader_owned = false;
			for (size_t i = 0; i < sf->parsed.param_count; i++) {
				if (strcmp(sf->parsed.params[i].name, legacy_keys[k]) == 0) {
					shader_owned = true;
					break;
				}
			}
			const bool migrate_legacy = !shader_owned && obs_data_has_user_value(settings, legacy_keys[k]);
			const double value = migrate_legacy ? obs_data_get_double(settings, legacy_keys[k])
							    : obs_data_get_double(settings, current_keys[k]);
			obs_data_set_double(settings, current_keys[k], value);
			/* A proven host percentage must not become a future shader's same-named parameter. */
			if (migrate_legacy)
				obs_data_unset_user_value(settings, legacy_keys[k]);
		}
	}
	sf->effect_mix = (float)fmin(fmax(obs_data_get_double(settings, S_EFFECT_MIX) * 0.01, 0.0), 1.0);
	sf->audio_reactivity = (float)fmin(fmax(obs_data_get_double(settings, S_AUDIO_REACTIVITY) * 0.01, 0.0), 1.0);
}

static void compile_shader(struct vs_shader_filter *sf, obs_data_t *settings)
{
	char file_path[512];
	char base_dir[512];
	resolve_shader_path_and_base_dir(sf, file_path, sizeof(file_path), base_dir, sizeof(base_dir));

	char *raw_source = NULL;
	const char *shader_label = sf->preset_shader;
	/* shader_label names the effect for the compiler and the log; ui_label is what Properties shows */
	const char *ui_label = sf->preset_shader;

	if (strcmp(sf->preset_shader, PRESET_CUSTOM_TEXT) == 0) {
		raw_source = bstrdup(sf->shader_text ? sf->shader_text : "");
		shader_label = "inline shader";
		ui_label = obs_module_text("Shader.InlineLabel");
	} else {
		if (file_path[0] == '\0') {
			obs_enter_graphics();
			destroy_shader_effect_locked(sf);
			/* no shader file at all (the path cleared): it has no image inputs, so none is reported as
			 * missing and saving clears the saved list */
			pthread_mutex_lock(&sf->save_mutex);
			sf->texture_name_count = 0;
			sf->texture_names_known = true;
			pthread_mutex_unlock(&sf->save_mutex);
			sf->uses_feedback = false;
			sf->feedback_seeded = false;
			snprintf(sf->compile_error, sizeof(sf->compile_error), "%s",
				 obs_module_text("Shader.Error.NoPath"));
			obs_leave_graphics();
			blog(LOG_WARNING, "[visual-sidechain] No shader file path specified.");
			return;
		}
		raw_source = read_text_file_utf8(file_path);
		shader_label = file_path;
		ui_label = file_path;
		if (!raw_source) {
			obs_enter_graphics();
			destroy_shader_effect_locked(sf);
			sf->uses_feedback = false;
			sf->feedback_seeded = false;
			snprintf(sf->compile_error, sizeof(sf->compile_error),
				 vs_text_format("Shader.Error.FileNotFound", "Shader file not found: %s"), file_path);
			obs_leave_graphics();
			blog(LOG_WARNING, "[visual-sidechain] Shader file not found: %s", file_path);
			return;
		}
	}

	const bool is_full_effect = (strcmp(sf->preset_shader, PRESET_CUSTOM_FILE) == 0 ||
				     strcmp(sf->preset_shader, PRESET_CUSTOM_TEXT) == 0)
					    ? sf->override_entire_effect
					    : false;

	struct vs_shader_parse_result local_parsed;
	const enum vs_shader_error perr =
		vs_shader_ExpandAndParse(raw_source, base_dir, is_full_effect, load_include_utf8, NULL, &local_parsed);
	bfree(raw_source);

	if (perr != VS_SHADER_OK) {
		obs_enter_graphics();
		destroy_shader_effect_locked(sf);
		sf->uses_feedback = false;
		sf->feedback_seeded = false;
		snprintf(sf->compile_error, sizeof(sf->compile_error),
			 vs_text_format("Shader.Error.Parse", "Shader parse error (%s): %s"), ui_label,
			 local_parsed.error_msg);
		obs_leave_graphics();
		blog(LOG_WARNING, "[visual-sidechain] Shader parse error (%s): %s", shader_label,
		     local_parsed.error_msg);
		vs_shader_parse_result_free(&local_parsed);
		return;
	}

	const bool uses_fb =
		(local_parsed.expanded_source && (strstr(local_parsed.expanded_source, "previous_output") != NULL ||
						  strstr(local_parsed.expanded_source, "previous_image") != NULL));
	const bool uses_flash_env = shader_code_uses_ident(local_parsed.expanded_source, "vs_flash_envelope");
	const bool uses_kick_safe = shader_code_uses_ident(local_parsed.expanded_source, "audio_kick_safe");
	const bool uses_snare_safe = shader_code_uses_ident(local_parsed.expanded_source, "audio_snare_safe");
	const bool uses_flux_safe = shader_code_uses_ident(local_parsed.expanded_source, "audio_flux_safe") ||
				    shader_code_uses_ident(local_parsed.expanded_source, "audio_spectral_flux_safe");

	char *gs_err = NULL;
	obs_enter_graphics();
	/* The reset below clears the panic slots; keep what Panic saved for the new shader's same-named parameters. */
	struct vs_panic_param_slot kept_slots[VS_SHADER_MAX_UNIFORMS];
	const size_t kept_count = keep_saved_float_slots_locked(sf, kept_slots);
	destroy_shader_effect_locked(sf);
	sf->compile_error[0] = '\0';
	sf->uses_feedback = uses_fb;
	sf->uses_flash_envelope = uses_flash_env;
	sf->uses_kick_safe = uses_kick_safe;
	sf->uses_snare_safe = uses_snare_safe;
	sf->uses_flux_safe = uses_flux_safe;
	sf->feedback_seeded = false;
	sf->parsed = local_parsed;

	/* No file name: libobs caches an effect created with one and gs_effect_destroy then does nothing, so every
	 * compile stayed allocated until OBS exits (D-03). shader_label still names it in the log. */
	sf->effect = gs_effect_create(sf->parsed.full_effect_source, NULL, &gs_err);
	if (gs_err) {
		/* libobs starts each error line with the file name it was given: "(null)" now. The UI line and the log
		 * name the shader themselves. */
		struct dstr err_text = {0};
		dstr_copy(&err_text, gs_err);
		dstr_replace(&err_text, "(null) (", "(");
		bfree(gs_err);
		gs_err = err_text.array;
	}
	if (sf->effect &&
	    (!gs_effect_get_technique(sf->effect, "Draw") || !gs_effect_get_param_by_name(sf->effect, "image"))) {
		/* D-15: an effect that compiles but has no "Draw" technique or no "image" texture (a full effect that
		 * names them differently) draws nothing, and libobs logs an error for it on every frame. It counts as
		 * not compiled, with a line that says what is missing. */
		gs_effect_destroy(sf->effect);
		sf->effect = NULL;
		bfree(gs_err);
		gs_err = bstrdup(obs_module_text("Shader.Error.NoDrawOrImage"));
	}
	if (sf->effect) {
		/* Resolve the host percent controls against the new shader's parameters before their values are read;
		 * the update synchronizes the fader controls again afterwards. */
		sync_static_controls_from_settings_locked(sf, settings);
		sf->p_image = gs_effect_get_param_by_name(sf->effect, "image");
		sf->p_previous_image = gs_effect_get_param_by_name(sf->effect, "previous_image");
		sf->p_previous_output = gs_effect_get_param_by_name(sf->effect, "previous_output");
		sf->p_uv_offset = gs_effect_get_param_by_name(sf->effect, "uv_offset");
		sf->p_uv_scale = gs_effect_get_param_by_name(sf->effect, "uv_scale");
		sf->p_uv_pixel_interval = gs_effect_get_param_by_name(sf->effect, "uv_pixel_interval");
		sf->p_uv_size = gs_effect_get_param_by_name(sf->effect, "uv_size");
		sf->p_elapsed_time = gs_effect_get_param_by_name(sf->effect, "elapsed_time");
		sf->p_loops = gs_effect_get_param_by_name(sf->effect, "loops");
		sf->p_loop_second = gs_effect_get_param_by_name(sf->effect, "loop_second");
		sf->p_rand_f = gs_effect_get_param_by_name(sf->effect, "rand_f");
		sf->p_rand_instance_f = gs_effect_get_param_by_name(sf->effect, "rand_instance_f");
		sf->p_rand_activation_f = gs_effect_get_param_by_name(sf->effect, "rand_activation_f");

		sf->p_audio_level = gs_effect_get_param_by_name(sf->effect, "audio_level");
		sf->p_audio_sub_bass = gs_effect_get_param_by_name(sf->effect, "audio_sub_bass");
		sf->p_audio_bass = gs_effect_get_param_by_name(sf->effect, "audio_bass");
		sf->p_audio_mid = gs_effect_get_param_by_name(sf->effect, "audio_mid");
		sf->p_audio_high = gs_effect_get_param_by_name(sf->effect, "audio_high");
		sf->p_audio_kick = gs_effect_get_param_by_name(sf->effect, "audio_kick");
		sf->p_audio_snare = gs_effect_get_param_by_name(sf->effect, "audio_snare");
		sf->p_audio_beat = gs_effect_get_param_by_name(sf->effect, "audio_beat");
		sf->p_audio_spectral_centroid = gs_effect_get_param_by_name(sf->effect, "audio_spectral_centroid");
		sf->p_audio_spectral_flux = gs_effect_get_param_by_name(sf->effect, "audio_spectral_flux");
		sf->p_audio_kick_safe = gs_effect_get_param_by_name(sf->effect, "audio_kick_safe");
		sf->p_audio_snare_safe = gs_effect_get_param_by_name(sf->effect, "audio_snare_safe");
		sf->p_audio_spectral_flux_safe = gs_effect_get_param_by_name(sf->effect, "audio_spectral_flux_safe");
		sf->p_audio_flux_safe = gs_effect_get_param_by_name(sf->effect, "audio_flux_safe");
		sf->p_audio_custom_band = gs_effect_get_param_by_name(sf->effect, "audio_custom_band");
		sf->p_audio_peak = gs_effect_get_param_by_name(sf->effect, "audio_peak");
		sf->p_audio_magnitude = gs_effect_get_param_by_name(sf->effect, "audio_magnitude");
		sf->p_audio_spectrum = gs_effect_get_param_by_name(sf->effect, "audio_spectrum");
		sf->p_audio_fft = gs_effect_get_param_by_name(sf->effect, "audio_fft");

		static const char *const k_fader_uniform_names[VS_FADER_SLOT_COUNT] = {
			"fader_crossfader", "fader_1",    "fader_2",    "fader_3",      "fader_4",    "fader_5",
			"fader_6",          "fader_7",    "fader_8",    "fader_master", "fader_fx_1", "fader_fx_2",
			"fader_fx_3",       "fader_fx_4", "fader_fx_5", "fader_fx_6",   "fader_fx_7", "fader_fx_8",
		};
		for (int i = 0; i < VS_FADER_SLOT_COUNT; i++) {
			sf->p_fader[i] = gs_effect_get_param_by_name(sf->effect, k_fader_uniform_names[i]);
		}
		sf->p_vs_effect_mix = gs_effect_get_param_by_name(sf->effect, "vs_effect_mix");
		sf->p_vs_reactivity_scale = gs_effect_get_param_by_name(sf->effect, "vs_reactivity_scale");
		sf->p_vs_flash_envelope = gs_effect_get_param_by_name(sf->effect, "vs_flash_envelope");

		for (size_t i = 0; i < sf->parsed.param_count; i++) {
			sf->user_bindings[i].eparam =
				gs_effect_get_param_by_name(sf->effect, sf->parsed.params[i].name);
			sf->user_bindings[i].type = sf->parsed.params[i].type;
			snprintf(sf->panic_slots[i].name, sizeof(sf->panic_slots[i].name), "%s",
				 sf->parsed.params[i].name);
			/* the flash limiter reads these two, as the strobe shader names them */
			if (sf->parsed.params[i].type == VS_SHADER_PARAM_FLOAT) {
				if (strcmp(sf->parsed.params[i].name, "onset_threshold") == 0)
					sf->flash_threshold_param = (int)i;
				else if (strcmp(sf->parsed.params[i].name, FLASH_RATE_PARAM) == 0)
					sf->flash_rate_param = (int)i;
			}
		}

		if (settings)
			update_user_uniform_values_locked(sf, settings);

		if (vs_fader_bridge_is_panic_active()) {
			bool is_float[VS_SHADER_MAX_UNIFORMS] = {false};
			for (size_t i = 0; i < sf->parsed.param_count; i++) {
				sf->panic_slots[i].current_value = (double)sf->user_bindings[i].f_val;
				is_float[i] = sf->parsed.params[i].type == VS_SHADER_PARAM_FLOAT;
			}
			/* A recompile during Panic (a new preset, a reloaded or edited shader): the settings hold the
			 * zeros Panic wrote, so same-named float parameters take the pre-panic values saved before the
			 * reset, and Panic below keeps them. A parameter new to this shader is saved with its own value;
			 * one the new shader lacks is dropped. */
			vs_fader_bridge_carry_saved_slots(kept_slots, kept_count, sf->panic_slots,
							  sf->parsed.param_count, is_float);
			vs_fader_bridge_apply_panic_to_shader(&sf->panic_passthrough, sf->panic_slots,
							      sf->parsed.param_count);
		}
	} else {
		snprintf(sf->compile_error, sizeof(sf->compile_error),
			 vs_text_format("Shader.Error.Compile", "HLSL compiler error (%s): %s"), ui_label,
			 gs_err ? gs_err : obs_module_text("Shader.Error.Unknown"));
	}

	const bool ok = (sf->effect != NULL);
	const size_t compiled_params = sf->parsed.param_count;
	publish_save_slots_locked(sf);
	pthread_mutex_lock(&sf->save_mutex);
	sf->texture_names_known = true; /* parsed, compiled or not: its image inputs are known */
	pthread_mutex_unlock(&sf->save_mutex);
	obs_leave_graphics();

	if (!ok) {
		blog(LOG_WARNING, "[visual-sidechain] HLSL compiler error (%s): %s", shader_label,
		     gs_err ? gs_err : "unknown error");
		bfree(gs_err);
		return;
	}
	bfree(gs_err);

	blog(LOG_INFO, "[visual-sidechain] Compiled shader '%s' (%zu user uniforms, feedback=%d)", sf->preset_shader,
	     compiled_params, uses_fb ? 1 : 0);
}

static const char *shader_filter_get_name(void *unused)
{
	(void)unused;
	return obs_module_text("VisualSidechain.ShaderFilter");
}

static void param_fader_key(char *buf, size_t cap, int idx, const char *suffix)
{
	snprintf(buf, cap, "param_fader_%d_%s", idx + 1, suffix);
}

static bool is_fader_bindable_shader_param(const struct vs_shader_param_info *info)
{
	if (!info || info->name[0] == '\0')
		return false;
	if (info->type == VS_SHADER_PARAM_FLOAT)
		return true;
	if (info->type == VS_SHADER_PARAM_INT) {
		const bool is_select = (info->option_count > 0u) && (strcmp(info->widget_type, "select") == 0 ||
								     strcmp(info->widget_type, "list") == 0);
		return !is_select;
	}
	return false;
}

/* Caller must hold obs_enter_graphics(). */
static bool find_bindable_shader_param_locked(const struct vs_shader_filter *sf, const char *param_name,
					      struct vs_shader_param_info *out_info)
{
	if (!sf || !param_name || param_name[0] == '\0')
		return false;
	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		const struct vs_shader_param_info *info = &sf->parsed.params[i];
		if (is_fader_bindable_shader_param(info) && strcmp(info->name, param_name) == 0) {
			if (out_info)
				*out_info = *info;
			return true;
		}
	}
	return false;
}

/* Caller must hold obs_enter_graphics(). */
static void sync_fader_controls_from_settings_locked(struct vs_shader_filter *sf, obs_data_t *settings)
{
	if (!sf || !settings)
		return;
	sync_static_controls_from_settings_locked(sf, settings);

	const int mix_slot = (int)obs_data_get_int(settings, S_MIX_FADER_SLOT);
	sf->mix_fader_slot = (mix_slot >= 0 && mix_slot < VS_FADER_SLOT_COUNT) ? mix_slot : VS_FADER_SLOT_NONE;

	const int react_slot = (int)obs_data_get_int(settings, S_REACTIVITY_FADER_SLOT);
	sf->reactivity_fader_slot = (react_slot >= 0 && react_slot < VS_FADER_SLOT_COUNT) ? react_slot
											  : VS_FADER_SLOT_NONE;

	char k_target[64];
	char k_slot[64];
	char k_min[64];
	char k_max[64];
	char k_seed[64];

	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		struct vs_shader_param_fader_cfg prev = sf->param_faders[k];
		param_fader_key(k_target, sizeof(k_target), k, "target");
		param_fader_key(k_slot, sizeof(k_slot), k, "slot");
		param_fader_key(k_min, sizeof(k_min), k, "min");
		param_fader_key(k_max, sizeof(k_max), k, "max");
		param_fader_key(k_seed, sizeof(k_seed), k, "seeded");

		const char *target = obs_data_get_string(settings, k_target);
		if (!target)
			target = "";
		for (int prev_k = 0; prev_k < k; prev_k++) {
			if (target[0] != '\0' && strcmp(target, sf->param_faders[prev_k].target_param) == 0) {
				/* A uniform has one value per frame; keep the first binding and clear duplicates. */
				obs_data_set_string(settings, k_target, "");
				target = "";
				break;
			}
		}

		if (target[0] != '\0') {
			char seed_id[220];
			snprintf(seed_id, sizeof(seed_id), "%s::%s", sf->preset_shader, target);
			const char *prev_seed = obs_data_get_string(settings, k_seed);
			const bool same_as_prev = (strcmp(prev.target_param, target) == 0);
			const bool has_explicit_bounds = (obs_data_has_user_value(settings, k_min) ||
							  obs_data_has_user_value(settings, k_max)) &&
							 same_as_prev;
			if ((!same_as_prev || !prev_seed || strcmp(prev_seed, seed_id) != 0) && !has_explicit_bounds &&
			    (!same_as_prev || (!obs_data_has_user_value(settings, k_min) &&
					       !obs_data_has_user_value(settings, k_max)))) {
				struct vs_shader_param_info pinfo;
				if (find_bindable_shader_param_locked(sf, target, &pinfo)) {
					obs_data_set_default_double(settings, k_min, pinfo.min_val);
					obs_data_set_default_double(settings, k_max, pinfo.max_val);
					obs_data_set_string(settings, k_seed, seed_id);
				}
			}
		} else {
			obs_data_set_string(settings, k_seed, "");
		}

		snprintf(sf->param_faders[k].target_param, sizeof(sf->param_faders[k].target_param), "%s", target);
		const int fslot = (int)obs_data_get_int(settings, k_slot);
		sf->param_faders[k].fader_slot = (fslot >= 0 && fslot < VS_FADER_SLOT_COUNT) ? fslot
											     : VS_FADER_SLOT_NONE;
		sf->param_faders[k].min_val = obs_data_get_double(settings, k_min);
		sf->param_faders[k].max_val = obs_data_get_double(settings, k_max);
	}
}

static void shader_filter_get_defaults(obs_data_t *settings)
{
	vs_audio_tap_get_defaults(settings);
	obs_data_set_default_string(settings, S_PRESET_SHADER, "fft-spectral-aura.shader");
	obs_data_set_default_string(settings, S_SHADER_FILE_PATH, "");
	obs_data_set_default_bool(settings, S_OVERRIDE_EFFECT, false);
	obs_data_set_default_string(
		settings, S_SHADER_TEXT,
		"float4 mainImage(VertData v_in) : TARGET\n{\n\tfloat4 c = image.Sample(texture_sampler, v_in.uv);\n\treturn float4(c.rgb * (1.0 + audio_kick * 0.5), c.a);\n}\n");
	obs_data_set_default_double(settings, S_CUSTOM_LOW_HZ, VS_SHADER_CUSTOM_LOW_HZ_DEFAULT);
	obs_data_set_default_double(settings, S_CUSTOM_HIGH_HZ, VS_SHADER_CUSTOM_HIGH_HZ_DEFAULT);
	obs_data_set_default_int(settings, S_CUSTOM_MODE, (long long)VS_SHADER_CUSTOM_MODE_DEFAULT);
	obs_data_set_default_double(settings, S_EFFECT_MIX, 100.0);
	obs_data_set_default_double(settings, S_AUDIO_REACTIVITY, 100.0);
	obs_data_set_default_int(settings, S_MIX_FADER_SLOT, VS_FADER_SLOT_NONE);
	obs_data_set_default_int(settings, S_REACTIVITY_FADER_SLOT, VS_FADER_SLOT_NONE);

	char key[64];
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		param_fader_key(key, sizeof(key), k, "target");
		obs_data_set_default_string(settings, key, "");
		param_fader_key(key, sizeof(key), k, "slot");
		obs_data_set_default_int(settings, key, VS_FADER_SLOT_NONE);
		param_fader_key(key, sizeof(key), k, "min");
		obs_data_set_default_double(settings, key, 0.0);
		param_fader_key(key, sizeof(key), k, "max");
		obs_data_set_default_double(settings, key, 1.0);
		param_fader_key(key, sizeof(key), k, "seeded");
		obs_data_set_default_string(settings, key, "");
	}
}

static void shader_filter_update(void *data, obs_data_t *settings)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	const bool reload = os_atomic_exchange_bool(&sf->reload_requested, false);
	vs_audio_tap_update_from_settings(&sf->tap, sf->context, settings);

	sf->custom_low_hz = (float)obs_data_get_double(settings, S_CUSTOM_LOW_HZ);
	sf->custom_high_hz = (float)obs_data_get_double(settings, S_CUSTOM_HIGH_HZ);
	sf->custom_mode = (enum vs_hz_band_mode)obs_data_get_int(settings, S_CUSTOM_MODE);

	char prev_preset[128];
	char prev_file_path[512];
	snprintf(prev_preset, sizeof(prev_preset), "%s", sf->preset_shader);
	snprintf(prev_file_path, sizeof(prev_file_path), "%s", sf->shader_file_path);
	const bool prev_override = sf->override_entire_effect;

	/* Under the graphics lock, so the snapshot shader_filter_get_properties takes under it is coherent */
	obs_enter_graphics();
	const char *preset = obs_data_get_string(settings, S_PRESET_SHADER);
	if (!preset || preset[0] == '\0')
		preset = "fft-spectral-aura.shader";
	snprintf(sf->preset_shader, sizeof(sf->preset_shader), "%s", preset);

	const char *fpath = obs_data_get_string(settings, S_SHADER_FILE_PATH);
	snprintf(sf->shader_file_path, sizeof(sf->shader_file_path), "%s", fpath ? fpath : "");

	const bool is_custom = strcmp(sf->preset_shader, PRESET_CUSTOM_FILE) == 0 ||
			       strcmp(sf->preset_shader, PRESET_CUSTOM_TEXT) == 0;
	sf->override_entire_effect = is_custom && obs_data_get_bool(settings, S_OVERRIDE_EFFECT);

	const char *stext = obs_data_get_string(settings, S_SHADER_TEXT);
	bfree(sf->shader_text);
	sf->shader_text = bstrdup(stext ? stext : "");
	obs_leave_graphics();

	size_t text_len = 0u;
	const uint64_t text_hash =
		(strcmp(sf->preset_shader, PRESET_CUSTOM_TEXT) == 0) ? fnv1a_64(sf->shader_text, &text_len) : 0ULL;

	char sig[1024];
	snprintf(sig, sizeof(sig), "%s|%s|%d|%zu|%016llx", sf->preset_shader, sf->shader_file_path,
		 sf->override_entire_effect ? 1 : 0, text_len, (unsigned long long)text_hash);

	obs_enter_graphics();
	const bool needs_compile = reload || (strcmp(sig, sf->last_compiled_signature) != 0) ||
				   (!sf->effect && sf->compile_error[0] == '\0');
	obs_leave_graphics();

	if (needs_compile) {
		snprintf(sf->last_compiled_signature, sizeof(sf->last_compiled_signature), "%s", sig);
		compile_shader(sf, settings);

		obs_enter_graphics();
		sync_fader_controls_from_settings_locked(sf, settings);
		obs_leave_graphics();

		/* Rebuild Properties immediately when switching presets, selecting a file, toggling full-effect mode,
		 * or clicking Defaults. Avoid rebuilding on every keystroke inside the inline HLSL multiline editor
		 * so Qt text cursor focus is preserved while typing (Reload & Recompile rebuilds inline uniforms). */
		const bool ui_source_switched = (strcmp(prev_preset, sf->preset_shader) != 0) ||
						(strcmp(prev_file_path, sf->shader_file_path) != 0) ||
						(prev_override != sf->override_entire_effect);
		if (!sf->in_create && !sf->rebuilding_props && (ui_source_switched || reload) && sf->context) {
			sf->rebuilding_props = true;
			obs_source_update_properties(sf->context);
			sf->rebuilding_props = false;
		}
	} else {
		obs_enter_graphics();
		update_user_uniform_values_locked(sf, settings);
		sync_fader_controls_from_settings_locked(sf, settings);
		obs_leave_graphics();
	}
}

static void shader_filter_save(void *data, obs_data_t *settings)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (!sf || !settings)
		return;

	/* If OBS saves the scene collection while Panic is active, write pre-panic uniform values into settings
	 * for serialization while keeping runtime panic_passthrough active on live video output.
	 * No graphics lock here: Copy and Paste Filters call save while libobs holds the source's filter lock, and the
	 * render thread takes the graphics lock first and the filter lock second, so the two threads froze each other
	 * (D-01). save_slots is the copy the graphics-side code publishes. */
	char names[VS_SHADER_MAX_UNIFORMS][sizeof(sf->texture_names[0])];
	size_t name_count = 0u;
	bool names_known = false;
	pthread_mutex_lock(&sf->save_mutex);
	for (size_t i = 0; i < sf->save_slot_count; i++) {
		obs_data_set_double(settings, sf->save_slots[i].name, sf->save_slots[i].saved_value);
	}
	names_known = sf->texture_names_known;
	name_count = sf->texture_name_count;
	memcpy(names, sf->texture_names, name_count * sizeof(names[0]));
	pthread_mutex_unlock(&sf->save_mutex);

	/* The image inputs, for Missing Files when the collection is opened where the shader is missing too. Kept as
	 * they were while no shader could be read (the saved list is all there is then). */
	if (names_known) {
		obs_data_array_t *inputs = obs_data_array_create();
		for (size_t i = 0; i < name_count; i++) {
			obs_data_t *item = obs_data_create();
			obs_data_set_string(item, "name", names[i]);
			obs_data_array_push_back(inputs, item);
			obs_data_release(item);
		}
		obs_data_set_array(settings, S_IMAGE_INPUTS, inputs);
		obs_data_array_release(inputs);
	}
}

static void *shader_filter_create(obs_data_t *settings, obs_source_t *source)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)bzalloc(sizeof(*sf));
	if (pthread_mutex_init(&sf->save_mutex, NULL) != 0) {
		bfree(sf);
		return NULL;
	}
	sf->context = source;
	sf->rand_instance_f = next_unit_rand();
	sf->rand_activation_f = next_unit_rand();
	sf->panic_passthrough = vs_fader_bridge_is_panic_active();
	sf->effect_mix = 1.0f;
	sf->audio_reactivity = 1.0f;
	sf->mix_fader_slot = VS_FADER_SLOT_NONE;
	sf->reactivity_fader_slot = VS_FADER_SLOT_NONE;
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++)
		sf->param_faders[k].fader_slot = VS_FADER_SLOT_NONE;
	sf->flash_threshold_param = -1;
	sf->flash_rate_param = -1;

	if (!vs_audio_tap_init(&sf->tap, true)) {
		blog(LOG_WARNING,
		     "[visual-sidechain] Audio analysis could not start for this shader filter: it draws without audio.");
	}

	sf->in_create = true;
	shader_filter_update(sf, settings);
	sf->in_create = false;
	return sf;
}

static void shader_filter_destroy(void *data)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (!sf)
		return;

	vs_audio_tap_destroy(&sf->tap);
	destroy_shader_effect(sf);

	pthread_mutex_destroy(&sf->save_mutex);
	for (size_t i = 0; i < sf->missing_keys.num; i++)
		bfree(sf->missing_keys.array[i]);
	da_free(sf->missing_keys);
	bfree(sf->shader_text);
	bfree(sf);
}

static void shader_filter_activate(void *data)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	sf->rand_activation_f = next_unit_rand();
}

static void shader_filter_add(void *data, obs_source_t *parent)
{
	UNUSED_PARAMETER(parent);
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (!sf || !sf->context)
		return;

	/* This runs on the adding thread (UI, obs-websocket, a collection load) while the graphics thread may already
	 * tick the filter and its tap. The next tick reconfigures the tap for the new parent instead. */
	os_atomic_set_bool(&sf->tap_refresh_requested, true);
}

static void shader_filter_remove(void *data, obs_source_t *parent)
{
	UNUSED_PARAMETER(parent);
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (sf)
		os_atomic_set_bool(&sf->tap_detach_requested, true);
}

/* A bound slot scales the static slider; with no slot, or when Midi Fadester is not loaded, the slider
 * value stands alone so a missing fader plugin never silences or dries the effect. */
static float fader_snapshot_scale(const float faders[VS_FADER_SLOT_COUNT], int slot, bool fadester_loaded)
{
	if (slot < 0 || !fadester_loaded)
		return 1.0f;
	return slot < VS_FADER_SLOT_COUNT ? faders[slot] : 0.0f;
}

/* Caller must hold obs_enter_graphics(). The parameter fader that drives the named parameter, or NULL. */
static const struct vs_shader_param_fader_cfg *param_fader_for_locked(const struct vs_shader_filter *sf,
								      const char *name, bool fadester_loaded)
{
	const struct vs_shader_param_fader_cfg *pf = NULL;
	for (int k = 0; fadester_loaded && k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		if (sf->param_faders[k].fader_slot >= 0 && sf->param_faders[k].target_param[0] != '\0' &&
		    strcmp(sf->param_faders[k].target_param, name) == 0) {
			pf = &sf->param_faders[k];
		}
	}
	return pf;
}

/* Caller must hold obs_enter_graphics(). Float parameter i as the shader receives it: its slider value, or the mapped
 * fader value when a parameter fader targets it. Panic zeroing stays with the caller. */
static float effective_float_param_locked(const struct vs_shader_filter *sf, size_t i,
					  const float faders[VS_FADER_SLOT_COUNT], bool fadester_loaded)
{
	const struct vs_shader_param_info *info = &sf->parsed.params[i];
	const struct vs_shader_param_fader_cfg *pf = param_fader_for_locked(sf, info->name, fadester_loaded);
	if (!pf)
		return sf->user_bindings[i].f_val;
	return vs_fader_bridge_map_float_param(faders[pf->fader_slot], pf->min_val, pf->max_val, info->has_min,
					       info->min_val, info->has_max, info->max_val);
}

/* 0..1, NaN as 0 (HLSL saturate) */
static float clamp_unit(float v)
{
	return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
}

static float effective_mix_scale(const struct vs_shader_filter *sf, const float faders[VS_FADER_SLOT_COUNT],
				 bool fadester_loaded)
{
	return sf->effect_mix * fader_snapshot_scale(faders, sf->mix_fader_slot, fadester_loaded);
}

static void shader_filter_video_tick(void *data, float seconds)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	/* The tap is touched only here, on the graphics thread (and in create and destroy, which never overlap a tick).
	 * A detach goes first, so a filter moved to another source lets go of the old parent before it attaches. */
	if (os_atomic_exchange_bool(&sf->tap_detach_requested, false))
		vs_audio_tap_detach_parent(&sf->tap);
	if (os_atomic_exchange_bool(&sf->tap_refresh_requested, false)) {
		obs_data_t *s = obs_source_get_settings(sf->context);
		if (s) {
			vs_audio_tap_update_from_settings(&sf->tap, sf->context, s);
			obs_data_release(s);
		}
	}
	/* A filter that is not being drawn still analyses its audio (the beat stays locked for the cut to its scene,
	 * and Track 1 feeds the dock's signals), but it uploads no texture and works out no custom band (D-11), and it
	 * takes no flash from the shared budget (D-05). */
	sf->on_screen = vs_render_watch_tick(&sf->render_watch);
	sf->tap.upload_paused = !sf->on_screen;
	vs_audio_tap_tick(&sf->tap, sf->context, seconds);

	if (sf->on_screen && sf->p_audio_custom_band) {
		sf->current_custom_band = vs_analyzer_get_signal(&sf->tap.analyzer, &sf->tap.current_frame,
								 VS_SIG_CUSTOM_HZ, sf->custom_low_hz,
								 sf->custom_high_hz, sf->custom_mode);
		sf->custom_band_stale = false;
	} else {
		sf->custom_band_stale = true;
	}

	sf->elapsed_time += (double)seconds;
	if (sf->elapsed_time >= VS_SHADER_TIME_WRAP_SEC)
		sf->elapsed_time -= VS_SHADER_TIME_WRAP_SEC;
	sf->rand_f = next_unit_rand();

	const uint64_t elapsed_ns = (uint64_t)(seconds * 1e9f);
	obs_enter_graphics();
	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		struct vs_user_uniform_binding *b = &sf->user_bindings[i];
		if (b->image_loaded && b->image_file.is_animated_gif) {
			if (gs_image_file_ex_tick(&b->image_file, elapsed_ns)) {
				gs_image_file_ex_update_texture(&b->image_file);
			}
		}
	}

	/* Photosensitivity flash clock (R-SHD-3 (8), P0-1): all active Visual Sidechain filters draw from one <= 3 Hz
	 * process-wide flash budget in arrival order; per-shader max_flash_rate_hz can only lower that filter's limit.
	 * Only channels actually referenced by the compiled shader step the shared clock; disabled or 0%-mix filters never
	 * admit flashes. */
	float faders[VS_FADER_SLOT_COUNT];
	vs_fader_bridge_get_slots(faders);
	const bool fadester_loaded = vs_fader_bridge_is_midi_fadester_loaded();
	const float mix = effective_mix_scale(sf, faders, fadester_loaded);
	const float react =
		sf->audio_reactivity * fader_snapshot_scale(faders, sf->reactivity_fader_slot, fadester_loaded);
	const struct vs_audio_frame *fr = &sf->tap.current_frame;
	const float thr =
		sf->flash_threshold_param >= 0
			? effective_float_param_locked(sf, (size_t)sf->flash_threshold_param, faders, fadester_loaded)
			: VS_FLASH_DEFAULT_THRESHOLD;
	const float rate = sf->flash_rate_param >= 0 ? effective_float_param_locked(sf, (size_t)sf->flash_rate_param,
										    faders, fadester_loaded)
						     : (float)VS_FLASH_RATE_DEFAULT_HZ;
	const bool panic = vs_fader_bridge_is_panic_active();
	/* Only a filter that is on screen with a compiled shader may take a flash (D-05). */
	const bool can_admit = (!panic && (!sf->context || obs_source_enabled(sf->context)) && mix > 0.0f &&
				sf->on_screen && sf->effect != NULL);
	uint64_t frame_token = obs_get_video_frame_time();
	if (frame_token == 0 &&
	    (sf->uses_flash_envelope || sf->uses_kick_safe || sf->uses_snare_safe || sf->uses_flux_safe)) {
		frame_token = vs_flash_clock_next_fallback_token();
	}

	if (sf->uses_flash_envelope) {
		const float trig = fmaxf(fr->kick, fmaxf(fr->snare * 0.85f, fr->spectral_flux)) * react;
		const float over = can_admit ? vs_flash_trigger_over(trig, thr) : 0.0f;
		const float env = vs_flash_clock_global_step(&sf->flash_limiter, frame_token, over, rate, seconds);
		if (panic)
			sf->flash_limiter.peak = 0.0f;
		sf->flash_envelope = panic ? 0.0f : env;
	} else {
		if (panic)
			sf->flash_limiter.peak = 0.0f;
		sf->flash_envelope = 0.0f;
	}

	if (sf->uses_kick_safe) {
		const float over = can_admit ? vs_flash_trigger_over(fr->kick * react, thr) : 0.0f;
		const float env = vs_flash_clock_global_step(&sf->kick_safe_limiter, frame_token, over, rate, seconds);
		if (panic)
			sf->kick_safe_limiter.peak = 0.0f;
		sf->kick_safe_envelope = panic ? 0.0f : env;
	} else {
		if (panic)
			sf->kick_safe_limiter.peak = 0.0f;
		sf->kick_safe_envelope = 0.0f;
	}

	if (sf->uses_snare_safe) {
		const float over = can_admit ? vs_flash_trigger_over(fr->snare * react, thr) : 0.0f;
		const float env = vs_flash_clock_global_step(&sf->snare_safe_limiter, frame_token, over, rate, seconds);
		if (panic)
			sf->snare_safe_limiter.peak = 0.0f;
		sf->snare_safe_envelope = panic ? 0.0f : env;
	} else {
		if (panic)
			sf->snare_safe_limiter.peak = 0.0f;
		sf->snare_safe_envelope = 0.0f;
	}

	if (sf->uses_flux_safe) {
		const float over = can_admit ? vs_flash_trigger_over(fr->spectral_flux * react, thr) : 0.0f;
		const float env = vs_flash_clock_global_step(&sf->flux_safe_limiter, frame_token, over, rate, seconds);
		if (panic)
			sf->flux_safe_limiter.peak = 0.0f;
		sf->flux_safe_envelope = panic ? 0.0f : env;
	} else {
		if (panic)
			sf->flux_safe_limiter.peak = 0.0f;
		sf->flux_safe_envelope = 0.0f;
	}
	obs_leave_graphics();
}

static void bind_all_shader_uniforms(struct vs_shader_filter *sf, uint32_t cx, uint32_t cy,
				     const float faders[VS_FADER_SLOT_COUNT], bool fadester_loaded)
{
	struct vec2 uv_offset = {0.0f, 0.0f};
	struct vec2 uv_scale = {1.0f, 1.0f};
	struct vec2 uv_size = {(float)cx, (float)cy};
	struct vec2 uv_pixel_interval = {cx > 0 ? (1.0f / (float)cx) : 0.0f, cy > 0 ? (1.0f / (float)cy) : 0.0f};

	if (sf->p_uv_offset)
		gs_effect_set_vec2(sf->p_uv_offset, &uv_offset);
	if (sf->p_uv_scale)
		gs_effect_set_vec2(sf->p_uv_scale, &uv_scale);
	if (sf->p_uv_size)
		gs_effect_set_vec2(sf->p_uv_size, &uv_size);
	if (sf->p_uv_pixel_interval)
		gs_effect_set_vec2(sf->p_uv_pixel_interval, &uv_pixel_interval);

	if (sf->p_elapsed_time)
		gs_effect_set_float(sf->p_elapsed_time, (float)sf->elapsed_time);
	if (sf->p_loops)
		gs_effect_set_float(sf->p_loops, (float)floor(sf->elapsed_time));
	if (sf->p_loop_second)
		gs_effect_set_float(sf->p_loop_second, (float)fmod(sf->elapsed_time, 1.0));
	if (sf->p_rand_f)
		gs_effect_set_float(sf->p_rand_f, sf->rand_f);
	if (sf->p_rand_instance_f)
		gs_effect_set_float(sf->p_rand_instance_f, sf->rand_instance_f);
	if (sf->p_rand_activation_f)
		gs_effect_set_float(sf->p_rand_activation_f, sf->rand_activation_f);

	const float mix_scale = effective_mix_scale(sf, faders, fadester_loaded);
	const float react_scale =
		sf->audio_reactivity * fader_snapshot_scale(faders, sf->reactivity_fader_slot, fadester_loaded);

	if (sf->p_vs_effect_mix)
		gs_effect_set_float(sf->p_vs_effect_mix, mix_scale);
	if (sf->p_vs_reactivity_scale)
		gs_effect_set_float(sf->p_vs_reactivity_scale, react_scale);
	if (sf->p_vs_flash_envelope)
		gs_effect_set_float(sf->p_vs_flash_envelope, sf->flash_envelope);

	/* GPU helpers scale the audio textures; only scalar uniforms need CPU scaling here. */
	const struct vs_audio_frame *f = &sf->tap.current_frame;
	if (sf->p_audio_level)
		gs_effect_set_float(sf->p_audio_level, f->level * react_scale);
	if (sf->p_audio_sub_bass)
		gs_effect_set_float(sf->p_audio_sub_bass, f->sub_bass * react_scale);
	if (sf->p_audio_bass)
		gs_effect_set_float(sf->p_audio_bass, f->bass * react_scale);
	if (sf->p_audio_mid)
		gs_effect_set_float(sf->p_audio_mid, f->mid * react_scale);
	if (sf->p_audio_high)
		gs_effect_set_float(sf->p_audio_high, f->high * react_scale);
	if (sf->p_audio_kick)
		gs_effect_set_float(sf->p_audio_kick, f->kick * react_scale);
	if (sf->p_audio_snare)
		gs_effect_set_float(sf->p_audio_snare, f->snare * react_scale);
	if (sf->p_audio_beat)
		gs_effect_set_float(sf->p_audio_beat, f->beat * react_scale);
	if (sf->p_audio_spectral_centroid)
		gs_effect_set_float(sf->p_audio_spectral_centroid, f->spectral_centroid);
	if (sf->p_audio_spectral_flux)
		gs_effect_set_float(sf->p_audio_spectral_flux, f->spectral_flux * react_scale);
	const float safe_react_gate = clamp_unit(react_scale);
	if (sf->p_audio_kick_safe)
		gs_effect_set_float(sf->p_audio_kick_safe, sf->kick_safe_envelope * safe_react_gate);
	if (sf->p_audio_snare_safe)
		gs_effect_set_float(sf->p_audio_snare_safe, sf->snare_safe_envelope * safe_react_gate);
	if (sf->p_audio_spectral_flux_safe)
		gs_effect_set_float(sf->p_audio_spectral_flux_safe, sf->flux_safe_envelope * safe_react_gate);
	if (sf->p_audio_flux_safe)
		gs_effect_set_float(sf->p_audio_flux_safe, sf->flux_safe_envelope * safe_react_gate);
	if (sf->p_audio_custom_band)
		gs_effect_set_float(sf->p_audio_custom_band, sf->current_custom_band * react_scale);

	/* Legacy obs-shaderfilter compatibility uniforms (R-SHD-1, R-UP-6) */
	if (sf->p_audio_peak)
		gs_effect_set_float(sf->p_audio_peak, fmaxf(f->kick, f->level) * react_scale);
	if (sf->p_audio_magnitude)
		gs_effect_set_float(sf->p_audio_magnitude, f->level * react_scale);

	/* Dynamic FFT & Spectrum GPU textures (R-SHD-2) */
	if (sf->p_audio_spectrum && sf->tap.tex_spectrum)
		gs_effect_set_texture(sf->p_audio_spectrum, sf->tap.tex_spectrum);
	if (sf->p_audio_fft && sf->tap.tex_fft)
		gs_effect_set_texture(sf->p_audio_fft, sf->tap.tex_fft);

	/* Fader slot float uniforms (R-MOD-7) */
	for (int i = 0; i < VS_FADER_SLOT_COUNT; i++) {
		if (sf->p_fader[i])
			gs_effect_set_float(sf->p_fader[i], faders[i]);
	}

	/* User-annotated uniforms with optional Fadester parameter overrides (R-UP-4, R-MOD-7) */
	const bool panic_active = vs_fader_bridge_is_panic_active();
	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		const struct vs_shader_param_info *info = &sf->parsed.params[i];
		const struct vs_user_uniform_binding *b = &sf->user_bindings[i];
		if (!b->eparam)
			continue;

		if (b->type == VS_SHADER_PARAM_FLOAT) {
			float val = effective_float_param_locked(sf, i, faders, fadester_loaded);
			if (panic_active && vs_fader_bridge_is_strobe_or_flash_param(info->name))
				val = 0.0f;
			gs_effect_set_float(b->eparam, val);
		} else if (b->type == VS_SHADER_PARAM_INT) {
			const struct vs_shader_param_fader_cfg *pf =
				param_fader_for_locked(sf, info->name, fadester_loaded);
			int val = b->i_val;
			if (pf && is_fader_bindable_shader_param(info)) {
				const int step = isfinite(info->step_val) && info->step_val >= 1.0
							 ? (int)fmin(info->step_val, INT_MAX)
							 : 1;
				val = vs_fader_bridge_map_int_param(faders[pf->fader_slot], pf->min_val, pf->max_val,
								    step, info->has_min, info->min_val, info->has_max,
								    info->max_val);
			}
			gs_effect_set_int(b->eparam, val);
		} else if (b->type == VS_SHADER_PARAM_BOOL) {
			gs_effect_set_bool(b->eparam, b->b_val);
		} else if (b->type == VS_SHADER_PARAM_COLOR) {
			gs_effect_set_vec4(b->eparam, &b->c_val);
		} else if (b->type == VS_SHADER_PARAM_TEXTURE && b->image_loaded && b->image_file.texture) {
			gs_effect_set_texture_srgb(b->eparam, b->image_file.texture);
		}
	}
}

/* Caller must hold obs_enter_graphics(). Draws a finished feedback output to the filter chain. */
static void present_feedback_output(gs_texture_t *out_tex, uint32_t cx, uint32_t cy)
{
	if (!out_tex)
		return;
	const bool srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	gs_effect_t *default_effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_eparam_t *img = gs_effect_get_param_by_name(default_effect, "image");
	gs_effect_set_texture_srgb(img, out_tex);
	while (gs_effect_loop(default_effect, "Draw")) {
		gs_draw_sprite(out_tex, 0, cx, cy);
	}
	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(srgb);
}

static void render_feedback_pipeline(struct vs_shader_filter *sf, obs_source_t *target, uint32_t cx, uint32_t cy,
				     enum gs_color_space source_space, const float faders[VS_FADER_SLOT_COUNT],
				     bool fadester_loaded)
{
	const enum gs_color_format format = gs_get_format_from_space(source_space);
	if (sf->feedback_width != cx || sf->feedback_height != cy || sf->feedback_space != source_space) {
		/* Drop history on size/space changes and avoid retaining four full-size targets after preset switches. */
		destroy_feedback_targets_locked(sf);
		for (int i = 0; i < 2; i++) {
			sf->input_texrender[i] = gs_texrender_create(format, GS_ZS_NONE);
			sf->output_texrender[i] = gs_texrender_create(format, GS_ZS_NONE);
			if (!sf->input_texrender[i] || !sf->output_texrender[i]) {
				destroy_feedback_targets_locked(sf);
				obs_source_skip_video_filter(sf->context);
				return;
			}
		}
		sf->feedback_width = cx;
		sf->feedback_height = cy;
		sf->feedback_space = source_space;
	}

	/* Drawn again in the same video frame (Studio Mode with one scene in both views, a multiview, a projector, the
	 * filter's own window): show this frame's result once more, so the trails advance once per frame (D-06). */
	const uint64_t frame_time = obs_get_video_frame_time();
	if (sf->feedback_seeded && frame_time != 0 && frame_time == sf->feedback_frame_time) {
		present_feedback_output(gs_texrender_get_texture(sf->output_texrender[1 - sf->ping_pong_idx]), cx, cy);
		return;
	}

	const int cur = sf->ping_pong_idx;
	const int prev = 1 - cur;

	gs_texrender_reset(sf->input_texrender[cur]);
	if (!gs_texrender_begin_with_color_space(sf->input_texrender[cur], cx, cy, source_space)) {
		/* OBS retains dimensions after a failed GPU allocation; discard it to retry next frame. */
		destroy_feedback_targets_locked(sf);
		obs_source_skip_video_filter(sf->context);
		return;
	}
	struct vec4 clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
	gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
	gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);
	/* As libobs does for the first filter: a parent that draws with an effect it does not bring (an Image source)
	 * needs the default render, or it draws with none and the input stays empty (D-04). */
	obs_source_t *parent = obs_filter_get_parent(sf->context);
	const uint32_t parent_flags = parent ? obs_source_get_output_flags(parent) : 0;
	if (target == parent && (parent_flags & (OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_ASYNC)) == 0)
		obs_source_default_render(target);
	else
		obs_source_video_render(target);
	gs_texrender_end(sf->input_texrender[cur]);

	gs_texture_t *cur_in_tex = gs_texrender_get_texture(sf->input_texrender[cur]);
	gs_texture_t *prev_in_tex = sf->feedback_seeded ? gs_texrender_get_texture(sf->input_texrender[prev])
							: cur_in_tex;
	gs_texture_t *prev_out_tex = sf->feedback_seeded ? gs_texrender_get_texture(sf->output_texrender[prev])
							 : cur_in_tex;

	gs_texrender_reset(sf->output_texrender[cur]);
	if (!gs_texrender_begin_with_color_space(sf->output_texrender[cur], cx, cy, source_space)) {
		destroy_feedback_targets_locked(sf);
		obs_source_skip_video_filter(sf->context);
		return;
	}
	gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
	gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);

	const bool prev_srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);

	if (sf->p_image)
		gs_effect_set_texture_srgb(sf->p_image, cur_in_tex);
	if (sf->p_previous_image)
		gs_effect_set_texture_srgb(sf->p_previous_image, prev_in_tex ? prev_in_tex : cur_in_tex);
	if (sf->p_previous_output)
		gs_effect_set_texture_srgb(sf->p_previous_output, prev_out_tex ? prev_out_tex : cur_in_tex);

	bind_all_shader_uniforms(sf, cx, cy, faders, fadester_loaded);

	while (gs_effect_loop(sf->effect, "Draw")) {
		gs_draw_sprite(cur_in_tex, 0, cx, cy);
	}

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(prev_srgb);
	gs_texrender_end(sf->output_texrender[cur]);

	/* Present output_texrender[cur] to the filter chain (premultiplied alpha, R-SHD-5) */
	present_feedback_output(gs_texrender_get_texture(sf->output_texrender[cur]), cx, cy);

	sf->ping_pong_idx = prev;
	sf->feedback_seeded = true;
	sf->feedback_frame_time = frame_time;
}

static void shader_filter_video_render(void *data, gs_effect_t *effect)
{
	(void)effect;
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;

	/* Being drawn: the next tick counts this filter as on screen. What the off-screen ticks skipped is caught up
	 * here, so the first frame after a cut draws with this frame's audio. */
	vs_render_watch_mark_rendered(&sf->render_watch);
	vs_audio_tap_upload_if_stale(&sf->tap);
	if (sf->custom_band_stale && sf->p_audio_custom_band) {
		sf->current_custom_band = vs_analyzer_get_signal(&sf->tap.analyzer, &sf->tap.current_frame,
								 VS_SIG_CUSTOM_HZ, sf->custom_low_hz,
								 sf->custom_high_hz, sf->custom_mode);
		sf->custom_band_stale = false;
	}

	if (vs_fader_bridge_should_shader_passthrough(sf->panic_passthrough, sf->effect != NULL)) {
		obs_source_skip_video_filter(sf->context);
		return;
	}

	float faders[VS_FADER_SLOT_COUNT];
	vs_fader_bridge_get_slots(faders);
	const bool fadester_loaded = vs_fader_bridge_is_midi_fadester_loaded();
	if (!sf->override_entire_effect && effective_mix_scale(sf, faders, fadester_loaded) <= 1e-4f) {
		sf->feedback_seeded = false;
		obs_source_skip_video_filter(sf->context);
		return;
	}

	obs_source_t *target = obs_filter_get_target(sf->context);
	if (!target) {
		obs_source_skip_video_filter(sf->context);
		return;
	}

	const uint32_t cx = obs_source_get_base_width(target);
	const uint32_t cy = obs_source_get_base_height(target);
	if (cx == 0 || cy == 0) {
		obs_source_skip_video_filter(sf->context);
		return;
	}

	const enum gs_color_space preferred_spaces[] = {
		GS_CS_SRGB,
		GS_CS_SRGB_16F,
		GS_CS_709_EXTENDED,
	};
	const enum gs_color_space source_space = obs_source_get_color_space(
		target, sizeof(preferred_spaces) / sizeof(preferred_spaces[0]), preferred_spaces);

	if (sf->uses_feedback) {
		render_feedback_pipeline(sf, target, cx, cy, source_space, faders, fadester_loaded);
		return;
	}

	const enum gs_color_format format = gs_get_format_from_space(source_space);
	if (!obs_source_process_filter_begin_with_color_space(sf->context, format, source_space,
							      OBS_NO_DIRECT_RENDERING)) {
		return;
	}

	bind_all_shader_uniforms(sf, cx, cy, faders, fadester_loaded);

	/* Premultiplied alpha blend around obs_source_process_filter_tech_end (R-SHD-5):
	 * obs_source_process_filter_begin_with_color_space renders the upstream source into its internal
	 * texrender with premultiplied alpha. Under OBS's default GS_BLEND_SRCALPHA blend state, a shader
	 * outputting premultiplied RGBA (e.g. 50% opacity) would be multiplied by alpha a second time (25%). */
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	obs_source_process_filter_tech_end(sf->context, sf->effect, cx, cy, "Draw");
	gs_blend_state_pop();
}

static enum gs_color_space shader_filter_get_color_space(void *data, size_t count,
							 const enum gs_color_space *preferred_spaces)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	obs_source_t *target = obs_filter_get_target(sf->context);
	if (!target)
		return GS_CS_SRGB;

	const enum gs_color_space filter_spaces[] = {
		GS_CS_SRGB,
		GS_CS_SRGB_16F,
		GS_CS_709_EXTENDED,
	};
	const enum gs_color_space source_space =
		obs_source_get_color_space(target, sizeof(filter_spaces) / sizeof(filter_spaces[0]), filter_spaces);

	for (size_t i = 0; i < count; i++) {
		if (preferred_spaces[i] == source_space)
			return source_space;
	}
	return GS_CS_SRGB;
}

static bool on_preset_changed(obs_properties_t *props, obs_property_t *property, obs_data_t *settings)
{
	(void)property;
	const char *preset = obs_data_get_string(settings, S_PRESET_SHADER);
	const bool is_file = (preset && strcmp(preset, PRESET_CUSTOM_FILE) == 0);
	const bool is_text = (preset && strcmp(preset, PRESET_CUSTOM_TEXT) == 0);

	obs_property_set_visible(obs_properties_get(props, S_SHADER_FILE_PATH), is_file);
	obs_property_set_visible(obs_properties_get(props, S_SHADER_TEXT), is_text);
	obs_property_set_visible(obs_properties_get(props, S_CUSTOM_FLASH_NOTICE), is_file || is_text);
	obs_property_set_visible(obs_properties_get(props, S_OVERRIDE_EFFECT), is_file || is_text);
	/* a built-in effect has nothing to reload */
	obs_property_set_visible(obs_properties_get(props, S_RELOAD_SHADER), is_file || is_text);
	return true;
}

static void populate_shader_fader_slot_list(obs_property_t *list, bool fadester_loaded, const char *none_label)
{
	if (!list)
		return;
	obs_property_list_add_int(list, none_label, VS_FADER_SLOT_NONE);

	const char *not_loaded_text = obs_module_text("Modulator.MidiFadesterNotLoaded");
	static const char *const k_fader_locale_keys[VS_FADER_SLOT_COUNT] = {
		"Signal.FaderCrossfader", "Signal.Fader1",   "Signal.Fader2",   "Signal.Fader3",   "Signal.Fader4",
		"Signal.Fader5",          "Signal.Fader6",   "Signal.Fader7",   "Signal.Fader8",   "Signal.FaderMaster",
		"Signal.FaderFx1",        "Signal.FaderFx2", "Signal.FaderFx3", "Signal.FaderFx4", "Signal.FaderFx5",
		"Signal.FaderFx6",        "Signal.FaderFx7", "Signal.FaderFx8",
	};
	char label[160];
	for (int i = 0; i < VS_FADER_SLOT_COUNT; i++) {
		const char *base = obs_module_text(k_fader_locale_keys[i]);
		if (fadester_loaded) {
			obs_property_list_add_int(list, base, i);
		} else {
			snprintf(label, sizeof(label), "%s - %s", base, not_loaded_text);
			obs_property_list_add_int(list, label, i);
		}
	}
}

/* True when any Fadester binding is stored, so the Fader Control group must stay visible even when
 * Midi Fadester is not loaded (the user may need to inspect or clear it). */
static bool shader_fader_bindings_stored(obs_data_t *settings)
{
	if (obs_data_get_int(settings, S_MIX_FADER_SLOT) != VS_FADER_SLOT_NONE ||
	    obs_data_get_int(settings, S_REACTIVITY_FADER_SLOT) != VS_FADER_SLOT_NONE)
		return true;
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		char key[64];
		param_fader_key(key, sizeof(key), k, "target");
		if (obs_data_get_string(settings, key)[0] != '\0')
			return true;
		param_fader_key(key, sizeof(key), k, "slot");
		if (obs_data_get_int(settings, key) != VS_FADER_SLOT_NONE)
			return true;
	}
	return false;
}

static void refresh_shader_fader_props_visibility(obs_properties_t *props, obs_data_t *settings, bool has_bindable)
{
	if (!props || !settings)
		return;

	const char *preset = obs_data_get_string(settings, S_PRESET_SHADER);
	const bool is_custom = strcmp(preset, PRESET_CUSTOM_FILE) == 0 || strcmp(preset, PRESET_CUSTOM_TEXT) == 0;
	const bool show_mix_react = !(is_custom && obs_data_get_bool(settings, S_OVERRIDE_EFFECT));
	const bool fadester_loaded = vs_fader_bridge_is_midi_fadester_loaded();
	/* Without Midi Fadester and without stored bindings, the group shrinks to one explanatory row. */
	const bool collapsed = !fadester_loaded && !shader_fader_bindings_stored(settings);
	obs_property_set_visible(obs_properties_get(props, S_FADER_NOT_LOADED), collapsed);
	obs_property_set_visible(obs_properties_get(props, S_EFFECT_MIX), show_mix_react);
	obs_property_set_visible(obs_properties_get(props, S_AUDIO_REACTIVITY), show_mix_react);

	const char *slot_keys[] = {S_MIX_FADER_SLOT, S_REACTIVITY_FADER_SLOT};
	const char *slider_keys[] = {S_EFFECT_MIX, S_AUDIO_REACTIVITY};
	const char *status_keys[] = {S_MIX_FADER_STATUS, S_REACTIVITY_FADER_STATUS};
	/* key and English pairs spelled out, so check-locale-keys sees each one */
	const char *fixed_text[] = {
		vs_text_format("Shader.MixFader.StatusFixed", "Effect mix follows the Effect Mix slider (%.0f%%)."),
		vs_text_format("Shader.ReactivityFader.StatusFixed",
			       "Audio reactivity follows the Audio Reactivity slider (%.0f%%)."),
	};
	const char *mapped_text[] = {
		vs_text_format("Shader.MixFader.StatusMapped", "%s scales Effect Mix: 0%% dry to %.0f%% wet."),
		vs_text_format("Shader.ReactivityFader.StatusMapped",
			       "%s scales Audio Reactivity: 0%% calm to %.0f%% response."),
	};
	const char *unloaded_text[] = {
		vs_text_format("Shader.MixFader.StatusNotLoaded",
			       "%s is assigned, but Midi Fadester is not loaded: using the Effect Mix slider (%.0f%%)."),
		vs_text_format(
			"Shader.ReactivityFader.StatusNotLoaded",
			"%s is assigned, but Midi Fadester is not loaded: using the Audio Reactivity slider (%.0f%%)."),
	};
	char summary[768];
	for (size_t i = 0; i < 2; i++) {
		obs_property_t *list = obs_properties_get(props, slot_keys[i]);
		const long long slot = obs_data_get_int(settings, slot_keys[i]);
		const char *label = vs_property_int_choice_name(list, slot);
		const double slider_pct = obs_data_get_double(settings, slider_keys[i]);
		if (slot >= 0 && slot < VS_FADER_SLOT_COUNT && label && fadester_loaded)
			snprintf(summary, sizeof(summary), mapped_text[i], label, slider_pct);
		else if (slot >= 0 && slot < VS_FADER_SLOT_COUNT && label)
			snprintf(summary, sizeof(summary), unloaded_text[i], label, slider_pct);
		else
			snprintf(summary, sizeof(summary), fixed_text[i], slider_pct);
		obs_property_t *status = obs_properties_get(props, status_keys[i]);
		vs_property_info_set_text(status, summary);
		obs_property_set_visible(list, show_mix_react && !collapsed);
		obs_property_set_visible(status, show_mix_react && !collapsed);
	}

	bool earlier_selected = false;
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		char kt[64], ks[64], kmin[64], kmax[64], kstatus[64], kreset[64];
		param_fader_key(kt, sizeof(kt), k, "target");
		param_fader_key(ks, sizeof(ks), k, "slot");
		param_fader_key(kmin, sizeof(kmin), k, "min");
		param_fader_key(kmax, sizeof(kmax), k, "max");
		param_fader_key(kstatus, sizeof(kstatus), k, "status");
		param_fader_key(kreset, sizeof(kreset), k, "reset");
		const char *target = obs_data_get_string(settings, kt);
		const bool selected = target[0] != '\0';
		const bool visible = !collapsed && (has_bindable || selected) &&
				     (k == 0 || earlier_selected || selected);
		obs_property_t *target_list = obs_properties_get(props, kt);
		const char *target_label = vs_property_string_choice_name(target_list, target);
		for (size_t opt = 0; opt < obs_property_list_item_count(target_list); opt++) {
			const char *candidate = obs_property_list_item_string(target_list, opt);
			bool duplicate = false;
			for (int prev = 0; prev < k && candidate && candidate[0]; prev++) {
				char prev_key[64];
				param_fader_key(prev_key, sizeof(prev_key), prev, "target");
				if (strcmp(candidate, obs_data_get_string(settings, prev_key)) == 0)
					duplicate = true;
			}
			obs_property_list_item_disable(target_list, opt, duplicate);
		}
		const long long slot = obs_data_get_int(settings, ks);
		const char *slot_label = vs_property_int_choice_name(obs_properties_get(props, ks), slot);
		if (!selected)
			snprintf(summary, sizeof(summary), "%s", obs_module_text("Shader.ParamFader.StatusEmpty"));
		else if (!target_label)
			snprintf(
				summary, sizeof(summary),
				vs_text_format(
					"Shader.ParamFader.StatusMissing",
					"Parameter unavailable in this shader: %s. Select another target or clear this assignment."),
				target);
		else if (slot < 0 || slot >= VS_FADER_SLOT_COUNT || !slot_label)
			snprintf(summary, sizeof(summary),
				 vs_text_format("Shader.ParamFader.StatusSlider", "%s: using the shader slider value."),
				 target_label);
		else if (!fadester_loaded)
			snprintf(
				summary, sizeof(summary),
				vs_text_format(
					"Shader.ParamFader.StatusNotLoaded",
					"%s -> %s is assigned, but Midi Fadester is not loaded: using the shader slider value."),
				slot_label, target_label);
		else
			snprintf(summary, sizeof(summary),
				 vs_text_format("Shader.ParamFader.StatusMapped", "%s -> %s: %.4g to %.4g."),
				 slot_label, target_label, obs_data_get_double(settings, kmin),
				 obs_data_get_double(settings, kmax));
		vs_property_info_set_text(obs_properties_get(props, kstatus), summary);
		obs_property_set_visible(target_list, visible);
		obs_property_set_visible(obs_properties_get(props, ks), visible && selected);
		obs_property_set_visible(obs_properties_get(props, kmin), visible && selected);
		obs_property_set_visible(obs_properties_get(props, kmax), visible && selected);
		obs_property_set_visible(obs_properties_get(props, kstatus), visible);
		obs_property_set_visible(obs_properties_get(props, kreset), visible);
		obs_property_set_enabled(obs_properties_get(props, kreset),
					 selected || slot != VS_FADER_SLOT_NONE ||
						 obs_data_has_user_value(settings, kmin) ||
						 obs_data_has_user_value(settings, kmax));
		earlier_selected = earlier_selected || selected;
	}
	obs_property_set_visible(obs_properties_get(props, "vs_shader_fader_ownership"),
				 !collapsed && (has_bindable || earlier_selected));
}

static void normalize_shader_fader_targets_for_ui(obs_data_t *settings)
{
	/* VIDEO source updates run on the next tick. Mirror the existing first-target
	 * ownership rule now so this UI refresh cannot show a soon-to-be-cleared binding. */
	char earlier_targets[VS_SHADER_PARAM_FADER_SLOTS][64] = {{0}};
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		char key[64];
		param_fader_key(key, sizeof(key), k, "target");
		const char *target = obs_data_get_string(settings, key);
		for (int prev = 0; target[0] && prev < k; prev++) {
			if (strcmp(target, earlier_targets[prev]) != 0)
				continue;
			obs_data_set_string(settings, key, "");
			param_fader_key(key, sizeof(key), k, "seeded");
			obs_data_set_string(settings, key, "");
			target = "";
			break;
		}
		snprintf(earlier_targets[k], sizeof(earlier_targets[k]), "%s", target);
	}
}

static void refresh_shader_more_visibility(struct vs_shader_filter *sf, obs_properties_t *props, obs_data_t *settings);

static bool on_shader_param_fader_changed(void *priv, obs_properties_t *props, obs_property_t *property,
					  obs_data_t *settings)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)priv;
	if (!props || !settings)
		return false;

	bool has_bindable = false;
	const char *prop_name = property ? obs_property_name(property) : NULL;
	for (int k = 0; prop_name && k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		char key[64];
		param_fader_key(key, sizeof(key), k, "target");
		if (strcmp(prop_name, key) == 0) {
			normalize_shader_fader_targets_for_ui(settings);
			break;
		}
	}

	if (sf) {
		obs_enter_graphics();
		for (size_t i = 0; i < sf->parsed.param_count; i++) {
			if (is_fader_bindable_shader_param(&sf->parsed.params[i])) {
				has_bindable = true;
				break;
			}
		}
		for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
			char k_target[64];
			param_fader_key(k_target, sizeof(k_target), k, "target");
			if (!prop_name || strcmp(prop_name, k_target) != 0)
				continue;
			char k_min[64], k_max[64], k_seed[64];
			param_fader_key(k_min, sizeof(k_min), k, "min");
			param_fader_key(k_max, sizeof(k_max), k, "max");
			param_fader_key(k_seed, sizeof(k_seed), k, "seeded");
			const char *target = obs_data_get_string(settings, prop_name);
			if (target && target[0] != '\0') {
				char seed_id[220];
				snprintf(seed_id, sizeof(seed_id), "%s::%s", sf->preset_shader, target);
				const char *prev_seed = obs_data_get_string(settings, k_seed);
				if (!prev_seed || strcmp(prev_seed, seed_id) != 0) {
					struct vs_shader_param_info pinfo;
					if (find_bindable_shader_param_locked(sf, target, &pinfo)) {
						obs_data_set_default_double(settings, k_min, pinfo.min_val);
						obs_data_set_default_double(settings, k_max, pinfo.max_val);
						obs_data_set_string(settings, k_seed, seed_id);
					}
				}
			} else {
				obs_data_set_string(settings, k_seed, "");
			}
		}
		obs_leave_graphics();
	}

	refresh_shader_fader_props_visibility(props, settings, has_bindable);
	refresh_shader_more_visibility(sf, props, settings);
	return true;
}

/* True when the effect in use reads the Custom Band (or none is compiled yet). */
static bool shader_shows_custom_band(struct vs_shader_filter *sf)
{
	if (!sf)
		return true;
	obs_enter_graphics();
	const bool show = !sf->effect || sf->p_audio_custom_band != NULL;
	obs_leave_graphics();
	return show;
}

/* What waits behind "More settings" (U1-15): the three Custom Band controls and the Fader Control group. A Custom Band
 * that is not at a new filter's values, and a group that holds a fader assignment, are never hidden, so nothing that
 * acts is out of sight. Reload shows for a custom shader only. UI thread. */
static void refresh_shader_more_visibility(struct vs_shader_filter *sf, obs_properties_t *props, obs_data_t *settings)
{
	if (!props || !settings)
		return;
	const char *preset = obs_data_get_string(settings, S_PRESET_SHADER);
	const bool is_custom = strcmp(preset, PRESET_CUSTOM_FILE) == 0 || strcmp(preset, PRESET_CUSTOM_TEXT) == 0;
	const bool more = obs_data_get_bool(settings, S_SHOW_MORE);
	/* a band the user set is acting on the effect: it is never out of sight (as the Fader Control group below) */
	const bool band_in_use = vs_shader_custom_band_in_use(obs_data_get_double(settings, S_CUSTOM_LOW_HZ),
							      obs_data_get_double(settings, S_CUSTOM_HIGH_HZ),
							      obs_data_get_int(settings, S_CUSTOM_MODE));
	const bool band = (more || band_in_use) && shader_shows_custom_band(sf);
	obs_property_set_visible(obs_properties_get(props, S_CUSTOM_LOW_HZ), band);
	obs_property_set_visible(obs_properties_get(props, S_CUSTOM_HIGH_HZ), band);
	obs_property_set_visible(obs_properties_get(props, S_CUSTOM_MODE), band);
	obs_property_set_visible(obs_properties_get(props, S_RELOAD_SHADER), is_custom);
	obs_property_set_visible(obs_properties_get(props, S_FADER_GROUP),
				 more || shader_fader_bindings_stored(settings));
}

static bool on_shader_more_changed(void *priv, obs_properties_t *props, obs_property_t *property, obs_data_t *settings)
{
	(void)property;
	refresh_shader_more_visibility((struct vs_shader_filter *)priv, props, settings);
	return true;
}

static bool on_shader_fader_reset_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (!sf || !sf->context || !property)
		return false;
	const char *name = obs_property_name(property);
	obs_data_t *settings = obs_source_get_settings(sf->context);
	if (!settings)
		return false;
	/* Only a parameter fader has a Clear button: it also forgets the parameter and its range. The Effect Mix and
	 * Audio Reactivity faders are cleared by choosing (None) in their lists, which did the same as their buttons
	 * (U1-15). */
	bool reset = false;
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		char key[64];
		param_fader_key(key, sizeof(key), k, "reset");
		if (strcmp(name, key) != 0)
			continue;
		param_fader_key(key, sizeof(key), k, "target");
		obs_data_set_string(settings, key, "");
		param_fader_key(key, sizeof(key), k, "slot");
		obs_data_set_int(settings, key, VS_FADER_SLOT_NONE);
		param_fader_key(key, sizeof(key), k, "min");
		obs_data_unset_user_value(settings, key);
		param_fader_key(key, sizeof(key), k, "max");
		obs_data_unset_user_value(settings, key);
		param_fader_key(key, sizeof(key), k, "seeded");
		obs_data_set_string(settings, key, "");
		reset = true;
		break;
	}
	if (reset) {
		obs_source_update(sf->context, settings);
		on_shader_param_fader_changed(sf, props, NULL, settings);
	}
	obs_data_release(settings);
	return reset;
}

static bool on_reload_shader_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	(void)props;
	(void)property;
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (!sf)
		return false;

	/* This runs on the UI thread, while the graphics thread's update may be replacing shader_text, the preset and
	 * the file path. Only the graphics thread compiles: the request makes the next update compile, and that update
	 * rebuilds Properties afterwards, so there is nothing to refresh yet. */
	os_atomic_set_bool(&sf->reload_requested, true);
	obs_source_update(sf->context, NULL);
	return false;
}

/* A built-in preset's parameter text from the locale files (R-I18N-1): the key is ShaderParam.<shader file name without
 * .shader>.<uniform name><suffix>, with the suffix "" for the label, ".Tooltip" or ".Option<N>". A custom shader, or a
 * key no locale file has, keeps the shader's own text. */
static const char *shader_param_text(const char *preset, const char *param_name, const char *suffix,
				     const char *shader_text)
{
	const char *ext = strrchr(preset, '.');
	if (!ext || strcmp(ext, ".shader") != 0 || strcmp(preset, PRESET_CUSTOM_FILE) == 0 ||
	    strcmp(preset, PRESET_CUSTOM_TEXT) == 0)
		return shader_text;
	char key[320];
	snprintf(key, sizeof(key), "ShaderParam.%.*s.%s%s", (int)(ext - preset), preset, param_name, suffix);
	const char *text = NULL;
	return obs_module_get_string(key, &text) && text ? text : shader_text;
}

/* A file dialog filter's name: the characters Qt's filter syntax gives a meaning to become spaces */
static void append_filter_name(struct dstr *out, const char *name)
{
	for (const char *c = name; *c; c++) {
		const char ch = strchr("();*", *c) ? ' ' : *c;
		dstr_ncat(out, &ch, 1);
	}
}

static obs_properties_t *shader_filter_get_properties(void *data)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	obs_properties_t *props = obs_properties_create();

	/* Panel order: Panic's row while it is on, tap status row, Shader Source, Shader Parameters, the Panic hotkey hint,
	 * Fader Control, then the audio analysis group last so a new user meets the effect before the DSP plumbing. */
	vs_properties_add_panic_status(props, vs_fader_bridge_is_panic_active());
	vs_audio_tap_add_status_property_for_source(props, sf ? sf->context : NULL);

	/* Snapshot shader compiler state under graphics lock without holding the lock across OBS property creation */
	char compile_err_snap[1024] = {0};
	char preset_snap[128] = {0};
	bool has_effect = false;
	bool override_effect = false;
	bool uses_custom_band = true;
	bool has_flash_limit = false;
	size_t param_count = 0u;
	struct vs_shader_param_info *params_snap = NULL;
	/* the file dialogs' filters: translated names, fixed patterns (a name cannot break Qt's filter syntax) */
	struct dstr shader_filter = {0};
	struct dstr image_filter = {0};
	append_filter_name(&shader_filter, obs_module_text("Shader.FileFilter.Shaders"));
	dstr_cat(&shader_filter, " (*.shader *.effect *.hlsl);;");
	append_filter_name(&shader_filter, obs_module_text("Shader.FileFilter.All"));
	dstr_cat(&shader_filter, " (*.*)");
	append_filter_name(&image_filter, obs_module_text("Shader.FileFilter.Images"));
	dstr_cat(&image_filter, " (*.png *.jpg *.jpeg *.gif *.bmp *.tga *.webp)");

	if (sf) {
		obs_enter_graphics();
		snprintf(compile_err_snap, sizeof(compile_err_snap), "%s", sf->compile_error);
		snprintf(preset_snap, sizeof(preset_snap), "%s", sf->preset_shader);
		has_effect = (sf->effect != NULL);
		override_effect = sf->override_entire_effect;
		uses_custom_band = (sf->p_audio_custom_band != NULL);
		/* only a built-in preset is known to draw its flashes through the limiter (R-SHD-3 (8)) */
		has_flash_limit = sf->flash_rate_param >= 0 && strcmp(sf->preset_shader, PRESET_CUSTOM_FILE) != 0 &&
				  strcmp(sf->preset_shader, PRESET_CUSTOM_TEXT) != 0;
		param_count = sf->parsed.param_count;
		if (param_count > 0u) {
			params_snap = (struct vs_shader_param_info *)bzalloc(sizeof(*params_snap) * param_count);
			if (params_snap)
				memcpy(params_snap, sf->parsed.params, sizeof(*params_snap) * param_count);
			else
				param_count = 0u;
		}
		obs_leave_graphics();
	}

	/* 2. Shader selection & Custom Hz Window group */
	obs_properties_t *sh_grp = obs_properties_create();
	obs_property_t *p_preset = obs_properties_add_list(sh_grp, S_PRESET_SHADER, obs_module_text("Shader.Preset"),
							   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.SpectralAura"),
				     "fft-spectral-aura.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.WaveWarpGlitch"),
				     "fft-wave-warp-glitch.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.ChromaticPrismBloom"),
				     "fft-chromatic-prism-bloom.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.VisualizerOverlay"),
				     "fft-visualizer-overlay.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.ZoomPulse"), "fft-zoom-pulse.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.Kaleidoscope"),
				     "fft-kaleidoscope.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.FeedbackTrails"),
				     "fft-feedback-trails.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.StrobeFlash"), "fft-strobe-flash.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.MirrorSplit"), "fft-mirror-split.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.HexPulseLattice"),
				     "fft-hex-pulse-lattice.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.PolygonTunnel"),
				     "fft-polygon-tunnel.shader");
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.CustomFile"), PRESET_CUSTOM_FILE);
	obs_property_list_add_string(p_preset, obs_module_text("Shader.Preset.CustomText"), PRESET_CUSTOM_TEXT);
	obs_property_set_modified_callback(p_preset, on_preset_changed);

	const bool is_file = (strcmp(preset_snap, PRESET_CUSTOM_FILE) == 0);
	const bool is_text = (strcmp(preset_snap, PRESET_CUSTOM_TEXT) == 0);

	obs_property_t *p_path = obs_properties_add_path(sh_grp, S_SHADER_FILE_PATH, obs_module_text("Shader.FilePath"),
							 OBS_PATH_FILE, shader_filter.array, NULL);
	obs_property_set_visible(p_path, is_file);

	obs_property_t *p_text =
		obs_properties_add_text(sh_grp, S_SHADER_TEXT, obs_module_text("Shader.Text"), OBS_TEXT_MULTILINE);
	obs_property_set_visible(p_text, is_text);

	obs_property_t *p_custom_notice =
		vs_properties_add_info(sh_grp, S_CUSTOM_FLASH_NOTICE, obs_module_text("Shader.CustomFlashNotice"));
	obs_property_set_visible(p_custom_notice, is_file || is_text);

	obs_property_t *p_ov =
		obs_properties_add_bool(sh_grp, S_OVERRIDE_EFFECT, obs_module_text("Shader.OverrideEffect"));
	obs_property_set_visible(p_ov, is_file || is_text);

	obs_properties_add_button2(sh_grp, S_RELOAD_SHADER, obs_module_text("Shader.Reload"), on_reload_shader_clicked,
				   sf);

	if (sf && compile_err_snap[0] != '\0') {
		obs_property_t *err_prop = obs_properties_add_text(
			sh_grp, S_COMPILE_STATUS, obs_module_text("Shader.CompileStatus"), OBS_TEXT_INFO);
		obs_property_text_set_info_type(err_prop, OBS_TEXT_INFO_ERROR);
		obs_data_t *settings = obs_source_get_settings(sf->context);
		obs_data_set_string(settings, S_COMPILE_STATUS, compile_err_snap);
		obs_data_release(settings);
	}

	obs_property_t *p_emix = obs_properties_add_float_slider(sh_grp, S_EFFECT_MIX,
								 obs_module_text("Shader.EffectMix"), 0.0, 100.0, 1.0);
	obs_property_float_set_suffix(p_emix, "%");
	obs_property_set_long_description(p_emix, obs_module_text("Shader.EffectMix.Tooltip"));
	obs_property_set_visible(p_emix, !override_effect);
	obs_property_set_modified_callback2(p_emix, on_shader_param_fader_changed, sf);

	obs_property_t *p_areact = obs_properties_add_float_slider(
		sh_grp, S_AUDIO_REACTIVITY, obs_module_text("Shader.AudioReactivity"), 0.0, 100.0, 1.0);
	obs_property_float_set_suffix(p_areact, "%");
	obs_property_set_long_description(p_areact, obs_module_text("Shader.AudioReactivity.Tooltip"));
	obs_property_set_visible(p_areact, !override_effect);
	obs_property_set_modified_callback2(p_areact, on_shader_param_fader_changed, sf);

	const bool show_custom_band = (!has_effect || uses_custom_band);

	obs_property_t *p_low = obs_properties_add_float_slider(
		sh_grp, S_CUSTOM_LOW_HZ, obs_module_text("Shader.CustomLowHz"), 20.0, 20000.0, 5.0);
	obs_property_float_set_suffix(p_low, " Hz");
	obs_property_set_visible(p_low, show_custom_band);

	obs_property_t *p_high = obs_properties_add_float_slider(
		sh_grp, S_CUSTOM_HIGH_HZ, obs_module_text("Shader.CustomHighHz"), 20.0, 20000.0, 5.0);
	obs_property_float_set_suffix(p_high, " Hz");
	obs_property_set_visible(p_high, show_custom_band);

	obs_property_t *p_cmode = obs_properties_add_list(sh_grp, S_CUSTOM_MODE, obs_module_text("Shader.CustomMode"),
							  OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p_cmode, obs_module_text("Modulator.CustomMode.Average"),
				  (long long)VS_HZ_MODE_AVERAGE);
	obs_property_list_add_int(p_cmode, obs_module_text("Modulator.CustomMode.Peak"), (long long)VS_HZ_MODE_PEAK);
	obs_property_list_add_int(p_cmode, obs_module_text("Modulator.CustomMode.Flux"), (long long)VS_HZ_MODE_FLUX);
	obs_property_set_visible(p_cmode, show_custom_band);

	obs_properties_add_group(props, "vs_shader_source_group", obs_module_text("Shader.Group"), OBS_GROUP_NORMAL,
				 sh_grp);

	/* 3. Dynamic User Uniform Parameters (R-UP-4) */
	if (param_count > 0u && params_snap) {
		obs_properties_t *u_grp = obs_properties_create();
		for (size_t i = 0; i < param_count; i++) {
			const struct vs_shader_param_info *info = &params_snap[i];
			const bool is_scroller = (strcmp(info->widget_type, "scroller") == 0 ||
						  strcmp(info->widget_type, "spinbox") == 0);
			const bool is_select = (info->option_count > 0u) && (strcmp(info->widget_type, "select") == 0 ||
									     strcmp(info->widget_type, "list") == 0);
			const char *label = shader_param_text(preset_snap, info->name, "", info->label);
			obs_property_t *up = NULL;
			if (info->type == VS_SHADER_PARAM_FLOAT) {
				if (is_scroller) {
					up = obs_properties_add_float(u_grp, info->name, label, info->min_val,
								      info->max_val, info->step_val);
				} else {
					up = obs_properties_add_float_slider(u_grp, info->name, label, info->min_val,
									     info->max_val, info->step_val);
				}
			} else if (info->type == VS_SHADER_PARAM_INT) {
				const int step = info->step_val >= 1.0 ? (int)info->step_val : 1;
				if (is_select) {
					up = obs_properties_add_list(u_grp, info->name, label, OBS_COMBO_TYPE_LIST,
								     OBS_COMBO_FORMAT_INT);
					for (size_t opt_i = 0; opt_i < info->option_count; opt_i++) {
						char suffix[32];
						snprintf(suffix, sizeof(suffix), ".Option%zu", opt_i);
						const char *lbl =
							info->option_labels[opt_i][0] != '\0'
								? shader_param_text(preset_snap, info->name, suffix,
										    info->option_labels[opt_i])
								: info->name;
						obs_property_list_add_int(up, lbl,
									  (long long)info->option_values[opt_i]);
					}
				} else if (is_scroller) {
					up = obs_properties_add_int(u_grp, info->name, label, (int)info->min_val,
								    (int)info->max_val, step);
				} else {
					up = obs_properties_add_int_slider(u_grp, info->name, label, (int)info->min_val,
									   (int)info->max_val, step);
				}
			} else if (info->type == VS_SHADER_PARAM_BOOL) {
				up = obs_properties_add_bool(u_grp, info->name, label);
			} else if (info->type == VS_SHADER_PARAM_COLOR) {
				up = obs_properties_add_color_alpha(u_grp, info->name, label);
			} else if (info->type == VS_SHADER_PARAM_TEXTURE) {
				up = obs_properties_add_path(u_grp, info->name, label, OBS_PATH_FILE,
							     image_filter.array, NULL);
			}
			if (up && info->tooltip[0] != '\0') {
				obs_property_set_long_description(up, shader_param_text(preset_snap, info->name,
											".Tooltip", info->tooltip));
			}
			/* The flash limiter says that it limits, under its rate slider. The text names the cap, not the
			 * slider's value, so it stays true while the slider moves without rebuilding Properties. */
			if (up && has_flash_limit && strcmp(info->name, FLASH_RATE_PARAM) == 0) {
				char limit[512];
				snprintf(
					limit, sizeof(limit),
					vs_text_format(
						"Shader.FlashLimit",
						"Safety limit: at most %.3g flashes per second, or fewer with a lower Maximum Flash Rate (Hz). Faster hits are skipped."),
					VS_FLASH_RATE_MAX_HZ);
				vs_properties_add_info(u_grp, S_FLASH_LIMIT_STATUS, limit);
			}
		}
		obs_properties_add_group(props, "vs_shader_params_group", obs_module_text("Shader.ParamsGroup"),
					 OBS_GROUP_NORMAL, u_grp);
	}

	/* The Panic and Restore hotkeys have no key until the user sets one, and no other place in OBS names them */
	vs_properties_add_info(props, S_PANIC_HINT, obs_module_text("Shader.PanicHint"));

	/* the rest waits behind this (off when the filter is new) */
	obs_property_t *p_more = obs_properties_add_bool(props, S_SHOW_MORE, obs_module_text("VisualSidechain.More"));
	obs_property_set_modified_callback2(p_more, on_shader_more_changed, sf);

	/* 4. Fader Control (Midi & Stream Deck Fadester) */
	vs_fader_bridge_poll_once();
	const bool fadester_loaded = vs_fader_bridge_is_midi_fadester_loaded();

	obs_properties_t *f_grp = obs_properties_create();
	vs_properties_add_info(f_grp, S_FADER_NOT_LOADED, obs_module_text("Shader.FaderGroup.NotLoaded"));
	obs_property_t *p_mix = obs_properties_add_list(f_grp, S_MIX_FADER_SLOT, obs_module_text("Shader.MixFader"),
							OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	populate_shader_fader_slot_list(p_mix, fadester_loaded, obs_module_text("Shader.MixFader.None"));
	obs_property_set_long_description(p_mix, obs_module_text("Shader.MixFader.Tooltip"));
	obs_property_set_visible(p_mix, !override_effect);
	obs_property_set_modified_callback2(p_mix, on_shader_param_fader_changed, sf);
	vs_properties_add_info(f_grp, S_MIX_FADER_STATUS, "");

	obs_property_t *p_react = obs_properties_add_list(f_grp, S_REACTIVITY_FADER_SLOT,
							  obs_module_text("Shader.ReactivityFader"),
							  OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	populate_shader_fader_slot_list(p_react, fadester_loaded, obs_module_text("Shader.ReactivityFader.None"));
	obs_property_set_long_description(p_react, obs_module_text("Shader.ReactivityFader.Tooltip"));
	obs_property_set_visible(p_react, !override_effect);
	obs_property_set_modified_callback2(p_react, on_shader_param_fader_changed, sf);
	vs_properties_add_info(f_grp, S_REACTIVITY_FADER_STATUS, "");
	vs_properties_add_info(f_grp, "vs_shader_fader_ownership", obs_module_text("Shader.ParamFader.Ownership"));

	bool has_bindable_params = false;
	for (size_t i = 0; i < param_count; i++) {
		if (is_fader_bindable_shader_param(&params_snap[i])) {
			has_bindable_params = true;
			break;
		}
	}

	static const char *const k_pf_target_keys[VS_SHADER_PARAM_FADER_SLOTS] = {
		"Shader.ParamFader1.Target",
		"Shader.ParamFader2.Target",
	};
	static const char *const k_pf_slot_keys[VS_SHADER_PARAM_FADER_SLOTS] = {
		"Shader.ParamFader1.Slot",
		"Shader.ParamFader2.Slot",
	};
	static const char *const k_pf_min_keys[VS_SHADER_PARAM_FADER_SLOTS] = {
		"Shader.ParamFader1.Min",
		"Shader.ParamFader2.Min",
	};
	static const char *const k_pf_max_keys[VS_SHADER_PARAM_FADER_SLOTS] = {
		"Shader.ParamFader1.Max",
		"Shader.ParamFader2.Max",
	};

	char key[64];
	char opt_label[512]; /* a translated label can take three bytes a character */
	for (int k = 0; k < VS_SHADER_PARAM_FADER_SLOTS; k++) {
		param_fader_key(key, sizeof(key), k, "target");
		obs_property_t *p_pt = obs_properties_add_list(f_grp, key, obs_module_text(k_pf_target_keys[k]),
							       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p_pt, obs_module_text("Shader.ParamFader.TargetNone"), "");
		for (size_t i = 0; i < param_count; i++) {
			const struct vs_shader_param_info *info = &params_snap[i];
			if (!is_fader_bindable_shader_param(info))
				continue;
			const char *label = shader_param_text(preset_snap, info->name, "", info->label);
			if (label[0] != '\0' && strcmp(label, info->name) != 0)
				snprintf(opt_label, sizeof(opt_label), "%s (%s)", label, info->name);
			else
				snprintf(opt_label, sizeof(opt_label), "%s", info->name);
			obs_property_list_add_string(p_pt, opt_label, info->name);
		}
		obs_property_set_modified_callback2(p_pt, on_shader_param_fader_changed, sf);

		param_fader_key(key, sizeof(key), k, "slot");
		obs_property_t *p_ps = obs_properties_add_list(f_grp, key, obs_module_text(k_pf_slot_keys[k]),
							       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
		populate_shader_fader_slot_list(p_ps, fadester_loaded, obs_module_text("Shader.ParamFader.SlotNone"));
		obs_property_set_modified_callback2(p_ps, on_shader_param_fader_changed, sf);

		param_fader_key(key, sizeof(key), k, "min");
		obs_property_t *p_min = obs_properties_add_float(f_grp, key, obs_module_text(k_pf_min_keys[k]),
								 -100000.0, 100000.0, 0.01);
		obs_property_set_modified_callback2(p_min, on_shader_param_fader_changed, sf);

		param_fader_key(key, sizeof(key), k, "max");
		obs_property_t *p_max = obs_properties_add_float(f_grp, key, obs_module_text(k_pf_max_keys[k]),
								 -100000.0, 100000.0, 0.01);
		obs_property_set_modified_callback2(p_max, on_shader_param_fader_changed, sf);
		param_fader_key(key, sizeof(key), k, "status");
		vs_properties_add_info(f_grp, key, "");
		param_fader_key(key, sizeof(key), k, "reset");
		obs_properties_add_button2(f_grp, key, obs_module_text("Shader.ParamFader.Reset"),
					   on_shader_fader_reset_clicked, sf);
	}

	obs_properties_add_group(props, S_FADER_GROUP, obs_module_text("Shader.FaderGroup"), OBS_GROUP_NORMAL, f_grp);

	/* 5. Audio Sidechain & Analysis group (defaulting to Track 1); advanced tuning hidden by default */
	vs_audio_tap_add_properties_with_tap(props, sf ? sf->context : NULL, sf ? &sf->tap : NULL);

	if (sf && sf->context) {
		obs_data_t *cur_s = obs_source_get_settings(sf->context);
		if (cur_s) {
			refresh_shader_fader_props_visibility(props, cur_s, has_bindable_params);
			refresh_shader_more_visibility(sf, props, cur_s);
			obs_data_release(cur_s);
		}
	} else {
		obs_data_t *tmp_s = obs_data_create();
		shader_filter_get_defaults(tmp_s);
		refresh_shader_fader_props_visibility(props, tmp_s, has_bindable_params);
		refresh_shader_more_visibility(sf, props, tmp_s);
		obs_data_release(tmp_s);
	}

	bfree(params_snap);
	dstr_free(&shader_filter);
	dstr_free(&image_filter);

	vs_properties_add_version(props);
	vs_properties_add_help(props, "shader");
	return props;
}

/* ---- File > Missing Files (OBS's relocation dialog) ---- */

/* A file that is not there: never a URL, and never a \\server\share path, which would hold up the UI while the share
 * is offline. */
static bool shader_path_missing(const char *path)
{
	if (!path || path[0] == '\0' || strstr(path, "://") != NULL)
		return false;
	if ((path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/'))
		return false;
	return !os_file_exists(path);
}

/* OBS's Missing Files dialog chose a new place for a file (or none: the setting is cleared). param is the setting's
 * name, NULL for the shader file. UI thread. */
static void shader_missing_file_found(void *data, const char *new_path, void *param)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	if (!sf || !sf->context)
		return;
	/* the file may be back at the path already saved: then no setting changes, so the shader file is compiled again
	 * on request, and an image input that failed to load is read again by the update (update_user_uniform_values) */
	if (!param)
		os_atomic_set_bool(&sf->reload_requested, true);
	obs_data_t *change = obs_data_create();
	obs_data_set_string(change, param ? (const char *)param : S_SHADER_FILE_PATH, new_path ? new_path : "");
	obs_source_update(sf->context, change);
	obs_data_release(change);
}

/* A copy of name that lives as long as the filter; the same name asked again gets the same copy. */
static char *shader_missing_key(struct vs_shader_filter *sf, const char *name)
{
	char *key = NULL;
	pthread_mutex_lock(&sf->save_mutex);
	for (size_t i = 0; i < sf->missing_keys.num && !key; i++) {
		if (strcmp(sf->missing_keys.array[i], name) == 0)
			key = sf->missing_keys.array[i];
	}
	if (!key) {
		key = bstrdup(name);
		da_push_back(sf->missing_keys, &key);
	}
	pthread_mutex_unlock(&sf->save_mutex);
	return key;
}

/* A collection saved before the image inputs were saved with the filter (before 1.7.0) has no list: while no shader can
 * be read, every text setting that names a file of a type the image inputs take (Properties' own filter) stands in for
 * one, so a missing image is never left out of the dialog. */
static bool shader_path_is_image(const char *path)
{
	static const char *const k_ext[] = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".tga", ".webp"};
	const char *dot = path ? strrchr(path, '.') : NULL;
	if (!dot)
		return false;
	for (size_t i = 0; i < sizeof(k_ext) / sizeof(k_ext[0]); i++) {
		if (astrcmpi(dot, k_ext[i]) == 0)
			return true;
	}
	return false;
}

static size_t shader_image_settings_by_extension(obs_data_t *settings, char names[][64], size_t count)
{
	obs_data_item_t *item = obs_data_first(settings);
	for (; item && count < VS_SHADER_MAX_UNIFORMS; obs_data_item_next(&item)) {
		const char *key = obs_data_item_get_name(item);
		/* the filter's own settings are never image inputs (an audio source named "intro.gif" in
		 * tap_source_name, for one) */
		if (obs_data_item_gettype(item) != OBS_DATA_STRING || !key || key[0] == '\0' || strlen(key) >= 64 ||
		    vs_shader_is_host_property_name(key) || !shader_path_is_image(obs_data_item_get_string(item)))
			continue;
		snprintf(names[count++], 64, "%s", key);
	}
	obs_data_item_release(&item); /* the loop may stop part-way */
	return count;
}

static obs_missing_files_t *shader_filter_missing_files(void *data)
{
	struct vs_shader_filter *sf = (struct vs_shader_filter *)data;
	obs_missing_files_t *files = obs_missing_files_create();
	if (!sf || !sf->context)
		return files;
	obs_data_t *settings = obs_source_get_settings(sf->context);

	/* the shader file, when the preset is a custom file */
	const char *path = obs_data_get_string(settings, S_SHADER_FILE_PATH);
	if (strcmp(obs_data_get_string(settings, S_PRESET_SHADER), PRESET_CUSTOM_FILE) == 0 &&
	    shader_path_missing(path))
		obs_missing_files_add_file(files, obs_missing_file_create(path, shader_missing_file_found,
									  OBS_MISSING_FILE_SOURCE, sf->context, NULL));

	/* the image inputs the compiled shader declares: the snapshot published under save_mutex, never the graphics
	 * lock (OBS asks with the parent's filter mutex held, see texture_names) */
	char names[VS_SHADER_MAX_UNIFORMS][sizeof(sf->texture_names[0])];
	size_t count = 0u;
	bool known = false;
	pthread_mutex_lock(&sf->save_mutex);
	known = sf->texture_names_known;
	count = sf->texture_name_count;
	memcpy(names, sf->texture_names, count * sizeof(names[0]));
	pthread_mutex_unlock(&sf->save_mutex);
	if (!known) {
		/* no shader could be read (it may be missing as well): the image inputs saved with the filter */
		count = 0u;
		obs_data_array_t *inputs = obs_data_get_array(settings, S_IMAGE_INPUTS);
		const size_t n = obs_data_array_count(inputs);
		for (size_t i = 0; i < n && count < VS_SHADER_MAX_UNIFORMS; i++) {
			obs_data_t *item = obs_data_array_item(inputs, i);
			const char *name = obs_data_get_string(item, "name");
			if (name && name[0] != '\0' && strlen(name) < sizeof(names[0]) &&
			    !vs_shader_is_host_property_name(name))
				snprintf(names[count++], sizeof(names[0]), "%s", name);
			obs_data_release(item);
		}
		obs_data_array_release(inputs);
		if (!obs_data_has_user_value(settings, S_IMAGE_INPUTS))
			count = shader_image_settings_by_extension(settings, names, count);
	}
	for (size_t i = 0; i < count; i++) {
		path = obs_data_get_string(settings, names[i]);
		if (shader_path_missing(path))
			obs_missing_files_add_file(files, obs_missing_file_create(path, shader_missing_file_found,
										  OBS_MISSING_FILE_SOURCE, sf->context,
										  shader_missing_key(sf, names[i])));
	}
	obs_data_release(settings);
	return files;
}

void vs_register_shader_filter(void)
{
	struct obs_source_info info = {0};
	info.id = "visual_sidechain_shader_filter";
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB | OBS_SOURCE_CUSTOM_DRAW;
	info.get_name = shader_filter_get_name;
	info.create = shader_filter_create;
	info.destroy = shader_filter_destroy;
	info.get_defaults = shader_filter_get_defaults;
	info.update = shader_filter_update;
	info.save = shader_filter_save;
	info.activate = shader_filter_activate;
	info.video_tick = shader_filter_video_tick;
	info.video_render = shader_filter_video_render;
	info.video_get_color_space = shader_filter_get_color_space;
	info.get_properties = shader_filter_get_properties;
	info.filter_add = shader_filter_add;
	info.filter_remove = shader_filter_remove;
	info.missing_files = shader_filter_missing_files;

	obs_register_source(&info);
}

void vs_shader_filter_apply_panic(obs_source_t *source)
{
	if (!source)
		return;
	struct vs_shader_filter *sf = (struct vs_shader_filter *)obs_obj_get_data(source);
	if (!sf)
		return;

	obs_data_t *settings = obs_source_get_settings(source);

	obs_enter_graphics();
	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		sf->panic_slots[i].current_value = (double)sf->user_bindings[i].f_val;
	}
	vs_fader_bridge_apply_panic_to_shader(&sf->panic_passthrough, sf->panic_slots, sf->parsed.param_count);
	sf->feedback_seeded = false;

	/* Write only the slots Panic zeroed and saved: the set shader_filter_save keeps at their saved values and
	 * Restore writes back. */
	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		const struct vs_shader_param_info *info = &sf->parsed.params[i];
		if (sf->panic_slots[i].saved_valid && info->type == VS_SHADER_PARAM_FLOAT) {
			sf->user_bindings[i].f_val = (float)sf->panic_slots[i].current_value;
			if (settings)
				obs_data_set_double(settings, info->name, sf->panic_slots[i].current_value);
		}
	}
	publish_save_slots_locked(sf);
	obs_leave_graphics();

	if (settings)
		obs_data_release(settings);
	obs_source_update_properties(source);
}

void vs_shader_filter_apply_restore(obs_source_t *source)
{
	if (!source)
		return;
	struct vs_shader_filter *sf = (struct vs_shader_filter *)obs_obj_get_data(source);
	if (!sf)
		return;

	obs_data_t *settings = obs_source_get_settings(source);

	obs_enter_graphics();
	/* Write back only what Panic saved. Any other slot's current_value is a stale scratch copy (zero after a
	 * compile), so a Restore with no Panic before it, or a second Restore, changes no parameter. */
	bool restored[VS_SHADER_MAX_UNIFORMS] = {false};
	vs_fader_bridge_apply_restore_to_shader(&sf->panic_passthrough, sf->panic_slots, sf->parsed.param_count,
						restored);

	for (size_t i = 0; i < sf->parsed.param_count; i++) {
		const struct vs_shader_param_info *info = &sf->parsed.params[i];
		if (restored[i] && info->type == VS_SHADER_PARAM_FLOAT) {
			sf->user_bindings[i].f_val = (float)sf->panic_slots[i].current_value;
			if (settings)
				obs_data_set_double(settings, info->name, sf->panic_slots[i].current_value);
		}
	}
	publish_save_slots_locked(sf);
	obs_leave_graphics();

	if (settings)
		obs_data_release(settings);
	obs_source_update_properties(source);
}
