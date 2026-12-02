/*
 * Visual Sidechain - Numeric Modulator Catalog Properties Tests
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifdef NDEBUG
#undef NDEBUG
#endif

#include "core/flash-clock.h"
#include "obs/audio-tap.h"
#include "obs/modulator-filter.h"
#include "obs/vendor-api.h"
#include "obs/shader-filter.h"
#include "help-row.h"

#include <util/platform.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Locale key identity is sufficient here; the separate locale test checks the real translation keys. */
const char *obs_module_text(const char *key)
{
	return key;
}

/* The Shader Filter (linked for its Help row) reads module files and texts through these: no module here. */
obs_module_t *obs_current_module(void)
{
	return NULL;
}

bool obs_module_get_string(const char *lookup_string, const char **translated_string)
{
	*translated_string = lookup_string;
	return false;
}

/* Property construction never ticks audio or connects websocket. */
void vs_vendor_api_on_tick(uint64_t video_frame_ts, float dt_sec, const struct vs_audio_frame *frame,
			   bool is_primary_track)
{
	(void)video_frame_ts;
	(void)dt_sec;
	(void)frame;
	(void)is_primary_track;
}

/* Private test inputs to hold filters: never ticked or rendered, so their data is a placeholder. Scenes would need a
 * canvas. */
static int g_input_placeholder;

static const char *test_input_get_name(void *unused)
{
	(void)unused;
	return "Visual Sidechain test input";
}

static void *test_input_create(obs_data_t *settings, obs_source_t *source)
{
	(void)settings;
	(void)source;
	return &g_input_placeholder;
}

static void test_input_destroy(void *data)
{
	(void)data;
}

static uint32_t test_input_get_size(void *data)
{
	(void)data;
	return 64;
}

static struct obs_source_info test_video_input = {
	.id = "vs_test_video_input",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = test_input_get_name,
	.create = test_input_create,
	.destroy = test_input_destroy,
	.get_width = test_input_get_size,
	.get_height = test_input_get_size,
};

static struct obs_source_info test_av_input = {
	.id = "vs_test_av_input",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO,
	.get_name = test_input_get_name,
	.create = test_input_create,
	.destroy = test_input_destroy,
	.get_width = test_input_get_size,
	.get_height = test_input_get_size,
};

static int g_color_filter_properties_built;

static obs_properties_t *test_color_filter_properties(void *unused)
{
	(void)unused;
	g_color_filter_properties_built++;
	obs_properties_t *p = obs_properties_create();
	obs_properties_add_float_slider(p, "brightness", "Brightness", -1.0, 1.0, 0.01);
	obs_properties_add_float_slider(p, "opacity", "Opacity", 0.0, 1.0, 0.01);
	return p;
}

static struct obs_source_info test_color_filter = {
	.id = "color_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = test_input_get_name,
	.create = test_input_create,
	.destroy = test_input_destroy,
	.get_properties = test_color_filter_properties,
};

static obs_source_t *create_modulator_aimed_at(const char *name, const char *target_filter)
{
	obs_data_t *settings = obs_data_create();
	obs_data_set_bool(settings, "slot_1_enabled", true);
	obs_data_set_string(settings, "slot_1_target_filter", target_filter);
	obs_data_set_string(settings, "slot_1_target_setting", "slot_1_amount_pct");
	obs_source_t *modulator = obs_source_create("visual_sidechain_modulator_filter", name, settings, NULL);
	obs_data_release(settings);
	return modulator;
}

/* Whether slot 1's target setting list in the modulator's Properties offers `value` */
static bool slot_1_target_settings_offer(obs_source_t *modulator, const char *value)
{
	obs_properties_t *props = obs_source_properties(modulator);
	assert(props);
	obs_property_t *group = obs_properties_get(props, "mod_slot_group_1");
	assert(group && obs_property_get_type(group) == OBS_PROPERTY_GROUP);
	obs_property_t *list = obs_properties_get(obs_property_group_content(group), "slot_1_target_setting");
	assert(list && obs_property_get_type(list) == OBS_PROPERTY_LIST);
	bool offered = false;
	for (size_t i = 0; i < obs_property_list_item_count(list); i++) {
		const char *item = obs_property_list_item_string(list, i);
		if (item && strcmp(item, value) == 0)
			offered = true;
	}
	obs_properties_destroy(props);
	return offered;
}

/* Two Audio Modulators aimed at each other (R-MOD-1/2 allow any sibling). Target discovery reads the target's
 * properties, which discover the target's own targets: without the recursion guard the second add never returned
 * (stack overflow), and a saved pair crashed OBS on every load. Each list still offers the other's settings. */
static void test_modulators_aimed_at_each_other(void)
{
	obs_source_t *parent = obs_source_create("vs_test_video_input", "vs-test-parent", NULL, NULL);
	obs_source_t *a = create_modulator_aimed_at("A", "B");
	obs_source_t *b = create_modulator_aimed_at("B", "A");
	assert(parent && a && b);
	obs_source_filter_add(parent, a);
	obs_source_filter_add(parent, b);

	assert(slot_1_target_settings_offer(a, "slot_1_amount_pct"));
	assert(slot_1_target_settings_offer(b, "slot_1_amount_pct"));

	obs_source_filter_remove(parent, b);
	obs_source_filter_remove(parent, a);
	obs_source_release(b);
	obs_source_release(a);
	obs_source_release(parent);
}

/* A removed filter's Parent Source tap lets go of the old parent, and a tap whose filter object moved to another
 * source follows it there instead of keeping the old parent. */
static void test_parent_tap_follows_its_filter(void)
{
	obs_source_t *p1 = obs_source_create("vs_test_av_input", "vs-test-p1", NULL, NULL);
	obs_source_t *p2 = obs_source_create("vs_test_av_input", "vs-test-p2", NULL, NULL);
	obs_source_t *filter = obs_source_create("visual_sidechain_modulator_filter", "F", NULL, NULL);
	assert(p1 && p2 && filter);
	obs_source_filter_add(p1, filter);

	struct vs_audio_tap tap;
	assert(vs_audio_tap_init(&tap, false));
	vs_audio_tap_configure(&tap, filter, VS_TAP_PARENT_SOURCE, "", false, NULL);
	assert(tap.source_cb_active);
	assert(obs_weak_source_references_source(tap.weak_capture_source, p1));

	vs_audio_tap_detach_parent(&tap);
	assert(!tap.source_cb_active);
	assert(tap.weak_capture_source == NULL);

	vs_audio_tap_configure(&tap, filter, VS_TAP_PARENT_SOURCE, "", false, NULL);
	assert(obs_weak_source_references_source(tap.weak_capture_source, p1));
	assert(obs_source_get_ref(filter) == filter);
	obs_source_filter_remove(p1, filter);
	obs_source_filter_add(p2, filter);
	obs_source_release(filter);
	vs_audio_tap_configure(&tap, filter, VS_TAP_PARENT_SOURCE, "", false, NULL);
	assert(tap.source_cb_active);
	assert(obs_weak_source_references_source(tap.weak_capture_source, p2));

	vs_audio_tap_destroy(&tap);
	obs_source_filter_remove(p2, filter);
	obs_source_release(filter);
	obs_source_release(p2);
	obs_source_release(p1);
}

/* The Audio Modulator looks a Named Source up outside its mutex and hands it to the tap's retry. A lookup made for
 * another name covers nothing: no attachment, and the retry timer is kept for the next tick's lookup. */
static void test_named_tap_attaches_from_a_lookup(void)
{
	struct vs_audio_tap tap;
	assert(vs_audio_tap_init(&tap, false));
	vs_audio_tap_configure(&tap, NULL, VS_TAP_NAMED_SOURCE, "vs-test-named", false, NULL);
	assert(!tap.source_cb_active);
	obs_source_t *named = obs_source_create("vs_test_av_input", "vs-test-named", NULL, NULL);
	assert(named);

	struct vs_audio_tap_named_lookup lookup;
	vs_audio_tap_plan_named_lookup(&tap, 0.5f, &lookup);
	assert(!lookup.planned); /* the retry is not due yet */
	vs_audio_tap_tick_with_lookup(&tap, NULL, 0.5f, &lookup);

	vs_audio_tap_plan_named_lookup(&tap, 0.6f, &lookup);
	assert(lookup.planned && strcmp(lookup.name, "vs-test-named") == 0);
	struct vs_audio_tap_named_lookup other = lookup;
	snprintf(other.name, sizeof(other.name), "%s", "vs-test-other");
	vs_audio_tap_tick_with_lookup(&tap, NULL, 0.6f, &other);
	assert(!tap.source_cb_active);

	vs_audio_tap_plan_named_lookup(&tap, 0.1f, &lookup);
	assert(lookup.planned);
	vs_audio_tap_resolve_named_lookup(&lookup);
	assert(lookup.source == named);
	vs_audio_tap_tick_with_lookup(&tap, NULL, 0.1f, &lookup);
	vs_audio_tap_release_named_lookup(&lookup);
	assert(tap.source_cb_active && obs_weak_source_references_source(tap.weak_capture_source, named));

	vs_audio_tap_destroy(&tap);
	obs_source_release(named);
}

/* Under the Audio Modulator's mutex (its tick's pending updates) configure must not look a Named Source up: with
 * defer_named_attach set it records the target and attaches nothing, although the source exists, and the planned
 * retry attaches it once the lock is released. */
static void test_deferred_named_configure_leaves_attach_to_retry(void)
{
	obs_source_t *named = obs_source_create("vs_test_av_input", "vs-test-deferred", NULL, NULL);
	assert(named);
	struct vs_audio_tap tap;
	assert(vs_audio_tap_init(&tap, false));
	tap.defer_named_attach = true;
	vs_audio_tap_configure(&tap, NULL, VS_TAP_NAMED_SOURCE, "vs-test-deferred", false, NULL);
	tap.defer_named_attach = false;
	assert(tap.mode == VS_TAP_NAMED_SOURCE && strcmp(tap.source_name, "vs-test-deferred") == 0);
	assert(!tap.source_cb_active && tap.weak_capture_source == NULL);

	struct vs_audio_tap_named_lookup lookup;
	vs_audio_tap_plan_named_lookup(&tap, 1.0f, &lookup);
	assert(lookup.planned);
	vs_audio_tap_resolve_named_lookup(&lookup);
	vs_audio_tap_tick_with_lookup(&tap, NULL, 1.0f, &lookup);
	vs_audio_tap_release_named_lookup(&lookup);
	assert(tap.source_cb_active && obs_weak_source_references_source(tap.weak_capture_source, named));

	vs_audio_tap_destroy(&tap);
	obs_source_release(named);
}

static void test_audio_tap_live_status_property(void)
{
	obs_source_t *filter =
		obs_source_create("visual_sidechain_modulator_filter", "vs-test-live-status", NULL, NULL);
	assert(filter);

	struct vs_audio_tap tap;
	assert(vs_audio_tap_init(&tap, false));

	/* 1. 5 seconds of silence -> "No audio on AudioTap.Mode.Track1 for 5 s." */
	float silent[800] = {0};
	for (size_t f = 0; f < 300u; f++) {
		vs_analyzer_push_mono(&tap.analyzer, silent, 800u, (uint64_t)(f + 1u) * 16666667ULL);
		vs_audio_tap_tick(&tap, filter, 800.0f / 48000.0f);
	}

	obs_properties_t *props = obs_properties_create();
	vs_audio_tap_add_status_property_for_source(props, filter);
	vs_audio_tap_add_properties_with_tap(props, filter, &tap);
	assert(obs_properties_get(props, "tap_refresh_status") != NULL);

	obs_data_t *settings = obs_source_get_settings(filter);
	assert(settings);
	const char *silent_status = obs_data_get_string(settings, "tap_status_warning");
	assert(strcmp(silent_status, "No audio on AudioTap.Mode.Track1 for 5 s.") == 0);
	obs_data_release(settings);
	obs_properties_destroy(props);

	/* 2. Above-gate audio -> "Hearing audio on AudioTap.Mode.Track1." */
	float tone[800];
	for (size_t i = 0; i < 800u; i++)
		tone[i] = 0.25f * sinf(6.28318530718f * 120.0f * (float)i / 48000.0f);
	vs_analyzer_push_mono(&tap.analyzer, tone, 800u, 6000000000ULL);
	vs_audio_tap_tick(&tap, filter, 800.0f / 48000.0f);

	props = obs_properties_create();
	vs_audio_tap_add_status_property_for_source(props, filter);
	vs_audio_tap_add_properties_with_tap(props, filter, &tap);
	settings = obs_source_get_settings(filter);
	assert(settings);
	const char *hearing_status = obs_data_get_string(settings, "tap_status_warning");
	assert(strcmp(hearing_status, "Hearing audio on AudioTap.Mode.Track1.") == 0);
	obs_data_release(settings);
	obs_properties_destroy(props);

	vs_audio_tap_destroy(&tap);
	obs_source_release(filter);
}

/* Legacy saved settings omit slot_1_flash_guard: loading them defaults Flash Guard on, and a live Kick -> Color
 * Correction brightness binding ticked at 60 Hz against a 10 Hz kick burst changes direction <= 6 times/s (P0-1). */
static void test_flash_guard_defaults_and_live_color_filter_cap(void)
{
	vs_flash_clock_global_reset();
	obs_source_t *parent = obs_source_create("vs_test_video_input", "vs-fg-parent", NULL, NULL);
	obs_source_t *cc = obs_source_create("color_filter", "Color Correction", NULL, NULL);
	obs_data_t *legacy = obs_data_create();
	obs_data_set_bool(legacy, "slot_1_enabled", true);
	obs_data_set_string(legacy, "slot_1_target_filter", "Color Correction");
	obs_data_set_string(legacy, "slot_1_target_setting", "brightness");
	obs_data_set_int(legacy, "slot_1_signal", (long long)VS_SIG_KICK_SAFE);
	obs_data_set_double(legacy, "slot_1_min_value", 0.0);
	obs_data_set_double(legacy, "slot_1_max_value", 1.0);
	assert(!obs_data_has_user_value(legacy, "slot_1_flash_guard"));

	obs_source_t *mod = obs_source_create("visual_sidechain_modulator_filter", "Mod", legacy, NULL);
	obs_data_release(legacy);
	assert(parent && cc && mod);
	obs_source_filter_add(parent, cc);
	obs_source_filter_add(parent, mod);

	obs_data_t *mod_s = obs_source_get_settings(mod);
	assert(mod_s && obs_data_get_bool(mod_s, "slot_1_flash_guard"));
	/* Switch to raw VS_SIG_KICK with Flash Guard still defaulted to true to test automatic luminance guarding. */
	obs_data_set_int(mod_s, "slot_1_signal", (long long)VS_SIG_KICK);
	obs_source_update(mod, mod_s);
	obs_data_release(mod_s);

	obs_properties_t *props = obs_source_properties(mod);
	assert(props);
	obs_property_t *grp1 = obs_properties_get(props, "mod_slot_group_1");
	assert(grp1);
	obs_properties_t *g1_content = obs_property_group_content(grp1);
	obs_property_t *fg_prop = obs_properties_get(g1_content, "slot_1_flash_guard");
	assert(fg_prop && obs_property_get_type(fg_prop) == OBS_PROPERTY_BOOL && obs_property_visible(fg_prop));
	{
		/* U1-16: a slot opens on the few controls most people need. The rest waits behind "More settings", each
		 * shown anyway while it is in use; Flash Guard, the photosensitivity guard, is never hidden. */
		static const char *const first[] = {"slot_1_target_filter", "slot_1_target_setting", "slot_1_signal",
						    "slot_1_amount_pct",    "slot_1_min_value",      "slot_1_max_value",
						    "slot_1_flash_guard"};
		static const char *const later[] = {"slot_1_depth_fader", "slot_1_invert", "slot_1_rate_divider"};
		/* no Clear button: choosing (None) in the Depth Fader list does it (U1-16) */
		assert(!obs_properties_get(props, "slot_1_depth_reset"));
		obs_property_t *more = obs_properties_get(props, "mod_show_more");
		assert(more && obs_property_get_type(more) == OBS_PROPERTY_BOOL && obs_property_visible(more));
		for (size_t i = 0; i < sizeof(first) / sizeof(first[0]); i++)
			assert(obs_property_visible(obs_properties_get(props, first[i])));
		for (size_t i = 0; i < sizeof(later) / sizeof(later[0]); i++)
			assert(!obs_property_visible(obs_properties_get(props, later[i])));

		obs_data_t *s = obs_source_get_settings(mod);
		obs_data_set_bool(s, "slot_1_invert", true); /* in use: shown without the switch */
		obs_source_update(mod, s);
		obs_properties_t *p2 = obs_source_properties(mod);
		assert(obs_property_visible(obs_properties_get(p2, "slot_1_invert")));
		assert(!obs_property_visible(obs_properties_get(p2, "slot_1_rate_divider")));
		obs_properties_destroy(p2);

		obs_data_set_bool(s, "slot_1_invert", false);
		obs_data_set_bool(s, "mod_show_more", true);
		obs_source_update(mod, s);
		p2 = obs_source_properties(mod);
		for (size_t i = 0; i < sizeof(later) / sizeof(later[0]); i++)
			assert(obs_property_visible(obs_properties_get(p2, later[i])));
		assert(obs_property_visible(obs_properties_get(p2, "slot_1_flash_guard")));
		obs_properties_destroy(p2);
		obs_data_set_bool(s, "mod_show_more", false);
		obs_source_update(mod, s);
		obs_data_release(s);
	}
	obs_property_t *sig_prop = obs_properties_get(g1_content, "slot_1_signal");
	assert(sig_prop);
	bool found_kick_safe = false, found_snare_safe = false, found_flux_safe = false;
	for (size_t i = 0; i < obs_property_list_item_count(sig_prop); i++) {
		const long long v = obs_property_list_item_int(sig_prop, i);
		if (v == (long long)VS_SIG_KICK_SAFE)
			found_kick_safe = true;
		else if (v == (long long)VS_SIG_SNARE_SAFE)
			found_snare_safe = true;
		else if (v == (long long)VS_SIG_FLUX_SAFE)
			found_flux_safe = true;
	}
	assert(found_kick_safe && found_snare_safe && found_flux_safe);
	{
		/* U1-16: the named signals come first, then the 32 bands and the 18 faders, each under a header row that
		 * cannot be chosen. Every other row can be, and every signal keeps the value it is saved as. */
		const size_t n = obs_property_list_item_count(sig_prop);
		size_t headers = 0, band_header = n, fader_header = n, first_band = n, first_fader = n, kick = n;
		for (size_t i = 0; i < n; i++) {
			const long long v = obs_property_list_item_int(sig_prop, i);
			if (obs_property_list_item_disabled(sig_prop, i)) {
				headers++;
				if (band_header == n)
					band_header = i;
				else
					fader_header = i;
				assert(v < 0);
				continue;
			}
			if (v == (long long)VS_SIG_SPECTRUM_BAND_0)
				first_band = i;
			else if (v == (long long)VS_SIG_FADER_CROSSFADER)
				first_fader = i;
			else if (v == (long long)VS_SIG_KICK)
				kick = i;
		}
		assert(headers == 2 && kick < band_header);
		assert(first_band == band_header + 1 && first_fader == fader_header + 1 && band_header < fader_header);
		assert(n == 14 + 1 + VS_SPECTRUM_BANDS + 1 + VS_FADER_SLOT_COUNT);
	}
	obs_properties_destroy(props);

	obs_source_filter_remove(parent, mod);
	obs_source_filter_remove(parent, cc);
	obs_source_release(mod);
	obs_source_release(cc);
	obs_source_release(parent);
}

/* D-17: two slots that move settings of one filter build that filter's Properties once for both, and a second look
 * within the reuse time builds none. */
static void test_target_properties_built_once_for_slots_that_share_a_filter(void)
{
	obs_source_t *parent = obs_source_create("vs_test_video_input", "vs-d17-parent", NULL, NULL);
	obs_source_t *cc = obs_source_create("color_filter", "Color Correction", NULL, NULL);
	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "slot_1_enabled", true);
	obs_data_set_string(s, "slot_1_target_filter", "Color Correction");
	obs_data_set_string(s, "slot_1_target_setting", "brightness");
	obs_data_set_bool(s, "slot_2_enabled", true);
	obs_data_set_string(s, "slot_2_target_filter", "Color Correction");
	obs_data_set_string(s, "slot_2_target_setting", "opacity");
	obs_source_t *mod = obs_source_create("visual_sidechain_modulator_filter", "Mod", s, NULL);
	obs_data_release(s);
	assert(parent && cc && mod);
	obs_source_filter_add(parent, cc);
	int before = g_color_filter_properties_built;
	obs_source_filter_add(parent, mod); /* once on its source, the modulator looks at its targets */
	assert(g_color_filter_properties_built - before == 1);
	before = g_color_filter_properties_built;
	obs_source_load(mod);
	assert(g_color_filter_properties_built == before);

	obs_source_filter_remove(parent, mod);
	obs_source_filter_remove(parent, cc);
	obs_source_release(mod);
	obs_source_release(cc);
	obs_source_release(parent);
}

static double filter_double(obs_source_t *filter, const char *setting)
{
	obs_data_t *s = obs_source_get_settings(filter);
	const double v = obs_data_get_double(s, setting);
	obs_data_release(s);
	return v;
}

/* QA-B01, QA-B02: one modulator moves a setting on each of two filters. One of them is renamed. Switching the
 * modulator off must put both real values back: the renamed filter is found by the record that names it, not by the
 * first sibling that carries this modulator's id (the other target does too, and it comes first in the walk), and the
 * walk over the records lets go of each item once. Before the fix "Color 2" kept its modulated value, its baseline
 * went to "Blur", and a record item was freed twice. */
static void test_rename_is_followed_to_the_renamed_filter_only(void)
{
	obs_source_t *parent = obs_source_create("vs_test_video_input", "vs-rename-parent", NULL, NULL);
	obs_source_t *color = obs_source_create("color_filter", "Color", NULL, NULL);
	obs_source_t *blur = obs_source_create("color_filter", "Blur", NULL, NULL);
	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "slot_1_enabled", true);
	obs_data_set_string(s, "slot_1_target_filter", "Color");
	obs_data_set_string(s, "slot_1_target_setting", "opacity");
	obs_data_set_int(s, "slot_1_signal", (long long)VS_SIG_LEVEL);
	obs_data_set_double(s, "slot_1_amount_pct", 100.0);
	obs_data_set_double(s, "slot_1_min_value", 0.25);
	obs_data_set_double(s, "slot_1_max_value", 1.0);
	obs_data_set_bool(s, "slot_2_enabled", true);
	obs_data_set_string(s, "slot_2_target_filter", "Blur");
	obs_data_set_string(s, "slot_2_target_setting", "opacity");
	obs_data_set_int(s, "slot_2_signal", (long long)VS_SIG_LEVEL);
	obs_data_set_double(s, "slot_2_amount_pct", 100.0);
	obs_data_set_double(s, "slot_2_min_value", 0.5);
	obs_data_set_double(s, "slot_2_max_value", 1.0);
	obs_source_t *mod = obs_source_create("visual_sidechain_modulator_filter", "Mod", s, NULL);
	obs_data_release(s);
	assert(parent && color && blur && mod);
	/* libobs puts a new filter at the front of its list and walks the list from the back: the filter added first
	 * is met first. So "Blur", which also carries this modulator's id, is met before the renamed filter. */
	obs_source_filter_add(parent, blur);
	obs_source_filter_add(parent, color);
	obs_source_filter_add(parent, mod);

	/* silence: each slot rests at its From value, which is not the filter's own 0 */
	void *data = obs_obj_get_data(mod);
	for (int i = 0; i < 4; i++)
		vs_modulator_filter_info.video_tick(data, 1.0f / 60.0f);
	assert(fabs(filter_double(color, "opacity") - 0.25) < 1e-9);
	assert(fabs(filter_double(blur, "opacity") - 0.5) < 1e-9);

	obs_source_set_name(color, "Color 2");
	obs_source_set_enabled(mod, false); /* puts every real value back, looking each target up by name */
	assert(fabs(filter_double(color, "opacity")) < 1e-9);
	assert(fabs(filter_double(blur, "opacity")) < 1e-9);
	obs_data_t *ms = obs_source_get_settings(mod);
	assert(strcmp(obs_data_get_string(ms, "slot_1_target_filter"), "Color 2") == 0);
	assert(strcmp(obs_data_get_string(ms, "slot_2_target_filter"), "Blur") == 0);
	obs_data_release(ms);
	/* the real values are back, so neither filter carries a record any more */
	obs_data_t *priv = obs_source_get_private_settings(color);
	assert(!obs_data_has_user_value(priv, "visual_sidechain_modulated"));
	obs_data_release(priv);
	priv = obs_source_get_private_settings(blur);
	assert(!obs_data_has_user_value(priv, "visual_sidechain_modulated"));
	obs_data_release(priv);

	obs_source_filter_remove(parent, mod);
	obs_source_filter_remove(parent, blur);
	obs_source_filter_remove(parent, color);
	obs_source_release(mod);
	obs_source_release(blur);
	obs_source_release(color);
	obs_source_release(parent);
}

/* OBS's Missing Files dialog (1.7.0): a Shader Filter's custom shader file that is not there is offered for relocation,
 * only while the preset is a custom file, and never a URL or a share; the callback moves it or clears it. (Image
 * inputs need a compiled shader, so a GPU: not here.) */
static size_t shader_missing_count(obs_source_t *f, obs_missing_files_t **out)
{
	obs_missing_files_t *files = obs_source_get_missing_files(f);
	size_t n = obs_missing_files_count(files);
	if (out)
		*out = files;
	else
		obs_missing_files_destroy(files);
	return n;
}

static void set_shader_setting(obs_source_t *f, const char *key, const char *value)
{
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, key, value);
	obs_source_update(f, s);
	obs_data_release(s);
}

static void test_shader_missing_files(void)
{
	const char *here_name = "vs-test-shader-file.shader";
	FILE *fp = fopen(here_name, "wb");
	assert(fp);
	fputs("// test", fp);
	fclose(fp);
	char *here = os_get_abs_path_ptr(here_name);
	assert(here);
#ifdef _WIN32
	const char *gone = "C:\\vs-test-no-such-folder\\gone.shader";
#else
	const char *gone = "/vs-test-no-such-folder/gone.shader";
#endif
	obs_data_t *settings = obs_data_create();
	obs_data_set_string(settings, "preset_shader", "__custom_file__");
	obs_data_set_string(settings, "shader_file_path", gone);
	obs_source_t *f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-missing", settings, NULL);
	obs_data_release(settings);
	assert(f);

	obs_missing_files_t *files = NULL;
	assert(shader_missing_count(f, &files) == 1);
	assert(strcmp(obs_missing_file_get_path(obs_missing_files_get_file(files, 0)), gone) == 0);
	obs_missing_file_issue_callback(obs_missing_files_get_file(files, 0), here);
	obs_missing_files_destroy(files);
	obs_data_t *now = obs_source_get_settings(f);
	assert(strcmp(obs_data_get_string(now, "shader_file_path"), here) == 0);
	obs_data_release(now);
	assert(shader_missing_count(f, NULL) == 0); /* there now */

	set_shader_setting(f, "shader_file_path", "https://example.com/a.shader");
	assert(shader_missing_count(f, NULL) == 0);
	set_shader_setting(f, "shader_file_path", "\\\\server\\share\\a.shader");
	assert(shader_missing_count(f, NULL) == 0);
	set_shader_setting(f, "shader_file_path", gone);
	assert(shader_missing_count(f, NULL) == 1);
	set_shader_setting(f, "preset_shader",
			   "fft-spectral-aura.shader"); /* a built-in preset: the path is not used */
	assert(shader_missing_count(f, NULL) == 0);
	set_shader_setting(f, "preset_shader", "__custom_file__");
	assert(shader_missing_count(f, &files) == 1);
	obs_missing_file_issue_callback(obs_missing_files_get_file(files, 0), ""); /* cleared */
	obs_missing_files_destroy(files);
	now = obs_source_get_settings(f);
	assert(strcmp(obs_data_get_string(now, "shader_file_path"), "") == 0);
	obs_data_release(now);
	assert(shader_missing_count(f, NULL) == 0);

	obs_source_release(f);
	bfree(here);
	os_unlink(here_name);
}

/* Codex final #3: a moved collection that lost both the custom shader and an image input lists both in the first
 * Missing Files dialog: the image inputs of the last shader that could be read are saved with the filter. */
static void test_shader_missing_image_with_shader(void)
{
	const char *here_name = "vs-test-shader-image.shader";
	FILE *fp = fopen(here_name, "wb");
	assert(fp);
	fputs("uniform texture2d tex_a;\n"
	      "float4 mainImage(VertData v_in) : TARGET\n{\n\treturn image.Sample(textureSampler, v_in.uv);\n}\n",
	      fp);
	fclose(fp);
	char *here = os_get_abs_path_ptr(here_name);
	assert(here);
#ifdef _WIN32
	const char *gone = "C:\\vs-test-no-such-folder\\gone.shader";
	const char *gone_png = "C:\\vs-test-no-such-folder\\gone.png";
#else
	const char *gone = "/vs-test-no-such-folder/gone.shader";
	const char *gone_png = "/vs-test-no-such-folder/gone.png";
#endif
	/* where it was made: the shader is read, and saving writes its image input */
	obs_data_t *settings = obs_data_create();
	obs_data_set_string(settings, "preset_shader", "__custom_file__");
	obs_data_set_string(settings, "shader_file_path", here);
	obs_data_set_string(settings, "tex_a", gone_png);
	obs_source_t *f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-image", settings, NULL);
	obs_data_release(settings);
	assert(f);
	assert(shader_missing_count(f, NULL) == 1); /* the image */
	obs_source_save(f);
	obs_data_t *saved = obs_source_get_settings(f);
	obs_data_t *moved = obs_data_create();
	obs_data_apply(moved, saved);
	obs_data_release(saved);
	obs_source_release(f);
	obs_data_array_t *inputs = obs_data_get_array(moved, "vs_image_inputs");
	assert(obs_data_array_count(inputs) == 1);
	obs_data_t *item = obs_data_array_item(inputs, 0);
	assert(strcmp(obs_data_get_string(item, "name"), "tex_a") == 0);
	obs_data_release(item);
	obs_data_array_release(inputs);

	/* opened elsewhere: the shader is missing too, and both are listed */
	obs_data_set_string(moved, "shader_file_path", gone);
	f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-image-moved", moved, NULL);
	obs_data_release(moved);
	assert(f);
	obs_missing_files_t *files = NULL;
	assert(shader_missing_count(f, &files) == 2);
	bool shader_listed = false, image_listed = false;
	for (size_t i = 0; i < 2u; i++) {
		const char *path = obs_missing_file_get_path(obs_missing_files_get_file(files, (int)i));
		shader_listed = shader_listed || strcmp(path, gone) == 0;
		image_listed = image_listed || strcmp(path, gone_png) == 0;
	}
	assert(shader_listed && image_listed);
	obs_missing_files_destroy(files);
	/* saving while the shader is missing keeps the list */
	obs_source_save(f);
	saved = obs_source_get_settings(f);
	inputs = obs_data_get_array(saved, "vs_image_inputs");
	assert(obs_data_array_count(inputs) == 1);
	obs_data_array_release(inputs);
	obs_data_release(saved);
	obs_source_release(f);
	/* The relocated shader read again (OBS applies a video filter's update at its next video tick, which never comes
	 * here, so a filter made with the new path stands in): the image is still listed, now from the shader. */
	settings = obs_data_create();
	obs_data_set_string(settings, "preset_shader", "__custom_file__");
	obs_data_set_string(settings, "shader_file_path", here);
	obs_data_set_string(settings, "tex_a", gone_png);
	f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-image-relocated", settings, NULL);
	obs_data_release(settings);
	assert(f);
	assert(shader_missing_count(f, &files) == 1);
	assert(strcmp(obs_missing_file_get_path(obs_missing_files_get_file(files, 0)), gone_png) == 0);
	obs_missing_files_destroy(files);
	obs_source_release(f);

	/* Codex final r1: a collection saved before the list existed (no vs_image_inputs), moved with both files
	 * missing: a text setting naming an image file stands in for an image input; other text settings do not */
#ifdef _WIN32
	const char *gone_txt = "C:\\vs-test-no-such-folder\\notes.txt";
#else
	const char *gone_txt = "/vs-test-no-such-folder/notes.txt";
#endif
	settings = obs_data_create();
	obs_data_set_string(settings, "preset_shader", "__custom_file__");
	obs_data_set_string(settings, "shader_file_path", gone);
	obs_data_set_string(settings, "tex_a", gone_png);
	obs_data_set_string(settings, "notes", gone_txt);
	/* agy final r1 #6: the filter's own settings are never taken for an image input */
	obs_data_set_string(settings, "tap_source_name", "intro.gif");
	f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-image-old", settings, NULL);
	obs_data_release(settings);
	assert(f);
	assert(shader_missing_count(f, &files) == 2);
	shader_listed = image_listed = false;
	for (size_t i = 0; i < 2u; i++) {
		const char *path = obs_missing_file_get_path(obs_missing_files_get_file(files, (int)i));
		shader_listed = shader_listed || strcmp(path, gone) == 0;
		image_listed = image_listed || strcmp(path, gone_png) == 0;
	}
	assert(shader_listed && image_listed);
	obs_missing_files_destroy(files);
	obs_source_release(f);

	/* agy final r1 #4: the shader file cleared (Missing Files' Clear, or the field emptied) on a filter whose saved
	 * list names an image input: no shader, so no image input is reported, and saving clears the saved list */
	settings = obs_data_create();
	obs_data_set_string(settings, "preset_shader", "__custom_file__");
	obs_data_set_string(settings, "shader_file_path", "");
	obs_data_set_string(settings, "tex_a", gone_png);
	obs_data_array_t *old_inputs = obs_data_array_create();
	obs_data_t *old_item = obs_data_create();
	obs_data_set_string(old_item, "name", "tex_a");
	obs_data_array_push_back(old_inputs, old_item);
	obs_data_release(old_item);
	obs_data_set_array(settings, "vs_image_inputs", old_inputs);
	obs_data_array_release(old_inputs);
	f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-image-cleared", settings, NULL);
	obs_data_release(settings);
	assert(f);
	assert(shader_missing_count(f, NULL) == 0);
	obs_source_save(f);
	saved = obs_source_get_settings(f);
	inputs = obs_data_get_array(saved, "vs_image_inputs");
	assert(inputs && obs_data_array_count(inputs) == 0);
	obs_data_array_release(inputs);
	obs_data_release(saved);
	obs_source_release(f);

	/* a shader with no image input clears the saved list */
	fp = fopen(here_name, "wb");
	assert(fp);
	fputs("float4 mainImage(VertData v_in) : TARGET\n{\n\treturn image.Sample(textureSampler, v_in.uv);\n}\n", fp);
	fclose(fp);
	settings = obs_data_create();
	obs_data_set_string(settings, "preset_shader", "__custom_file__");
	obs_data_set_string(settings, "shader_file_path", here);
	obs_data_set_string(settings, "tex_a", gone_png);
	f = obs_source_create("visual_sidechain_shader_filter", "vs-test-shader-image-none", settings, NULL);
	obs_data_release(settings);
	assert(f);
	assert(shader_missing_count(f, NULL) == 0);
	obs_source_save(f);
	saved = obs_source_get_settings(f);
	inputs = obs_data_get_array(saved, "vs_image_inputs");
	assert(obs_data_array_count(inputs) == 0);
	obs_data_array_release(inputs);
	obs_data_release(saved);
	obs_source_release(f);

	bfree(here);
	os_unlink(here_name);
}

int main(void)
{
	/* Headless libobs initialization only: no OBS executable, modules, video, audio, or user configuration. */
	assert(obs_startup("en-US", NULL, NULL));
	obs_register_source(&vs_modulator_filter_info);
	obs_register_source(&test_video_input);
	obs_register_source(&test_av_input);
	obs_register_source(&test_color_filter);
	obs_properties_t *props = vs_modulator_filter_info.get_properties(NULL);
	assert(props);
	vs_test_assert_help_is_last_row(props, "modulator");
	vs_register_shader_filter();
	obs_properties_t *shader_props = obs_get_source_properties("visual_sidechain_shader_filter");
	assert(shader_props);
	vs_test_assert_help_is_last_row(shader_props, "shader");
	obs_properties_destroy(shader_props);
	test_shader_missing_files();
	test_shader_missing_image_with_shader();
	const char *suffixes[] = {"amount_pct", "min_value", "max_value", "custom_low_hz", "custom_high_hz"};
	const char *labels[40];
	size_t count = 0;
	for (int slot = 1; slot <= 8; slot++) {
		char group_key[64];
		snprintf(group_key, sizeof(group_key), "mod_slot_group_%d", slot);
		obs_property_t *group = obs_properties_get(props, group_key);
		assert(group && obs_property_get_type(group) == OBS_PROPERTY_GROUP);
		obs_properties_t *fields = obs_property_group_content(group);
		for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
			char key[64];
			snprintf(key, sizeof(key), "slot_%d_%s", slot, suffixes[i]);
			obs_property_t *field = obs_properties_get(fields, key);
			assert(field && obs_property_get_type(field) == OBS_PROPERTY_FLOAT);
			const char *label = obs_property_description(field);
			assert(label && label[0]);
			/* Midi flattens nested numeric properties: each label must stand alone in the inspector. */
			for (size_t earlier = 0; earlier < count; earlier++)
				assert(strcmp(label, labels[earlier]) != 0);
			labels[count++] = label;
			if (i == 0) {
				assert(obs_property_float_min(field) == -100.0);
				assert(obs_property_float_max(field) == 100.0);
				assert(strcmp(obs_property_float_suffix(field), "%") == 0);
			}
		}
	}
	assert(count == 40);
	obs_properties_destroy(props);

	test_modulators_aimed_at_each_other();
	test_parent_tap_follows_its_filter();
	test_named_tap_attaches_from_a_lookup();
	test_deferred_named_configure_leaves_attach_to_retry();
	test_audio_tap_live_status_property();
	test_flash_guard_defaults_and_live_color_filter_cap();
	test_target_properties_built_once_for_slots_that_share_a_filter();
	test_rename_is_followed_to_the_renamed_filter_only();
	obs_shutdown();
	puts("test-modulator-properties: all assertions passed");
	return 0;
}
