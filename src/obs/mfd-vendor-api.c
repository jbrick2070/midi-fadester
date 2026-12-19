/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-vendor-api.h"
#include "core/midi-parser.h"
#include "core/mfd-clamp.h"
#include "core/mfd-text.h"
#include "core/tbar-logic.h"
#include "core/presence.h"
#include "obs/mfd-call-gate.h"
#include "obs/mfd-module-pin.h"
#include <obs-module.h>
#include <util/bmem.h>
#include <util/darray.h>
#include <util/threading.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <util/platform.h>
#include "obs/obs-websocket-api.h"
#include "plugin-support.h"

static obs_websocket_vendor g_vendor = NULL;
static signal_handler_t *g_bridge_sh = NULL;
static mfd_vendor_event_sink_fn g_event_sink = NULL;
static void *g_event_sink_user_data = NULL;
static volatile bool g_vendor_shutting_down = false;

/* The T-bar requests (T-bar design v7). The functions come from obs/mfd-tbar.cpp; the requests are registered, and
 * presence says "tbar": 1, only when the module is pinned, the functions are there and the instance is set (3.1). The
 * instance is a UUID made once per OBS run, when the vendor is first registered. */
static const struct mfd_vendor_tbar_ops *volatile g_tbar_ops = NULL;
static volatile bool g_tbar_advertised = false;
static char g_instance[64] = "";

/* Every callback obs-websocket dispatches enters this gate first and leaves it last, after its UTF-8 pass; shutdown
 * closes it and waits for it to empty (see obs/mfd-call-gate.h). */
static struct mfd_call_gate g_vendor_gate = MFD_CALL_GATE_INIT;

#ifdef MFD_ENGINE_TEST_HOOKS
static void (*g_gate_probe)(void) = NULL;

void mfd_vendor_set_gate_probe_for_test(void (*probe)(void))
{
	g_gate_probe = probe;
}

/* Inside the gate, as the very last thing before a call leaves it (after the UTF-8 pass) */
#define MFD_GATE_PROBE()                \
	do {                            \
		if (g_gate_probe)       \
			g_gate_probe(); \
	} while (0)
#else
#define MFD_GATE_PROBE() ((void)0)
#endif

/* Handlers that have let go of the engine lock but are still at work (get_catalog for one source builds that source's
 * filter properties with no lock held). Shutdown's lock-and-unlock only waits for handlers inside the lock, so it
 * waits for this count to reach zero as well (QA-A02). A condition, not a timer. */
static pthread_mutex_t g_unlocked_calls_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_unlocked_calls_cond = PTHREAD_COND_INITIALIZER;
static int g_unlocked_calls = 0;

static void unlocked_call_begin(void)
{
	pthread_mutex_lock(&g_unlocked_calls_mutex);
	g_unlocked_calls++;
	pthread_mutex_unlock(&g_unlocked_calls_mutex);
}

static void unlocked_call_end(void)
{
	pthread_mutex_lock(&g_unlocked_calls_mutex);
	if (--g_unlocked_calls == 0) {
		pthread_cond_broadcast(&g_unlocked_calls_cond);
	}
	pthread_mutex_unlock(&g_unlocked_calls_mutex);
}

static void unlocked_calls_wait_for_none(void)
{
	pthread_mutex_lock(&g_unlocked_calls_mutex);
	while (g_unlocked_calls > 0) {
		pthread_cond_wait(&g_unlocked_calls_cond, &g_unlocked_calls_mutex);
	}
	pthread_mutex_unlock(&g_unlocked_calls_mutex);
}
static volatile bool g_mix_reply_registered = false;

static bool parse_mix_provider_id(obs_data_t *reply, bool *out_has_provider, char *out_id, size_t out_size)
{
	*out_has_provider = false;
	if (out_size > 0)
		out_id[0] = '\0';
	obs_data_item_t *item = obs_data_item_byname(reply, "provider");
	if (!item)
		return true;
	if (obs_data_item_gettype(item) != OBS_DATA_OBJECT) {
		obs_data_item_release(&item);
		return false;
	}
	obs_data_t *prov = obs_data_item_get_obj(item);
	obs_data_item_release(&item);
	if (!prov)
		return false;
	const char *pid = obs_data_get_string(prov, "id");
	const char *pname = obs_data_get_string(prov, "name");
	const char *pver = obs_data_get_string(prov, "version");
	bool valid = pid && *pid && pname && *pname && pver && *pver;
	if (valid) {
		snprintf(out_id, out_size, "%s", pid);
		*out_has_provider = true;
	}
	obs_data_release(prov);
	return valid;
}

void mfd_vendor_handle_mix_reply(obs_data_t *reply, obs_data_t *response, void *priv)
{
	struct mfd_engine *eng = priv;
	obs_data_set_bool(response, "accepted", false);
	if (!eng || !reply || os_atomic_load_bool(&g_vendor_shutting_down) ||
	    strcmp(obs_data_get_string(reply, "namespace"), MFD_MIX_NAMESPACE) != 0 ||
	    strcmp(obs_data_get_string(reply, "op"), "reply") != 0)
		return;
	const char *id = obs_data_get_string(reply, "id");
	if (!*id || !obs_data_has_user_value(reply, "ok") || !obs_data_has_user_value(reply, "enabled"))
		return;
	bool has_provider = false;
	char reply_provider_id[64];
	if (!parse_mix_provider_id(reply, &has_provider, reply_provider_id, sizeof(reply_provider_id)))
		return;
	mfd_engine_lock(eng);
	if (eng->mix_provider_conflict) {
		mfd_engine_unlock(eng);
		return;
	}
	uint64_t now_ns = os_gettime_ns();
	bool matches_recent = eng->last_mix_sent_id[0] != '\0' && strcmp(eng->last_mix_sent_id, id) == 0 &&
			      eng->last_mix_sent_ns && now_ns - eng->last_mix_sent_ns <= 10000000000ULL;
	bool matches_active_slot = false;
	for (int i = 0; i < MFD_MAX_FADER_SLOTS; ++i) {
		struct mfd_fader_slot *slot = &eng->fader_slots[i];
		if (slot->enabled && slot->target_type == MFD_TARGET_MIX_MASTER &&
		    strcmp(slot->mix_request_id, id) == 0 && slot->mix_sent_ns &&
		    now_ns - slot->mix_sent_ns <= 10000000000ULL) {
			matches_active_slot = true;
			break;
		}
	}
	if ((matches_active_slot || matches_recent) && has_provider && eng->mix_provider_id[0] != '\0' &&
	    strcmp(eng->mix_provider_id, reply_provider_id) != 0) {
		eng->mix_provider_conflict = true;
		for (int i = 0; i < MFD_MAX_FADER_SLOTS; ++i) {
			struct mfd_fader_slot *slot = &eng->fader_slots[i];
			if (!slot->enabled || slot->target_type != MFD_TARGET_MIX_MASTER)
				continue;
			slot->mix_delivery = MFD_MIX_CONFLICT;
			slot->mix_request_id[0] = '\0';
			slot->mix_sent_ns = 0;
		}
		mfd_engine_mark_ui_dirty(eng, false);
		mfd_engine_unlock(eng);
		return;
	}
	for (int i = 0; i < MFD_MAX_FADER_SLOTS; ++i) {
		struct mfd_fader_slot *slot = &eng->fader_slots[i];
		if (!slot->enabled || slot->target_type != MFD_TARGET_MIX_MASTER || strcmp(slot->mix_request_id, id) ||
		    !slot->mix_sent_ns || now_ns - slot->mix_sent_ns > 10000000000ULL)
			continue;
		if (obs_data_get_bool(reply, "ok") && obs_data_get_bool(reply, "enabled")) {
			obs_data_item_t *gain = obs_data_item_byname(reply, "db");
			bool numeric = gain && obs_data_item_gettype(gain) == OBS_DATA_NUMBER;
			obs_data_item_release(&gain);
			/* obs_data drops JSON null. Only treat it as silence for a silencing request or explicit silent reply. */
			if (!numeric && !obs_data_get_bool(reply, "silent") && slot->mix_reported_db != -100.0)
				break;
			double db = numeric ? obs_data_get_double(reply, "db") : -100.0;
			if (!isfinite(db) || db < -100.0 || db > 0.0)
				break;
			slot->mix_reported_db = db;
			slot->mix_delivery = MFD_MIX_CONFIRMED;
			++slot->output_write_count;
		} else {
			slot->mix_delivery = MFD_MIX_DECLINED;
			snprintf(slot->mix_reason, sizeof(slot->mix_reason), "%s",
				 obs_data_get_string(reply, "message"));
		}
		if (has_provider && eng->mix_provider_id[0] == '\0')
			snprintf(eng->mix_provider_id, sizeof(eng->mix_provider_id), "%s", reply_provider_id);
		slot->mix_request_id[0] = '\0';
		slot->mix_sent_ns = 0;
		obs_data_set_bool(response, "accepted", true);
		mfd_engine_mark_ui_dirty(eng, false);
		break;
	}
	mfd_engine_unlock(eng);
}

void mfd_vendor_send_mix_set(struct mfd_engine *eng, int slot_index, uint64_t revision, float db)
{
	if (!eng || slot_index < 0 || slot_index >= MFD_MAX_FADER_SLOTS || os_atomic_load_bool(&g_vendor_shutting_down))
		return;
	char *id = os_generate_uuid();
	if (!id)
		return;
	struct mfd_fader_slot *slot = &eng->fader_slots[slot_index];
	mfd_engine_lock(eng);
	if (!slot->enabled || slot->target_type != MFD_TARGET_MIX_MASTER ||
	    eng->slot_config_rev[slot_index] != revision ||
	    (eng->setup_session.active && eng->setup_session.slot_index == slot_index)) {
		mfd_engine_unlock(eng);
		bfree(id);
		return;
	}
	if (eng->mix_provider_conflict) {
		slot->mix_delivery = MFD_MIX_CONFLICT;
		slot->mix_request_id[0] = '\0';
		slot->mix_sent_ns = 0;
		mfd_engine_mark_ui_dirty(eng, false);
		mfd_engine_unlock(eng);
		bfree(id);
		return;
	}
	snprintf(slot->mix_request_id, sizeof(slot->mix_request_id), "%s", id);
	snprintf(eng->last_mix_sent_id, sizeof(eng->last_mix_sent_id), "%s", id);
	slot->mix_reported_db = db;
	slot->mix_delivery = MFD_MIX_WAITING;
	slot->mix_sent_ns = os_gettime_ns();
	eng->last_mix_sent_ns = slot->mix_sent_ns;
	mfd_engine_mark_ui_dirty(eng, false);
	mfd_engine_unlock(eng);

	struct timespec now;
	timespec_get(&now, TIME_UTC);
	obs_data_t *event = obs_data_create();
	obs_data_set_string(event, "namespace", MFD_MIX_NAMESPACE);
	obs_data_set_string(event, "id", id);
	obs_data_set_string(event, "op", "mix.set");
	obs_data_set_string(event, "client", "midi-fadester");
	obs_data_set_int(event, "sentAtMs", (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000);
	obs_data_set_double(event, "db", db);
	obs_data_set_int(event, "durationMs", 0);
	bool sent = false;
	if (g_event_sink) {
		g_event_sink("CustomEvent", event, g_event_sink_user_data);
		sent = true;
	} else if (os_atomic_load_bool(&g_mix_reply_registered)) {
		obs_data_t *request = obs_data_create();
		obs_data_set_obj(request, "eventData", event);
		struct obs_websocket_request_response *response =
			obs_websocket_call_request("BroadcastCustomEvent", request);
		sent = response && response->status_code == 100;
		obs_websocket_request_response_free(response);
		obs_data_release(request);
	}
	obs_data_release(event);
	if (!sent) {
		mfd_engine_lock(eng);
		if (strcmp(slot->mix_request_id, id) == 0) {
			slot->mix_delivery = MFD_MIX_UNAVAILABLE;
			slot->mix_request_id[0] = '\0';
			slot->mix_sent_ns = 0;
			eng->mix_provider_id[0] = '\0';
			eng->last_mix_sent_id[0] = '\0';
			eng->last_mix_sent_ns = 0;
			eng->mix_provider_conflict = false;
			mfd_engine_mark_ui_dirty(eng, false);
		}
		mfd_engine_unlock(eng);
	}
	bfree(id);
}

/* A request number taken into [lo, hi] while it is still a double. A double beyond float's range becomes +inf or -inf
 * at the cast, and clamp01 reads every non-finite value as 0: a "value" of 1e39 would cut a layer to 0 % instead of
 * taking it full up. */
static float clamp_request_double(double v, double lo, double hi)
{
	if (isnan(v)) {
		return (float)(lo > 0.0 ? lo : (hi < 0.0 ? hi : 0.0));
	}
	if (v <= lo) {
		return (float)lo;
	}
	if (v >= hi) {
		return (float)hi;
	}
	return (float)v;
}

/* Every error carries a stable error_code beside its English text, so clients can word it themselves (R-I18N-1). */
static void set_error_comment(obs_data_t *response_data, const char *error_code, const char *sentence)
{
	if (!response_data || !sentence) {
		return;
	}
	/* a sentence that echoes request text was cut to a fixed buffer and can end inside a character */
	char *valid = bstrdup(sentence);
	mfd_utf8_make_valid(valid);
	obs_data_set_string(response_data, "error", valid);
	obs_data_set_string(response_data, "comment", valid);
	obs_data_set_string(response_data, "error_code", error_code ? error_code : "");
	bfree(valid);
}

/* Holds one string item to rewrite after the walk: obs_data items are not changed while they are iterated. */
struct utf8_fix {
	char *name;
	char *value;
};

static void make_utf8_valid_depth(obs_data_t *data, int depth);

static void make_array_utf8_valid(obs_data_array_t *array, int depth)
{
	const size_t n = obs_data_array_count(array);
	for (size_t i = 0; i < n; ++i) {
		obs_data_t *item = obs_data_array_item(array, i);
		make_utf8_valid_depth(item, depth + 1);
		obs_data_release(item);
	}
}

static void make_utf8_valid_depth(obs_data_t *data, int depth)
{
	if (!data || depth > 16) {
		return;
	}
	DARRAY(struct utf8_fix) fixes;
	da_init(fixes);
	for (obs_data_item_t *it = obs_data_first(data); it; obs_data_item_next(&it)) {
		switch (obs_data_item_gettype(it)) {
		case OBS_DATA_STRING: {
			const char *v = obs_data_item_get_string(it);
			if (v && !mfd_utf8_is_valid(v)) {
				struct utf8_fix fix = {bstrdup(obs_data_item_get_name(it)), bstrdup(v)};
				mfd_utf8_make_valid(fix.value);
				da_push_back(fixes, &fix);
			}
			break;
		}
		case OBS_DATA_OBJECT: {
			obs_data_t *obj = obs_data_item_get_obj(it);
			make_utf8_valid_depth(obj, depth + 1);
			obs_data_release(obj);
			break;
		}
		case OBS_DATA_ARRAY: {
			obs_data_array_t *arr = obs_data_item_get_array(it);
			if (arr) {
				make_array_utf8_valid(arr, depth);
				obs_data_array_release(arr);
			}
			break;
		}
		default:
			break;
		}
	}
	for (size_t i = 0; i < fixes.num; ++i) {
		obs_data_set_string(data, fixes.array[i].name, fixes.array[i].value);
		bfree(fixes.array[i].name);
		bfree(fixes.array[i].value);
	}
	da_free(fixes);
}

void mfd_vendor_make_utf8_valid(obs_data_t *data)
{
	make_utf8_valid_depth(data, 0);
}

/* A present parameter of the wrong JSON type (a string, a bool, an object) would read as 0 and move the slot to 0 %:
 * refuse it instead. Absence is reported by the caller as missing_parameter. */
static bool request_number_or_error(obs_data_t *request_data, obs_data_t *response_data, const char *name)
{
	obs_data_item_t *item = obs_data_item_byname(request_data, name);
	const bool ok = item && obs_data_item_gettype(item) == OBS_DATA_NUMBER;
	obs_data_item_release(&item);
	if (!ok) {
		char sentence[128];
		snprintf(sentence, sizeof(sentence), "Parameter '%s' must be a number.", name);
		set_error_comment(response_data, "invalid_parameter", sentence);
	}
	return ok;
}

/* The same for a true / false parameter: "afv":"no" would read as false and switch the setting off. */
static bool request_bool_or_error(obs_data_t *request_data, obs_data_t *response_data, const char *name)
{
	obs_data_item_t *item = obs_data_item_byname(request_data, name);
	const bool ok = item && obs_data_item_gettype(item) == OBS_DATA_BOOLEAN;
	obs_data_item_release(&item);
	if (!ok) {
		char sentence[128];
		snprintf(sentence, sizeof(sentence), "Parameter '%s' must be a boolean.", name);
		set_error_comment(response_data, "invalid_parameter", sentence);
	}
	return ok;
}

/* Optional parameters: each one that is present must have its type (C-05). False, with the error set, otherwise. */
static bool request_optional_types_or_error(obs_data_t *request_data, obs_data_t *response_data,
					    const char *const *numbers, size_t number_count, const char *const *bools,
					    size_t bool_count)
{
	if (!request_data) {
		return true;
	}
	for (size_t i = 0U; i < number_count; ++i) {
		if (obs_data_has_user_value(request_data, numbers[i]) &&
		    !request_number_or_error(request_data, response_data, numbers[i])) {
			return false;
		}
	}
	for (size_t i = 0U; i < bool_count; ++i) {
		if (obs_data_has_user_value(request_data, bools[i]) &&
		    !request_bool_or_error(request_data, response_data, bools[i])) {
			return false;
		}
	}
	return true;
}

/* The same for a text parameter: "source_a":5 would read as "" and clear the strip's source. */
static bool request_optional_strings_or_error(obs_data_t *request_data, obs_data_t *response_data,
					      const char *const *names, size_t count)
{
	if (!request_data) {
		return true;
	}
	for (size_t i = 0U; i < count; ++i) {
		if (!obs_data_has_user_value(request_data, names[i])) {
			continue;
		}
		obs_data_item_t *item = obs_data_item_byname(request_data, names[i]);
		const bool ok = item && obs_data_item_gettype(item) == OBS_DATA_STRING;
		obs_data_item_release(&item);
		if (!ok) {
			char sentence[128];
			snprintf(sentence, sizeof(sentence), "Parameter '%s' must be a string.", names[i]);
			set_error_comment(response_data, "invalid_parameter", sentence);
			return false;
		}
	}
	return true;
}

static void set_error_msg(obs_data_t *response_data, const struct mfd_msg *msg)
{
	char sentence[256];
	mfd_msg_format_english(msg, sentence, sizeof(sentence));
	set_error_comment(response_data, mfd_msg_slug(msg->code), sentence);
}

static void set_proc_reason(calldata_t *cd, const char *reason_code, const char *reason)
{
	calldata_set_string(cd, "reason", reason ? reason : "");
	calldata_set_string(cd, "reason_code", reason_code ? reason_code : "");
}

/* Caller holds the engine lock, so validation and the subsequent write are atomic. */
static bool validate_slot_movement_locked(struct mfd_engine *eng, struct mfd_fader_slot *slot, int slot_index,
					  obs_data_t *response_data)
{
	if (eng->setup_session.active && eng->setup_session.slot_index == slot_index) {
		set_error_comment(response_data, mfd_msg_slug(MFD_MSG_STRIP_PAUSED_IN_SETUP),
				  "This strip is paused while Set up is open.");
		return false;
	}
	if (!mfd_engine_is_slot_writable(eng, slot)) {
		char reason[160] = {0};
		struct mfd_msg reason_msg;
		mfd_engine_get_slot_status_msg(eng, slot, NULL, 0U, NULL, reason, sizeof(reason), &reason_msg);
		if (reason[0]) {
			set_error_comment(response_data, mfd_msg_slug(reason_msg.code), reason);
		} else {
			set_error_comment(response_data, "slot_unavailable",
					  "This slot is unavailable. Review its assignment in Midi Fadester.");
		}
		return false;
	}
	return true;
}

static int resolve_slot_or_error(obs_data_t *request_data, obs_data_t *response_data)
{
	const char *slot_id = request_data ? obs_data_get_string(request_data, "slot") : NULL;
	if (!slot_id || !*slot_id) {
		set_error_comment(
			response_data, "missing_parameter",
			"Missing required 'slot' id. Valid slots: crossfader, fader_1 .. fader_8, master, fx_1 .. fx_8.");
		return -1;
	}
	int idx = mfd_slot_index_for_id(slot_id);
	if (idx < 0 || idx >= MFD_MAX_FADER_SLOTS) {
		char msg[224];
		snprintf(msg, sizeof(msg),
			 "Slot '%s' does not exist. Valid slots: crossfader, fader_1 .. fader_8, master, fx_1 .. fx_8.",
			 slot_id);
		set_error_comment(response_data, "unknown_slot", msg);
		return -1;
	}
	return idx;
}

static const char *takeover_pending_str(const struct mfd_takeover *t)
{
	if (!t || t->state != MFD_TAKEOVER_WAITING) {
		return "none";
	}
	if (t->hint == MFD_HINT_MOVE_UP) {
		return "up";
	}
	if (t->hint == MFD_HINT_MOVE_DOWN) {
		return "down";
	}
	return "none";
}

static void populate_slot_data(const struct mfd_engine *eng, const struct mfd_fader_slot *s, obs_data_t *out)
{
	char dyn_label[128] = {0};
	bool available = false;
	char reason[160] = {0};
	struct mfd_msg reason_msg;
	char disp_val[64] = {0};
	char english_name[MFD_SLOT_LABEL_MAX] = {0};
	mfd_engine_get_slot_status_msg(eng, s, dyn_label, sizeof(dyn_label), &available, reason, sizeof(reason),
				       &reason_msg);
	mfd_engine_format_slot_display_value(s, s->last_applied_val, disp_val, sizeof(disp_val));
	const int slot_index = (int)(s - eng->fader_slots);
	if (slot_index >= 0 && slot_index < MFD_MAX_FADER_SLOTS) {
		mfd_engine_slot_english_label(eng, slot_index, english_name, sizeof(english_name));
	} else {
		snprintf(english_name, sizeof(english_name), "%s", s->label);
	}

	obs_data_set_string(out, "id", s->id);
	obs_data_set_string(out, "name", english_name);
	obs_data_set_string(out, "kind", s->kind);
	obs_data_set_bool(out, "enabled", s->enabled);
	obs_data_set_string(out, "target_mode", mfd_target_mode_to_string(s->target_type));
	obs_data_set_string(out, "scene", (s->scene_name[0] != '\0') ? s->scene_name : s->resolved_scene_name);
	obs_data_set_string(out, "source_a", s->source_a_name);
	obs_data_set_bool(out, "follows_scene", s->auto_follow);
	obs_data_set_string(out, "source_b", s->source_b_name);
	obs_data_set_string(out, "filter_name", s->filter_name);
	obs_data_set_string(out, "filter_prop", s->filter_prop);
	obs_data_set_double(out, "from_val", s->filter_from_val);
	obs_data_set_double(out, "to_val", s->filter_to_val);
	obs_data_set_bool(out, "bypass_at_zero", s->filter_bypass_at_zero);
	obs_data_set_string(out, "curve", mfd_curve_to_string(s->curve));
	obs_data_set_bool(out, "afv", s->audio_follows_video);
	obs_data_set_double(out, "value", (double)s->last_applied_val);
	obs_data_set_string(out, "display_value", disp_val);
	obs_data_set_int(out, "cal_min", s->cal.cal_min);
	obs_data_set_int(out, "cal_max", s->cal.cal_max);
	obs_data_set_string(out, "takeover_pending", takeover_pending_str(&s->takeover));
	obs_data_set_bool(out, "parked", s->takeover.state == MFD_TAKEOVER_PARKED);
	obs_data_set_string(out, "label", dyn_label);
	obs_data_set_bool(out, "available", available);
	obs_data_set_string(out, "reason", reason);
	obs_data_set_string(out, "reason_code", mfd_msg_slug(reason_msg.code));
}

void mfd_vendor_set_event_sink(mfd_vendor_event_sink_fn fn, void *user_data)
{
	os_atomic_store_bool(&g_vendor_shutting_down, false);
	g_event_sink = fn;
	g_event_sink_user_data = user_data;
}

static void emit_vendor_event(const char *event_name, obs_data_t *event_data)
{
	if (!event_name || !event_data || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	/* obs-websocket writes events in strict UTF-8 mode and nothing catches its error: a strip label cut inside a
	 * character would end the OBS process (C-01) */
	mfd_vendor_make_utf8_valid(event_data);
	if (g_event_sink) {
		g_event_sink(event_name, event_data, g_event_sink_user_data);
	}
	if (g_vendor && obs_get_proc_handler()) {
		obs_websocket_vendor_emit_event(g_vendor, event_name, event_data);
	}
}

void mfd_vendor_emit_fader_changed_ex(const char *slot_id, float value, const char *display_value, const char *origin)
{
	if (!slot_id || !*slot_id || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	float clamped = mfd_clamp01(value);
	const char *orig = (origin && *origin) ? origin : "api";
	char fallback_disp[32] = {0};
	const char *disp = (display_value && *display_value) ? display_value : fallback_disp;
	if (!display_value || !*display_value) {
		snprintf(fallback_disp, sizeof(fallback_disp), "%d%%", (int)lroundf(clamped * 100.0f));
	}

	/* 1. Emit in-process signal `midi_fadester_fader_changed` */
	if (g_bridge_sh) {
		struct calldata cd;
		calldata_init(&cd);
		calldata_set_string(&cd, "slot", slot_id);
		calldata_set_float(&cd, "value", (double)clamped);
		calldata_set_string(&cd, "origin", orig);
		calldata_set_string(&cd, "display_value", disp);
		signal_handler_signal(g_bridge_sh, "midi_fadester_fader_changed", &cd);
		calldata_free(&cd);
	}

	/* 2. Emit obs-websocket vendor event `fader_changed` */
	obs_data_t *ev = obs_data_create();
	obs_data_set_string(ev, "slot", slot_id);
	obs_data_set_double(ev, "value", (double)clamped);
	obs_data_set_string(ev, "display_value", disp);
	obs_data_set_string(ev, "origin", orig);
	emit_vendor_event("fader_changed", ev);
	obs_data_release(ev);
}

void mfd_vendor_emit_fader_changed(const char *slot_id, float value, const char *origin)
{
	mfd_vendor_emit_fader_changed_ex(slot_id, value, NULL, origin);
}

void mfd_vendor_emit_vjster_action(const char *action, int steps)
{
	if (!action || !*action || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	obs_data_t *ev = obs_data_create();
	obs_data_set_string(ev, "action", action);
	if (steps != 0) {
		obs_data_set_int(ev, "steps", steps);
	}
	obs_data_set_string(ev, "origin", "apc40");
	emit_vendor_event("vjster_action", ev);
	obs_data_release(ev);
}

void mfd_vendor_emit_vjster_rate(double rate)
{
	if (!(rate >= 0.25 && rate <= 4.0) || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	obs_data_t *ev = obs_data_create();
	obs_data_set_string(ev, "action", "vjster.speed.set");
	obs_data_set_double(ev, "rate", rate);
	obs_data_set_string(ev, "origin", "desk");
	emit_vendor_event("vjster_action", ev);
	obs_data_release(ev);
}

void mfd_vendor_emit_state_changed(struct mfd_engine *eng)
{
	if (!eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	obs_data_t *ev = obs_data_create();
	mfd_vendor_handle_get_state(NULL, ev, eng);
	emit_vendor_event("state_changed", ev);
	obs_data_release(ev);
}

/*
 * Visual Sidechain polls this every frame from its filters' video_tick (the audio tap, before it enters the graphics
 * context) and the Tape Deck's tick; its render callbacks only read the values it has already fetched. It takes the
 * engine lock, and the engine may create its opacity filter (which enters the graphics context) under that lock, so
 * this must never be called from a render callback or anywhere else that holds the graphics context.
 */
static void proc_get_slot_value(void *data, calldata_t *cd)
{
	struct mfd_engine *eng = (struct mfd_engine *)data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!cd || !eng) {
		return;
	}
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		calldata_set_float(cd, "value", 0.0);
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "shutting_down", "Midi Fadester is shutting down.");
		return;
	}

	const char *slot_id = calldata_string(cd, "slot");
	if (!slot_id || !*slot_id) {
		slot_id = calldata_string(cd, "slot_id");
	}
	int idx = mfd_slot_index_for_id(slot_id);
	if (idx < 0 || idx >= MFD_MAX_FADER_SLOTS) {
		char msg[224];
		snprintf(msg, sizeof(msg),
			 "Slot '%s' does not exist. Valid slots: crossfader, fader_1 .. fader_8, master, fx_1 .. fx_8.",
			 (slot_id && *slot_id) ? slot_id : "");
		calldata_set_float(cd, "value", 0.0);
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "unknown_slot", msg);
		return;
	}

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		calldata_set_float(cd, "value", 0.0);
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "shutting_down", "Midi Fadester is shutting down.");
		return;
	}

	const struct mfd_fader_slot *s = &eng->fader_slots[idx];
	double val = (double)s->last_applied_val;
	bool available = false;
	char reason[160] = {0};
	struct mfd_msg reason_msg;
	mfd_engine_get_slot_status_msg(eng, s, NULL, 0, &available, reason, sizeof(reason), &reason_msg);
	UNUSED_PARAMETER(available);
	mfd_engine_unlock(eng);

	calldata_set_float(cd, "value", val);
	calldata_set_bool(cd, "ok", true);
	calldata_set_bool(cd, "success", true);
	set_proc_reason(cd, mfd_msg_slug(reason_msg.code), reason);
}

static void proc_set_fader_value(void *data, calldata_t *cd)
{
	struct mfd_engine *eng = (struct mfd_engine *)data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!cd || !eng) {
		return;
	}
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "shutting_down", "Midi Fadester is shutting down.");
		return;
	}

	const char *slot_id = calldata_string(cd, "slot");
	int idx = mfd_slot_index_for_id(slot_id);
	if (idx < 0 || idx >= MFD_MAX_FADER_SLOTS) {
		char msg[224];
		snprintf(msg, sizeof(msg),
			 "Slot '%s' does not exist. Valid slots: crossfader, fader_1 .. fader_8, master, fx_1 .. fx_8.",
			 (slot_id && *slot_id) ? slot_id : "");
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "unknown_slot", msg);
		return;
	}

	double raw_val = 0.0;
	if (!calldata_get_float(cd, "value", &raw_val) || !isfinite(raw_val)) {
		/* no "value" would read as 0 and take the strip to 0 % (C-05) */
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "missing_parameter", "Missing required 'value' parameter (0.0 to 1.0).");
		return;
	}
	float val = clamp_request_double(raw_val, 0.0, 1.0);
	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "shutting_down", "Midi Fadester is shutting down.");
		return;
	}
	/* One decision tree for "set a strip's value" (C-10): the engine's, which the obs-websocket request uses too.
	 * This proc had a copy of its own that had drifted: at a rail it applied the output and sent fader_changed
	 * again on every call. */
	struct mfd_msg set_msg;
	if (!mfd_engine_set_slot_value_msg(eng, idx, val, false, "api", &set_msg)) {
		char reason[160] = {0};
		mfd_msg_format_english(&set_msg, reason, sizeof(reason));
		mfd_engine_unlock(eng);
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, mfd_msg_slug(set_msg.code), reason);
		return;
	}

	mfd_engine_mark_ui_dirty(eng, false);
	mfd_engine_unlock(eng);

	calldata_set_bool(cd, "ok", true);
	calldata_set_bool(cd, "success", true);
	set_proc_reason(cd, "", "");
}

/* libobs has no way to remove a proc, and Visual Sidechain (or a script) may call these on any thread up to the end:
 * they run inside the same gate as the obs-websocket requests, so shutdown waits for a call already inside and a later
 * one turns back, saying so, without touching the engine. */
static void proc_turned_back(calldata_t *cd)
{
	if (cd) {
		calldata_set_float(cd, "value", 0.0);
		calldata_set_bool(cd, "ok", false);
		calldata_set_bool(cd, "success", false);
		set_proc_reason(cd, "shutting_down", "Midi Fadester is shutting down.");
	}
}

static void proc_get_slot_value_gated(void *data, calldata_t *cd)
{
	if (!mfd_call_gate_enter(&g_vendor_gate)) {
		proc_turned_back(cd);
		return;
	}
	proc_get_slot_value(data, cd);
	MFD_GATE_PROBE();
	mfd_call_gate_leave(&g_vendor_gate);
}

static void proc_set_fader_value_gated(void *data, calldata_t *cd)
{
	if (!mfd_call_gate_enter(&g_vendor_gate)) {
		proc_turned_back(cd);
		return;
	}
	proc_set_fader_value(data, cd);
	MFD_GATE_PROBE();
	mfd_call_gate_leave(&g_vendor_gate);
}

bool mfd_bridge_register_with_handlers(proc_handler_t *ph, signal_handler_t *sh, struct mfd_engine *eng)
{
	os_atomic_store_bool(&g_vendor_shutting_down, false);
	mfd_call_gate_open(&g_vendor_gate);
	g_bridge_sh = sh;

	if (ph) {
		proc_handler_add(
			ph,
			"void midi_fadester_get_slot_value(in string slot, out float value, out bool ok, out string reason)",
			proc_get_slot_value_gated, eng);
		proc_handler_add(
			ph,
			"void midi_fadester_set_fader_value(in string slot, in float value, out bool ok, out string reason)",
			proc_set_fader_value_gated, eng);
	}

	if (sh) {
		signal_handler_add(
			sh,
			"void midi_fadester_fader_changed(string slot, float value, string origin, string display_value)");
	}

	return (ph != NULL) && (sh != NULL);
}

/*
 * An obs-websocket request runs on obs-websocket's thread, outside every libobs callback and with no libobs lock
 * held, so scene changes queued since the last video tick can be applied here first: the reply (availability,
 * whether a write is allowed) then matches OBS as it is now, not as it was a frame ago. request_data is NULL when
 * Midi Fadester builds a state_changed event itself; that path applies nothing.
 */
static void sync_scene_graph_for_request(struct mfd_engine *eng, const obs_data_t *request_data)
{
	/*
	 * Skipped on the graphics thread (its own tick drains first) and where this thread already holds the engine
	 * lock. One case cannot be detected: a request issued synchronously from a script's libobs signal handler, with
	 * libobs holding its own lock. That caller was already exposed before this drain existed, because every handler
	 * below takes the engine lock and reads the scene graph under it; this drain adds no new kind of wait.
	 */
	if (eng && request_data && gs_get_context() == NULL && !mfd_engine_held_by_current_thread(eng)) {
		mfd_engine_process_scene_graph_changes(eng);
	}
}

void mfd_vendor_handle_get_state(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	UNUSED_PARAMETER(request_data);
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}

	obs_data_set_string(response_data, "version", PLUGIN_VERSION);

	obs_data_t *build = obs_data_create();
	obs_data_set_string(build, "commit", PLUGIN_GIT_COMMIT);
	obs_data_set_string(build, "built_at", PLUGIN_BUILT_AT);
	obs_data_set_obj(response_data, "build", build);
	obs_data_release(build);

	obs_data_set_int(response_data, "api_version", MFD_API_VERSION);
	obs_data_set_bool(response_data, "studio_mode", mfd_engine_is_studio_mode_active(eng));

	const struct mfd_controller_profile_def *pdef = mfd_profile_get_def(mfd_engine_get_active_profile(eng));
	obs_data_set_string(response_data, "profile", pdef ? pdef->slug : "apc40mk2");
	obs_data_set_string(response_data, "profile_display_name", pdef ? pdef->display_name : "Akai APC40 mkII");
	obs_data_set_string(response_data, "profile_tier",
			    mfd_profile_tier_to_string(pdef ? pdef->tier : MFD_PROFILE_TIER_VERIFIED));

	obs_data_t *dev = obs_data_create();
	obs_data_set_string(dev, "name",
			    eng->midi_dev.is_open ? eng->midi_dev.opened_name : eng->configured_device_name);
	obs_data_set_bool(dev, "connected", eng->midi_dev.is_open);
	obs_data_set_string(dev, "error", eng->midi_dev.last_error);
	obs_data_set_string(dev, "error_code",
			    eng->midi_dev.last_error[0] != '\0' ? mfd_winmm_error_slug(eng->midi_dev.error_kind) : "");
	obs_data_set_int(dev, "winmm_code", (long long)eng->midi_dev.error_code);
	obs_data_set_obj(response_data, "device", dev);
	obs_data_release(dev);

	/* The controller apps that said hello ("presence") and have not run out: {"streamdeck", "opendeck", "companion"}.
	 * Fadester Companion's Controller light reads it (a plugin running and talking to OBS, not hardware plugged in). */
	const unsigned apps_mask = mfd_presence_mask(&eng->presence, os_gettime_ns());
	obs_data_t *apps = obs_data_create();
	for (int a = 0; a < MFD_PRESENCE_APP_COUNT; a++) {
		obs_data_set_bool(apps, mfd_presence_app_id((enum mfd_presence_app)a), (apps_mask & (1u << a)) != 0);
	}
	obs_data_set_obj(response_data, "apps", apps);
	obs_data_release(apps);

	obs_data_array_t *arr = obs_data_array_create();
	for (int i = 0; i < MFD_MAX_FADER_SLOTS; ++i) {
		obs_data_t *item = obs_data_create();
		populate_slot_data(eng, &eng->fader_slots[i], item);
		obs_data_array_push_back(arr, item);
		obs_data_release(item);
	}
	obs_data_set_array(response_data, "slots", arr);
	obs_data_array_release(arr);

	/* APC40 mkII VJ pads (additive, api_version stays 1): per strip 1..8 its blend, punch mode, flash, fade, eye and
	 * whether it follows the scene on air; the Scene Launch scenes; Visual Sidechain's panic as last answered. */
	obs_data_t *vj = obs_data_create();
	obs_data_set_bool(vj, "enabled", mfd_engine_vj_buttons_enabled(eng));
	obs_data_set_int(vj, "fade_ms", mfd_engine_vj_fade_ms(eng));
	obs_data_set_bool(vj, "lights", mfd_winmm_has_output(&eng->midi_dev));
	obs_data_set_bool(vj, "vs_panic", eng->vs_panic);
	static const char *const k_scene_state[] = {"none", "idle", "preview", "program"};
	obs_data_array_t *scenes = obs_data_array_create();
	for (int j = 0; j < eng->cached_scene_count && j < (int)MFD_VJ_SCENES; ++j) {
		obs_data_t *sc = obs_data_create();
		obs_data_set_string(sc, "name", eng->cached_scenes[j]);
		int stv = (int)eng->vj.scene[j];
		obs_data_set_string(sc, "state", (stv >= 0 && stv <= 3) ? k_scene_state[stv] : "none");
		obs_data_array_push_back(scenes, sc);
		obs_data_release(sc);
	}
	obs_data_set_array(vj, "scenes", scenes);
	obs_data_array_release(scenes);
	obs_data_array_t *strips = obs_data_array_create();
	for (unsigned i = 0; i < MFD_VJ_STRIPS; ++i) {
		obs_data_t *st = obs_data_create();
		obs_data_set_bool(st, "has_layer", (eng->vj.has_layer & (1U << i)) != 0);
		obs_data_set_string(st, "blend", mfd_vj_blend_id(eng->vj.current[i]));
		obs_data_set_string(st, "punch", mfd_vj_blend_id(eng->vj.punch[i]));
		obs_data_set_bool(st, "flashing", (eng->vj.flashing & (1U << i)) != 0);
		obs_data_set_bool(st, "faded", (eng->vj.faded & (1U << i)) != 0);
		obs_data_set_bool(st, "blackout", (eng->vj.blackout & (1U << i)) != 0);
		obs_data_set_bool(st, "hidden", (eng->vj.hidden & (1U << i)) != 0);
		obs_data_set_bool(st, "follows_scene", eng->fader_slots[i + 1U].auto_follow);
		obs_data_array_push_back(strips, st);
		obs_data_release(st);
	}
	obs_data_set_array(vj, "strips", strips);
	obs_data_array_release(strips);
	obs_data_set_obj(response_data, "vj_pads", vj);
	obs_data_release(vj);

	mfd_engine_unlock(eng);
}

void mfd_vendor_handle_set_fader_value(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	int idx = resolve_slot_or_error(request_data, response_data);
	if (idx < 0) {
		return;
	}
	if (!obs_data_has_user_value(request_data, "value")) {
		set_error_comment(response_data, "missing_parameter",
				  "Missing required 'value' parameter (0.0 to 1.0).");
		return;
	}
	if (!request_number_or_error(request_data, response_data, "value")) {
		return;
	}
	{
		static const char *const bools[] = {"release"}; /* "release":"true" would read as false */
		if (!request_optional_types_or_error(request_data, response_data, NULL, 0U, bools, 1U)) {
			return;
		}
	}

	float val = clamp_request_double(obs_data_get_double(request_data, "value"), 0.0, 1.0);
	bool release = obs_data_get_bool(request_data, "release");

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}
	struct mfd_fader_slot *slot = &eng->fader_slots[idx];
	if (!validate_slot_movement_locked(eng, slot, idx, response_data)) {
		mfd_engine_unlock(eng);
		return;
	}
	bool was_parked = (slot->takeover.state == MFD_TAKEOVER_PARKED) ||
			  (slot->target_type == MFD_TARGET_TBAR && slot->tbar_state == MFD_TBAR_PARKED);
	bool prev_upper = slot->takeover.parked_at_upper_rail;

	slot->auto_fade_active = false;
	slot->auto_fade_is_reset_fx = false;
	slot->pending_clean_apply_on_avail = false;
	slot->tbar_midi_active = false;
	slot->tbar_from_idle_band = false;
	slot->takeover.dial_reversed = false;

	if (slot->target_type == MFD_TARGET_TBAR) {
		if (release || mfd_tbar_is_in_target_rail_zone(val, false)) {
			if (!was_parked) {
				if (slot->tbar_state == MFD_TBAR_IDLE) {
					mfd_engine_unlatch_tbar(eng);
				}
				mfd_engine_apply_slot_output_ex(eng, slot, 1.0f, true);
				mfd_engine_notify_fader_changed(eng, idx, "api");
				if (was_parked != (slot->takeover.state == MFD_TAKEOVER_PARKED)) {
					mfd_engine_notify_state_changed(eng);
				}
			}
		} else if (mfd_tbar_is_in_origin_rail_zone(val, false)) {
			if (slot->tbar_state == MFD_TBAR_THROWING) {
				mfd_engine_apply_tbar_abort(eng, slot);
				mfd_engine_notify_fader_changed(eng, idx, "api");
				mfd_engine_notify_state_changed(eng);
			} else if (was_parked) {
				mfd_engine_unlatch_tbar(eng);
				slot->tbar_state = MFD_TBAR_IDLE;
				mfd_takeover_unpark_from_api(&slot->takeover, 0.0f);
				mfd_smoother_reset(&slot->smoother, 0.0f);
				slot->last_applied_val = 0.0f;
				mfd_engine_notify_fader_changed(eng, idx, "api");
				mfd_engine_notify_state_changed(eng);
			}
		} else {
			if (was_parked || slot->tbar_state == MFD_TBAR_IDLE) {
				mfd_engine_unlatch_tbar(eng);
			}
			slot->tbar_state = MFD_TBAR_THROWING;
			mfd_takeover_unpark_from_api(&slot->takeover, val);
			mfd_smoother_reset(&slot->smoother, val);
			mfd_engine_apply_slot_output_ex(eng, slot, val, false);
			mfd_engine_notify_fader_changed(eng, idx, "api");
			if (was_parked != (slot->takeover.state == MFD_TAKEOVER_PARKED)) {
				mfd_engine_notify_state_changed(eng);
			}
		}
	} else {
		bool at_upper = (val >= 1.0f) || (release && val >= 0.5f);
		bool at_lower = (val <= 0.0f) || (release && val < 0.5f);
		if (slot->takeover.two_rail_mode && (at_upper || at_lower)) {
			float rail_val = at_upper ? 1.0f : 0.0f;
			if (!(was_parked && prev_upper == at_upper &&
			      fabsf(slot->last_applied_val - rail_val) < 1e-5f)) {
				mfd_smoother_reset(&slot->smoother, rail_val);
				mfd_engine_apply_slot_output_ex(eng, slot, rail_val, false);
				mfd_takeover_notify_rail_completed(&slot->takeover, at_upper, rail_val);
				mfd_engine_notify_fader_changed(eng, idx, "api");
				mfd_engine_notify_state_changed(eng);
			}
		} else {
			mfd_takeover_unpark_from_api(&slot->takeover, val);
			mfd_smoother_reset(&slot->smoother, val);
			mfd_engine_apply_slot_output_ex(eng, slot, val, false);
			mfd_engine_notify_fader_changed(eng, idx, "api");
			if (was_parked != (slot->takeover.state == MFD_TAKEOVER_PARKED)) {
				mfd_engine_notify_state_changed(eng);
			}
		}
	}

	mfd_engine_mark_ui_dirty(eng, false);
	obs_data_set_string(response_data, "slot", slot->id);
	obs_data_set_double(response_data, "value", (double)slot->last_applied_val);
	mfd_engine_unlock(eng);
}

void mfd_vendor_handle_nudge_fader(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	int idx = resolve_slot_or_error(request_data, response_data);
	if (idx < 0) {
		return;
	}
	if (!obs_data_has_user_value(request_data, "delta")) {
		set_error_comment(response_data, "missing_parameter",
				  "Missing required 'delta' parameter (-1.0 to 1.0).");
		return;
	}
	if (!request_number_or_error(request_data, response_data, "delta")) {
		return;
	}

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}
	struct mfd_fader_slot *slot = &eng->fader_slots[idx];
	if (!validate_slot_movement_locked(eng, slot, idx, response_data)) {
		mfd_engine_unlock(eng);
		return;
	}
	float delta = clamp_request_double(obs_data_get_double(request_data, "delta"), -1.0, 1.0);
	bool was_parked = (slot->takeover.state == MFD_TAKEOVER_PARKED) ||
			  (slot->target_type == MFD_TARGET_TBAR && slot->tbar_state == MFD_TBAR_PARKED);

	slot->auto_fade_active = false;
	slot->auto_fade_is_reset_fx = false;
	slot->pending_clean_apply_on_avail = false;
	slot->tbar_midi_active = false;
	slot->tbar_from_idle_band = false;

	if (slot->target_type == MFD_TARGET_TBAR) {
		if (!(was_parked && fabsf(delta) <= 1e-6f)) {
			float eff_delta = delta;
			if (was_parked) {
				slot->takeover.dial_reversed = (delta < 0.0f);
				eff_delta = fabsf(delta);
				mfd_engine_unlatch_tbar(eng);
				slot->tbar_state = MFD_TBAR_IDLE;
			} else if (slot->takeover.dial_reversed) {
				eff_delta = -delta;
			}
			float val = mfd_clamp01(slot->last_applied_val + eff_delta);
			if (mfd_tbar_is_in_target_rail_zone(val, false)) {
				if (slot->tbar_state == MFD_TBAR_IDLE) {
					mfd_engine_unlatch_tbar(eng);
				}
				mfd_takeover_unpark_from_api(&slot->takeover, val);
				mfd_smoother_reset(&slot->smoother, 1.0f);
				mfd_engine_apply_slot_output_ex(eng, slot, 1.0f, true);
			} else if (mfd_tbar_is_in_origin_rail_zone(val, false)) {
				mfd_takeover_unpark_from_api(&slot->takeover, 0.0f);
				mfd_smoother_reset(&slot->smoother, 0.0f);
				if (slot->tbar_state == MFD_TBAR_THROWING) {
					mfd_engine_apply_tbar_abort(eng, slot);
				} else {
					slot->tbar_state = MFD_TBAR_IDLE;
					slot->last_applied_val = 0.0f;
				}
			} else {
				if (slot->tbar_state == MFD_TBAR_IDLE) {
					mfd_engine_unlatch_tbar(eng);
				}
				slot->tbar_state = MFD_TBAR_THROWING;
				mfd_takeover_unpark_from_api(&slot->takeover, val);
				mfd_smoother_reset(&slot->smoother, val);
				mfd_engine_apply_slot_output(eng, slot, val);
			}
			mfd_engine_notify_fader_changed(eng, idx, "api");
			if (was_parked != (slot->takeover.state == MFD_TAKEOVER_PARKED)) {
				mfd_engine_notify_state_changed(eng);
			}
		}
	} else {
		slot->takeover.dial_reversed = false;
		float val = mfd_clamp01(slot->last_applied_val + delta);
		mfd_takeover_unpark_from_api(&slot->takeover, val);
		mfd_smoother_reset(&slot->smoother, val);
		mfd_engine_apply_slot_output(eng, slot, val);
		if (!was_parked && slot->takeover.two_rail_mode && (val >= 1.0f || val <= 0.0f)) {
			mfd_takeover_notify_rail_completed(&slot->takeover, val >= 1.0f, val);
		}
		mfd_engine_notify_fader_changed(eng, idx, "api");
		if (was_parked != (slot->takeover.state == MFD_TAKEOVER_PARKED)) {
			mfd_engine_notify_state_changed(eng);
		}
	}

	mfd_engine_mark_ui_dirty(eng, false);
	obs_data_set_string(response_data, "slot", slot->id);
	obs_data_set_double(response_data, "value", (double)slot->last_applied_val);
	mfd_engine_unlock(eng);
}

void mfd_vendor_handle_auto_fade(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	int idx = resolve_slot_or_error(request_data, response_data);
	if (idx < 0) {
		return;
	}
	if (!obs_data_has_user_value(request_data, "to") || !obs_data_has_user_value(request_data, "ms")) {
		set_error_comment(response_data, "missing_parameter",
				  "Missing required 'to' (0.0..1.0) or 'ms' (50..20000) parameter.");
		return;
	}
	if (!request_number_or_error(request_data, response_data, "to") ||
	    !request_number_or_error(request_data, response_data, "ms")) {
		return;
	}

	long long ms = obs_data_get_int(request_data, "ms");
	if (ms < 50 || ms > 20000) {
		set_error_comment(response_data, "invalid_parameter",
				  "Invalid 'ms' duration. Specify a fade duration between 50 and 20000 ms.");
		return;
	}

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}
	struct mfd_fader_slot *slot = &eng->fader_slots[idx];
	if (!validate_slot_movement_locked(eng, slot, idx, response_data)) {
		mfd_engine_unlock(eng);
		return;
	}
	float to_val = clamp_request_double(obs_data_get_double(request_data, "to"), 0.0, 1.0);
	bool was_parked = (slot->takeover.state == MFD_TAKEOVER_PARKED) ||
			  (slot->target_type == MFD_TARGET_TBAR && slot->tbar_state == MFD_TBAR_PARKED);

	if (was_parked) {
		if (slot->target_type == MFD_TARGET_TBAR && to_val <= 0.0f && slot->last_applied_val <= 0.0f) {
			slot->auto_fade_active = false;
			slot->tbar_midi_active = false;
			obs_data_set_string(response_data, "slot", slot->id);
			mfd_engine_unlock(eng);
			return;
		}
		if (slot->target_type != MFD_TARGET_TBAR &&
		    ((slot->takeover.parked_at_upper_rail && to_val >= 1.0f) ||
		     (!slot->takeover.parked_at_upper_rail && to_val <= 0.0f)) &&
		    fabsf(slot->last_applied_val - to_val) < 1e-5f) {
			slot->auto_fade_active = false;
			slot->tbar_midi_active = false;
			obs_data_set_string(response_data, "slot", slot->id);
			mfd_engine_unlock(eng);
			return;
		}
	}

	slot->auto_fade_from = slot->last_applied_val;
	slot->auto_fade_to = to_val;
	slot->auto_fade_duration_sec = (float)ms / 1000.0f;
	slot->auto_fade_elapsed_sec = 0.0f;
	slot->auto_fade_active = true;
	slot->auto_fade_is_reset_fx = false;
	slot->pending_clean_apply_on_avail = false;
	slot->tbar_midi_active = false;
	slot->tbar_from_idle_band = false;
	if (was_parked) {
		if (slot->target_type == MFD_TARGET_TBAR) {
			mfd_engine_unlatch_tbar(eng);
			slot->tbar_state = MFD_TBAR_IDLE;
		}
		mfd_takeover_unpark_from_api(&slot->takeover, slot->auto_fade_from);
		mfd_engine_notify_state_changed(eng);
	}

	mfd_engine_mark_ui_dirty(eng, false);
	obs_data_set_string(response_data, "slot", slot->id);
	mfd_engine_unlock(eng);
}

/* fill_from_scene {scene?, all?}: strips 1..8 that are empty (all: also Show or hide a layer strips) take the scene's
 * video sources, bottom first, and follow the scene on air from then on. */
void mfd_vendor_handle_fill_from_scene(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);
	const char *scene = NULL;
	if (request_data && obs_data_has_user_value(request_data, "scene")) {
		obs_data_item_t *it = obs_data_item_byname(request_data, "scene");
		bool is_string = it && obs_data_item_gettype(it) == OBS_DATA_STRING;
		obs_data_item_release(&it);
		if (!is_string) {
			/* "error" holds the code for this request, as it always has; error_code is set as everywhere else */
			obs_data_set_string(response_data, "error", "invalid_parameter");
			obs_data_set_string(response_data, "comment", "Field 'scene' must be a scene name.");
			obs_data_set_string(response_data, "error_code", "invalid_parameter");
			return;
		}
		scene = obs_data_get_string(request_data, "scene");
	}
	{
		static const char *const bools[] = {"all"}; /* "all":"true" would read as false */
		if (!request_optional_types_or_error(request_data, response_data, NULL, 0U, bools, 1U)) {
			return;
		}
	}
	bool all = request_data && obs_data_get_bool(request_data, "all");
	enum mfd_fill_status st = MFD_FILL_NO_SCENE;
	char used[MFD_SOURCE_NAME_MAX] = {0};
	int n = mfd_engine_fill_strips_from_scene(eng, scene, true, all, &st, used, sizeof(used));
	if (st == MFD_FILL_NO_SCENE) {
		obs_data_set_string(response_data, "error", "scene_not_found");
		obs_data_set_string(response_data, "comment",
				    used[0] != '\0' ? "That scene is not in OBS." : "No scene is in Program.");
		obs_data_set_string(response_data, "error_code", "scene_not_found");
		return;
	}
	static const char *const k_status[] = {"ok", "no_scene", "no_empty_strips", "no_video_layers"};
	obs_data_set_string(response_data, "scene", used);
	obs_data_set_int(response_data, "filled", n);
	obs_data_set_string(response_data, "status", k_status[(int)st]);
}

static obs_data_t *call_visual_sidechain(const char *request_type, obs_data_t *request_data)
{
	if (!obs_websocket_ensure_ph()) {
		return NULL;
	}
	obs_data_t *outer = obs_data_create();
	obs_data_set_string(outer, "vendorName", "visual-sidechain");
	obs_data_set_string(outer, "requestType", request_type);
	if (request_data) {
		obs_data_set_obj(outer, "requestData", request_data);
	}
	struct obs_websocket_request_response *resp = obs_websocket_call_request("CallVendorRequest", outer);
	obs_data_release(outer);
	if (!resp) {
		return NULL;
	}
	obs_data_t *parsed = NULL;
	if (resp->status_code == 100 && resp->response_data) {
		obs_data_t *full = obs_data_create_from_json(resp->response_data);
		if (full) {
			parsed = obs_data_get_obj(full, "responseData");
			obs_data_release(full);
		}
	}
	obs_websocket_request_response_free(resp);
	return parsed;
}

bool mfd_vendor_visual_sidechain_panic_state(bool *out_panic)
{
	obs_data_t *now = call_visual_sidechain("get_safety", NULL);
	if (!now) {
		return false;
	}
	bool ok = !obs_data_has_user_value(now, "error") && obs_data_has_user_value(now, "panic");
	if (ok && out_panic) {
		*out_panic = obs_data_get_bool(now, "panic");
	}
	obs_data_release(now);
	return ok;
}

bool mfd_vendor_call_visual_sidechain_desk(const char *request, bool *out_panic)
{
	if (!request) {
		return false;
	}
	const char *req = request;
	obs_data_t *rd = obs_data_create();
	bool is_panic = strcmp(request, "panic") == 0;
	if (is_panic || strcmp(request, "lock_bpm") == 0) {
		/* Both toggle: ask how it is now first. */
		obs_data_t *now = call_visual_sidechain(is_panic ? "get_safety" : "get_signals", NULL);
		if (!now) {
			obs_data_release(rd);
			return false;
		}
		if (is_panic) {
			req = obs_data_get_bool(now, "panic") ? "restore" : "panic";
		} else {
			obs_data_set_bool(rd, "locked", !obs_data_get_bool(now, "bpm_locked"));
		}
		obs_data_release(now);
	}
	obs_data_t *resp = call_visual_sidechain(req, rd);
	obs_data_release(rd);
	if (!resp) {
		return false;
	}
	bool ok = !obs_data_has_user_value(resp, "error");
	if (ok && out_panic) {
		/* panic and restore answer with the safety state; trust it over the request's name. */
		*out_panic = obs_data_has_user_value(resp, "panic") ? obs_data_get_bool(resp, "panic")
								    : strcmp(req, "panic") == 0;
	}
	obs_data_release(resp);
	return ok;
}

void mfd_vendor_handle_set_slot(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	int idx = resolve_slot_or_error(request_data, response_data);
	if (idx < 0) {
		return;
	}
	{
		/* C-05: a number sent as a string or a bool would be read as 0, a bool sent as a string as false */
		static const char *const numbers[] = {"cal_min", "cal_max", "from_val", "to_val"};
		static const char *const bools[] = {"afv", "bypass_at_zero"}; /* "enabled" has its own check below */
		static const char *const strings[] = {"scene",       "source_a",    "source_b", "filter_name",
						      "filter_prop", "target_mode", "curve"};
		if (!request_optional_types_or_error(request_data, response_data, numbers,
						     sizeof(numbers) / sizeof(numbers[0]), bools,
						     sizeof(bools) / sizeof(bools[0])) ||
		    !request_optional_strings_or_error(request_data, response_data, strings,
						       sizeof(strings) / sizeof(strings[0]))) {
			return;
		}
	}

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}

	struct mfd_fader_slot *s = &eng->fader_slots[idx];
	bool was_enabled = s->enabled;
	enum mfd_target_type new_target = s->target_type;
	enum mfd_crossfade_curve new_curve = s->curve;
	bool has_target = obs_data_has_user_value(request_data, "target_mode");
	bool has_enabled = obs_data_has_user_value(request_data, "enabled");
	bool has_curve = obs_data_has_user_value(request_data, "curve");
	bool has_scene = obs_data_has_user_value(request_data, "scene");
	bool has_sa = obs_data_has_user_value(request_data, "source_a");
	bool has_sb = obs_data_has_user_value(request_data, "source_b");
	bool has_fn = obs_data_has_user_value(request_data, "filter_name");
	bool has_fp = obs_data_has_user_value(request_data, "filter_prop");
	bool has_from = obs_data_has_user_value(request_data, "from_val");
	bool has_to = obs_data_has_user_value(request_data, "to_val");
	bool has_bypass = obs_data_has_user_value(request_data, "bypass_at_zero");
	bool has_cal_min = obs_data_has_user_value(request_data, "cal_min");
	bool has_cal_max = obs_data_has_user_value(request_data, "cal_max");
	/* A job of the caller's own: it no longer follows the scene on air (set once the request is accepted). */
	enum mfd_target_type asked_target = s->target_type;
	if (has_target) {
		mfd_target_mode_from_string(obs_data_get_string(request_data, "target_mode"), &asked_target);
	}
	const bool stops_following =
		(has_target && asked_target != s->target_type) ||
		(has_scene && strcmp(obs_data_get_string(request_data, "scene"), s->scene_name) != 0) ||
		(has_sa && strcmp(obs_data_get_string(request_data, "source_a"), s->source_a_name) != 0) ||
		(has_sb && strcmp(obs_data_get_string(request_data, "source_b"), s->source_b_name) != 0);
	/* read as long long and checked before the cast, so a huge number cannot wrap into range */
	const long long raw_cal_min = has_cal_min ? obs_data_get_int(request_data, "cal_min") : s->cal.cal_min;
	const long long raw_cal_max = has_cal_max ? obs_data_get_int(request_data, "cal_max") : s->cal.cal_max;
	/* a 7-bit control reads 0..127, a 14-bit one (or pitch bend) 0..16383: a range past that would be cut or reset to
	 * the default by mfd_calibration_set, while the request said it succeeded */
	const int cal_limit = (s->addr.is_14bit || s->addr.type == MFD_MIDI_PITCH_BEND) ? MFD_CAL_DEFAULT_MAX_14BIT
											: MFD_CAL_DEFAULT_MAX_7BIT;

	if (has_enabled) {
		obs_data_item_t *item = obs_data_item_byname(request_data, "enabled");
		bool is_boolean = item && obs_data_item_gettype(item) == OBS_DATA_BOOLEAN;
		obs_data_item_release(&item);
		if (!is_boolean) {
			set_error_comment(response_data, "invalid_parameter", "Parameter 'enabled' must be a boolean.");
			mfd_engine_unlock(eng);
			return;
		}
	}

	if ((has_cal_min || has_cal_max) && (raw_cal_min < 0 || raw_cal_max <= raw_cal_min)) {
		set_error_comment(response_data, "invalid_parameter",
				  "Invalid calibration range: 'cal_max' must be greater than 'cal_min' (>= 0).");
		mfd_engine_unlock(eng);
		return;
	}
	if ((has_cal_min || has_cal_max) && raw_cal_max > cal_limit) {
		char msg[160];
		snprintf(msg, sizeof(msg),
			 "Invalid calibration range: this control reads 0 to %d, so 'cal_max' must be %d or less.",
			 cal_limit, cal_limit);
		set_error_comment(response_data, "invalid_parameter", msg);
		mfd_engine_unlock(eng);
		return;
	}
	const int new_cal_min = (int)raw_cal_min;
	const int new_cal_max = (int)raw_cal_max;

	if (has_target) {
		const char *tm = obs_data_get_string(request_data, "target_mode");
		if (!mfd_target_mode_from_string(tm, &new_target)) {
			char msg[224];
			snprintf(
				msg, sizeof(msg),
				"Invalid target_mode '%s'. Valid modes: unassigned, tbar, crossfade_ab, layer_opacity, audio_volume, filter_param, mix_master.",
				tm ? tm : "");
			set_error_comment(response_data, "invalid_parameter", msg);
			mfd_engine_unlock(eng);
			return;
		}
	}

	if (has_curve) {
		const char *cv = obs_data_get_string(request_data, "curve");
		if (!mfd_curve_from_string(cv, &new_curve)) {
			char msg[192];
			snprintf(msg, sizeof(msg),
				 "Invalid curve '%s'. Valid curves: dip_free, full_center, equal_power, linear, cut.",
				 cv ? cv : "");
			set_error_comment(response_data, "invalid_parameter", msg);
			mfd_engine_unlock(eng);
			return;
		}
	}

	const char *sc = has_scene ? obs_data_get_string(request_data, "scene") : NULL;
	if (has_scene && sc && sc[0] != '\0' && !mfd_engine_scene_exists(eng, sc)) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Scene '%s' not found. Create the scene in OBS first or check its spelling.",
			 sc);
		set_error_comment(response_data, "scene_not_found", msg);
		mfd_engine_unlock(eng);
		return;
	}

	const char *sa = has_sa ? obs_data_get_string(request_data, "source_a") : NULL;
	if (has_sa && sa && sa[0] != '\0' && !mfd_engine_source_exists(eng, sa)) {
		char msg[256];
		snprintf(msg, sizeof(msg),
			 "Source '%s' not found. Create the source in OBS first or check its spelling.", sa);
		set_error_comment(response_data, "source_not_found", msg);
		mfd_engine_unlock(eng);
		return;
	}

	const char *sb = has_sb ? obs_data_get_string(request_data, "source_b") : NULL;
	if (has_sb && sb && sb[0] != '\0' && !mfd_engine_source_exists(eng, sb)) {
		char msg[256];
		snprintf(msg, sizeof(msg),
			 "Source '%s' not found. Create the source in OBS first or check its spelling.", sb);
		set_error_comment(response_data, "source_not_found", msg);
		mfd_engine_unlock(eng);
		return;
	}

	const char *fn = has_fn ? obs_data_get_string(request_data, "filter_name") : NULL;
	const char *fp = has_fp ? obs_data_get_string(request_data, "filter_prop") : NULL;
	const char *cand_sa = has_sa ? (sa ? sa : "") : s->source_a_name;
	const char *cand_fn = has_fn ? (fn ? fn : "") : s->filter_name;
	const char *cand_fp = has_fp ? (fp ? fp : "") : s->filter_prop;
	bool same_filter_binding = (s->target_type == MFD_TARGET_FILTER_PARAM &&
				    strcmp(s->source_a_name, cand_sa) == 0 && strcmp(s->filter_name, cand_fn) == 0 &&
				    strcmp(s->filter_prop, cand_fp) == 0);
	double cand_from = s->filter_from_val;
	double cand_to = s->filter_to_val;
	bool new_enabled = has_enabled ? obs_data_get_bool(request_data, "enabled") : (has_target ? true : s->enabled);
	/* A pure disable must remain possible after the existing filter disappears. */
	bool disable_unchanged_filter = has_enabled && !new_enabled && !has_target && !has_sa && !has_fn && !has_fp &&
					!has_from && !has_to && !has_bypass;

	if (new_target == MFD_TARGET_FILTER_PARAM && !disable_unchanged_filter) {
		struct mfd_msg err_msg;
		struct mfd_filter_prop_info prop_info;
		memset(&prop_info, 0, sizeof(prop_info));
		if (!same_filter_binding && !(has_from && has_to)) {
			if (!mfd_engine_validate_filter_param_binding_msg_locked(eng, idx, new_enabled, cand_sa,
										 cand_fn, cand_fp, false, &cand_from,
										 &cand_to, &prop_info, &err_msg)) {
				set_error_msg(response_data, &err_msg);
				mfd_engine_unlock(eng);
				return;
			}
			if (has_from) {
				cand_from = obs_data_get_double(request_data, "from_val");
			}
			if (has_to) {
				cand_to = obs_data_get_double(request_data, "to_val");
			}
			if ((has_from || has_to) && !mfd_engine_validate_filter_param_binding_msg_locked(
							    eng, idx, new_enabled, cand_sa, cand_fn, cand_fp, true,
							    &cand_from, &cand_to, &prop_info, &err_msg)) {
				set_error_msg(response_data, &err_msg);
				mfd_engine_unlock(eng);
				return;
			}
		} else {
			if (has_from) {
				cand_from = obs_data_get_double(request_data, "from_val");
			}
			if (has_to) {
				cand_to = obs_data_get_double(request_data, "to_val");
			}
			if (!mfd_engine_validate_filter_param_binding_msg_locked(eng, idx, new_enabled, cand_sa,
										 cand_fn, cand_fp, true, &cand_from,
										 &cand_to, &prop_info, &err_msg)) {
				set_error_msg(response_data, &err_msg);
				mfd_engine_unlock(eng);
				return;
			}
		}
	}

	if (has_target || (has_enabled && !new_enabled)) {
		mfd_engine_abort_tbar_for_config_change_locked(eng, s);
	}
	if (stops_following || (has_enabled && !new_enabled)) {
		mfd_engine_vj_let_go_locked(eng, idx); /* a held blackout lets go of the old source, not the new one */
	}
	mfd_engine_detach_filter_binding_locked(eng, idx);
	s->enabled = new_enabled;
	if (has_enabled && !new_enabled) {
		/* Explicit disable cancels intent instead of queuing an old reset for reenable. */
		s->auto_fade_active = false;
		s->auto_fade_is_reset_fx = false;
		s->pending_clean_apply_on_avail = false;
		s->has_last_written_mapped = false;
		mfd_smoother_reset(&s->smoother, s->last_applied_val);
		mfd_takeover_sync_external(&s->takeover, s->last_applied_val);
	}

	if (has_cal_min || has_cal_max) {
		mfd_engine_set_slot_calibration(eng, idx, new_cal_min, new_cal_max);
	}
	if (has_curve) {
		s->curve = new_curve;
	}
	if (has_scene) {
		snprintf(s->scene_name, sizeof(s->scene_name), "%s", sc ? sc : "");
		if (!sc || sc[0] == '\0') {
			s->resolved_scene_name[0] = '\0';
		}
	}
	if (has_sa) {
		snprintf(s->source_a_name, sizeof(s->source_a_name), "%s", sa ? sa : "");
	}
	if (has_sb) {
		snprintf(s->source_b_name, sizeof(s->source_b_name), "%s", sb ? sb : "");
	}
	if (obs_data_has_user_value(request_data, "afv")) {
		s->audio_follows_video = obs_data_get_bool(request_data, "afv");
	}
	if (new_target == MFD_TARGET_FILTER_PARAM) {
		if (has_fn) {
			snprintf(s->filter_name, sizeof(s->filter_name), "%s", cand_fn);
		}
		if (has_fp) {
			snprintf(s->filter_prop, sizeof(s->filter_prop), "%s", cand_fp);
		}
		s->filter_from_val = cand_from;
		s->filter_to_val = cand_to;
		if (has_bypass) {
			s->filter_bypass_at_zero = obs_data_get_bool(request_data, "bypass_at_zero");
		}
		s->restore_persisted_pre_bypass = false;
	} else if (has_target) {
		s->filter_name[0] = '\0';
		s->filter_prop[0] = '\0';
		s->filter_from_val = 0.0;
		s->filter_to_val = 0.0;
		s->filter_bypass_at_zero = false;
		s->filter_prop_valid = false;
		s->restore_persisted_pre_bypass = false;
	}

	if (has_target) {
		if (new_target == MFD_TARGET_FILTER_PARAM &&
		    (!same_filter_binding || has_from || has_to || s->target_type == MFD_TARGET_FILTER_PARAM)) {
			s->target_type = MFD_TARGET_UNASSIGNED;
		}
		mfd_engine_reset_slot_mode_state(eng, s, new_target);
	} else if (new_target == MFD_TARGET_FILTER_PARAM && (!same_filter_binding || has_from || has_to)) {
		s->target_type = MFD_TARGET_UNASSIGNED;
		mfd_engine_reset_slot_mode_state(eng, s, MFD_TARGET_FILTER_PARAM);
	}
	if (s->target_type != MFD_TARGET_TWO_SOURCE_MIX && s->target_type != MFD_TARGET_SINGLE_LAYER) {
		/* Only layer jobs use a scene; a stale one would be reported, saved, and pinned again later. */
		s->scene_name[0] = '\0';
		s->resolved_scene_name[0] = '\0';
	}

	if (stops_following) {
		s->auto_follow = false;
	}
	mfd_engine_bump_slot_rev(eng, idx);
	mfd_engine_reevaluate_slots(eng, false);
	if (!was_enabled && new_enabled) {
		mfd_engine_sync_filter_slot_from_live_locked(eng, idx);
	}
	if (obs_initialized()) {
		eng->pending_config_save = true;
	}
	mfd_engine_notify_state_changed(eng);
	populate_slot_data(eng, s, response_data);
	mfd_engine_unlock(eng);
}

void mfd_vendor_handle_load_profile(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	const char *name = request_data ? obs_data_get_string(request_data, "name") : NULL;
	const struct mfd_controller_profile_def *def = mfd_profile_find_by_slug(name);
	if (!def) {
		char msg[240];
		snprintf(
			msg, sizeof(msg),
			"Unknown profile '%s'. Valid profiles: apc40mk2, apcminimk2, midimix, nanokontrol2, launchcontrolxl, generic.",
			name ? name : "");
		set_error_comment(response_data, "unknown_profile", msg);
		return;
	}

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}
	mfd_engine_load_profile_defaults(eng, def->id);
	/* picked by a script on purpose: a missing desk of it is worth saying (Generic names no desk) */
	eng->layout_chosen = def->id != MFD_PROFILE_GENERIC;
	if (obs_initialized()) {
		eng->pending_config_save = true;
	}
	mfd_engine_notify_state_changed(eng);
	obs_data_set_string(response_data, "loaded", def->slug);
	obs_data_set_string(response_data, "profile_tier", mfd_profile_tier_to_string(def->tier));
	mfd_engine_unlock(eng);
}

void mfd_vendor_handle_get_catalog(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	const char *source = (request_data && obs_data_has_user_value(request_data, "source"))
				     ? obs_data_get_string(request_data, "source")
				     : NULL;

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}

	struct mfd_msg err_msg;
	if (source && source[0] != '\0') {
		/* One source's filters: this builds every filter's properties (the filters' own code) and reads no
		 * engine state, so it runs with no engine lock held (F-04, A-03); the video tick does not wait.
		 * Counted before the lock is let go, so a shutdown that begins now waits for it (QA-A02). */
		unlocked_call_begin();
		mfd_engine_unlock(eng);
		if (!mfd_engine_fill_vendor_catalog_msg_locked(eng, source, response_data, &err_msg)) {
			set_error_msg(response_data, &err_msg);
		}
		unlocked_call_end();
		return;
	}
	if (!mfd_engine_fill_vendor_catalog_msg_locked(eng, source, response_data, &err_msg)) {
		set_error_msg(response_data, &err_msg);
	}
	mfd_engine_unlock(eng);
}

void mfd_vendor_handle_reset_fx(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	sync_scene_graph_for_request(eng, request_data);

	if (request_data && obs_data_has_user_value(request_data, "ms") &&
	    !request_number_or_error(request_data, response_data, "ms")) {
		return; /* "ms":"2000" would read as 0 and clear every FX strip at once (C-05) */
	}
	long long raw_ms = (request_data && obs_data_has_user_value(request_data, "ms"))
				   ? obs_data_get_int(request_data, "ms")
				   : 0LL;
	if (raw_ms != 0LL && (raw_ms < 50LL || raw_ms > 20000LL)) {
		set_error_comment(response_data, mfd_msg_slug(MFD_MSG_INVALID_FADE_MS),
				  "Duration 'ms' must be 0 (instant) or between 50 and 20000 ms.");
		return;
	}

	mfd_engine_lock(eng);
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		mfd_engine_unlock(eng);
		return;
	}

	int eligible_count = 0;
	int reset_count = 0;
	int queued_count = 0;
	struct mfd_msg err_msg;
	if (!mfd_engine_reset_fx_msg(eng, (int)raw_ms, &eligible_count, &reset_count, &queued_count, &err_msg)) {
		set_error_msg(response_data, &err_msg);
		mfd_engine_unlock(eng);
		return;
	}
	obs_data_set_int(response_data, "eligible_count", eligible_count);
	obs_data_set_int(response_data, "reset_count", reset_count);
	obs_data_set_int(response_data, "queued_unavailable_count", queued_count);
	obs_data_set_int(response_data, "ms", (int)raw_ms);
	mfd_engine_unlock(eng);
}

/* A controller app says it is connected to OBS (onboarding v2, decision 6): {"app": "streamdeck" | "opendeck" |
 * "companion", "version": "...", "ttlMs": 3000..30000 (default 10000)}. Senders repeat it every ttlMs / 2 while they
 * are connected; the app counts as present until ttlMs after the last one. The reply is {"ok": true, "app", "ttlMs"}
 * (ttlMs as clamped), or an error with error_code invalid_app, invalid_version or invalid_parameter. */
void mfd_vendor_handle_presence(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	struct mfd_engine *eng = (struct mfd_engine *)priv_data;
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (!response_data || !eng || os_atomic_load_bool(&g_vendor_shutting_down)) {
		return;
	}
	/* Shutdown waits for this call while it works without the engine lock (QA-A02); a shutdown that began before
	 * the count went up has set the flag already, so the call stops here. */
	unlocked_call_begin();
	if (os_atomic_load_bool(&g_vendor_shutting_down)) {
		unlocked_call_end();
		return;
	}
	struct mfd_presence_request_in in;
	memset(&in, 0, sizeof(in));
	if (request_data) {
		obs_data_item_t *item = obs_data_item_byname(request_data, "app");
		in.has_app = item != NULL;
		in.app_is_string = item && obs_data_item_gettype(item) == OBS_DATA_STRING;
		in.app = in.app_is_string ? obs_data_item_get_string(item) : NULL;
		char app_copy[32] = "";
		if (in.app) {
			snprintf(app_copy, sizeof(app_copy), "%s", in.app);
			in.app = app_copy;
		}
		obs_data_item_release(&item);

		item = obs_data_item_byname(request_data, "version");
		in.has_version = item != NULL;
		in.version_is_string = item && obs_data_item_gettype(item) == OBS_DATA_STRING;
		obs_data_item_release(&item); /* checked, not kept: nothing reads the sender's version yet */

		item = obs_data_item_byname(request_data, "ttlMs");
		in.has_ttl = item != NULL;
		in.ttl_is_number = item && obs_data_item_gettype(item) == OBS_DATA_NUMBER;
		in.ttl_ms = in.ttl_is_number ? obs_data_item_get_double(item) : 0.0;
		obs_data_item_release(&item);

		struct mfd_presence_request req;
		const enum mfd_presence_error err = mfd_presence_validate(&in, &req);
		if (err == MFD_PRESENCE_OK) {
			/* The reply also says what the sender's Controller light shows: the MIDI controller (configured or
			 * open) and the controller apps present, this hello included. Read under the same lock. */
			char midi_name[sizeof(eng->midi_dev.opened_name)] = "";
			bool midi_open = false;
			unsigned apps_mask = 0U;
			mfd_engine_lock(eng);
			const bool live = !os_atomic_load_bool(&g_vendor_shutting_down);
			if (live) {
				mfd_engine_note_presence_locked(eng, &req);
				midi_open = eng->midi_dev.is_open;
				snprintf(midi_name, sizeof(midi_name), "%s",
					 midi_open ? eng->midi_dev.opened_name : eng->configured_device_name);
				apps_mask = mfd_presence_mask(&eng->presence, os_gettime_ns());
			}
			mfd_engine_unlock(eng);
			unlocked_call_end();
			if (!live) {
				return;
			}
			obs_data_set_bool(response_data, "ok", true);
			obs_data_set_string(response_data, "app", mfd_presence_app_id(req.app));
			obs_data_set_int(response_data, "ttlMs", req.ttl_ms);
			/* T-bar design v7, section 2: this plugin's version, the T-bar requests when they are registered,
			 * and the instance (one per OBS run) */
			obs_data_set_string(response_data, "version", PLUGIN_VERSION);
			if (os_atomic_load_bool(&g_tbar_advertised)) {
				obs_data_set_int(response_data, "tbar", 1);
			}
			if (g_instance[0]) {
				obs_data_set_string(response_data, "instance", g_instance);
			}
			obs_data_t *midi = obs_data_create();
			obs_data_set_string(midi, "name", midi_name);
			obs_data_set_bool(midi, "connected", midi_open);
			obs_data_set_obj(response_data, "midi", midi);
			obs_data_release(midi);
			obs_data_t *apps = obs_data_create();
			for (int a = 0; a < MFD_PRESENCE_APP_COUNT; a++) {
				obs_data_set_bool(apps, mfd_presence_app_id((enum mfd_presence_app)a),
						  (apps_mask & (1u << a)) != 0);
			}
			obs_data_set_obj(response_data, "apps", apps);
			obs_data_release(apps);
			return;
		}
		unlocked_call_end();
		obs_data_set_bool(response_data, "ok", false);
		set_error_comment(response_data, mfd_presence_error_code(err),
				  err == MFD_PRESENCE_ERR_APP
					  ? "Parameter 'app' must be \"streamdeck\", \"opendeck\" or "
					    "\"companion\"."
				  : err == MFD_PRESENCE_ERR_VERSION ? "Parameter 'version' must be a string."
								    : "Parameter 'ttlMs' must be a number.");
		return;
	}
	unlocked_call_end();
	obs_data_set_bool(response_data, "ok", false);
	set_error_comment(response_data, mfd_presence_error_code(MFD_PRESENCE_ERR_APP),
			  "Parameter 'app' must be \"streamdeck\", \"opendeck\" or \"companion\".");
}

/* ---- The T-bar requests (T-bar design v7, section 2) ---- */

void mfd_vendor_set_tbar_ops(const struct mfd_vendor_tbar_ops *ops)
{
	g_tbar_ops = ops;
}

static void read_tbar_number(obs_data_t *request_data, const char *name, struct mfd_tbar_number_in *out)
{
	memset(out, 0, sizeof(*out));
	obs_data_item_t *item = request_data ? obs_data_item_byname(request_data, name) : NULL;
	if (!item) {
		return;
	}
	out->present = true;
	out->is_number = obs_data_item_gettype(item) == OBS_DATA_NUMBER;
	if (out->is_number) {
		out->is_int = obs_data_item_numtype(item) == OBS_DATA_NUM_INT;
		if (out->is_int) {
			out->int_value = obs_data_item_get_int(item);
		} else {
			out->double_value = obs_data_item_get_double(item);
		}
	}
	obs_data_item_release(&item);
}

/* The string is copied into buf (one byte longer than the longest valid name, so a longer one is still seen as too
 * long), so it outlives the item. */
static void read_tbar_string(obs_data_t *request_data, const char *name, struct mfd_tbar_string_in *out, char *buf,
			     size_t buf_size)
{
	memset(out, 0, sizeof(*out));
	buf[0] = '\0';
	obs_data_item_t *item = request_data ? obs_data_item_byname(request_data, name) : NULL;
	if (!item) {
		return;
	}
	out->present = true;
	out->is_string = obs_data_item_gettype(item) == OBS_DATA_STRING;
	if (out->is_string) {
		const char *v = obs_data_item_get_string(item);
		snprintf(buf, buf_size, "%s", v ? v : "");
		out->value = buf;
	}
	obs_data_item_release(&item);
}

static void write_tbar_answer(obs_data_t *response_data, const struct mfd_tbar_answer *a, const char *param)
{
	obs_data_set_bool(response_data, "ok", a->status == MFD_TBAR_OK);
	obs_data_set_int(response_data, "epoch", (long long)a->epoch);
	if (a->has_state) {
		obs_data_set_string(response_data, "throw", a->throw_name);
		obs_data_set_bool(response_data, "active", a->active);
		obs_data_set_double(response_data, "cursor", (double)a->cursor);
	}
	if (a->has_tick) {
		obs_data_set_int(response_data, "tick", a->tick);
	}
	if (a->status == MFD_TBAR_OK && a->max > 0) {
		obs_data_set_int(response_data, "max", a->max);
	}
	if (a->has_actual) {
		obs_data_set_int(response_data, "actual", a->actual);
	}
	if (a->status != MFD_TBAR_OK) {
		char sentence[160];
		if (param && (a->status == MFD_TBAR_MISSING_PARAMETER || a->status == MFD_TBAR_INVALID_PARAMETER)) {
			snprintf(sentence, sizeof(sentence), "%s Parameter: '%s'.", mfd_tbar_status_sentence(a->status),
				 param);
		} else {
			snprintf(sentence, sizeof(sentence), "%s", mfd_tbar_status_sentence(a->status));
		}
		set_error_comment(response_data, mfd_tbar_status_code(a->status), sentence);
	}
}

static void handle_tbar(enum mfd_tbar_kind kind, obs_data_t *request_data, obs_data_t *response_data)
{
	if (!response_data) {
		return;
	}
	const struct mfd_vendor_tbar_ops *ops = g_tbar_ops;
	struct mfd_tbar_answer answer;
	memset(&answer, 0, sizeof(answer));
	if (!ops || os_atomic_load_bool(&g_vendor_shutting_down)) {
		answer.status = MFD_TBAR_SHUTTING_DOWN;
		write_tbar_answer(response_data, &answer, NULL);
		return;
	}

	struct mfd_tbar_request_in in;
	memset(&in, 0, sizeof(in));
	in.kind = kind;
	char throw_buf[MFD_TBAR_THROW_BUF + 1];
	char end_buf[16];
	obs_data_item_t *fence = request_data ? obs_data_item_byname(request_data, "fence") : NULL;
	if (fence) {
		in.fence.present = true;
		in.fence.is_bool = obs_data_item_gettype(fence) == OBS_DATA_BOOLEAN;
		in.fence.value = in.fence.is_bool && obs_data_item_get_bool(fence);
		obs_data_item_release(&fence);
	}
	read_tbar_number(request_data, "epoch", &in.epoch);
	read_tbar_number(request_data, "from", &in.from);
	read_tbar_number(request_data, "to", &in.to);
	read_tbar_string(request_data, "throw", &in.throw_name, throw_buf, sizeof(throw_buf));
	read_tbar_string(request_data, "end", &in.end, end_buf, sizeof(end_buf));

	struct mfd_tbar_request req;
	const char *param = NULL;
	const enum mfd_tbar_status st = mfd_tbar_parse_request(&in, &req, &param);
	if (st != MFD_TBAR_OK) {
		answer.status = st;
		answer.epoch = ops->epoch();
		write_tbar_answer(response_data, &answer, param);
		return;
	}
	switch (kind) {
	case MFD_TBAR_READ:
		ops->read(&req, &answer);
		break;
	case MFD_TBAR_MOVE:
		ops->move(&req, &answer);
		break;
	default:
		ops->release(&req, &answer);
		break;
	}
	write_tbar_answer(response_data, &answer, NULL);
}

/* {"fence": bool (optional)} -> epoch, throw, active, cursor, tick, max */
void mfd_vendor_handle_tbar_read(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	UNUSED_PARAMETER(priv_data);
	handle_tbar(MFD_TBAR_READ, request_data, response_data);
}

/* {"epoch", "throw", "from" 0..1023, "to" 1..1023} -> epoch, throw, active, cursor, tick */
void mfd_vendor_handle_tbar_move(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	UNUSED_PARAMETER(priv_data);
	handle_tbar(MFD_TBAR_MOVE, request_data, response_data);
}

/* {"epoch", "throw", "from" 1..1023, "end": "take" | "cancel"} -> epoch, throw, active, cursor, tick */
void mfd_vendor_handle_tbar_release(obs_data_t *request_data, obs_data_t *response_data, void *priv_data)
{
	UNUSED_PARAMETER(priv_data);
	handle_tbar(MFD_TBAR_RELEASE, request_data, response_data);
}

/* A T-bar request that meets the closed gate answers shutting_down itself, with static strings only, so the app knows
 * nothing was written (T-bar design v7, 3.1). Nothing else is touched. */
static void tbar_turned_back(obs_data_t *response_data)
{
	if (response_data) {
		obs_data_set_bool(response_data, "ok", false);
		obs_data_set_string(response_data, "error_code", "shutting_down");
		obs_data_set_string(response_data, "error", "Midi Fadester is shutting down.");
		obs_data_set_string(response_data, "comment", "Midi Fadester is shutting down.");
	}
}

#define MFD_TBAR_GATED_HANDLER(handler)                                                                  \
	static void handler##_utf8(obs_data_t *request_data, obs_data_t *response_data, void *priv_data) \
	{                                                                                                \
		if (!mfd_call_gate_enter(&g_vendor_gate)) {                                              \
			tbar_turned_back(response_data);                                                 \
			return;                                                                          \
		}                                                                                        \
		handler(request_data, response_data, priv_data);                                         \
		mfd_vendor_make_utf8_valid(response_data);                                               \
		MFD_GATE_PROBE();                                                                        \
		mfd_call_gate_leave(&g_vendor_gate);                                                     \
	}
MFD_TBAR_GATED_HANDLER(mfd_vendor_handle_tbar_read)
MFD_TBAR_GATED_HANDLER(mfd_vendor_handle_tbar_move)
MFD_TBAR_GATED_HANDLER(mfd_vendor_handle_tbar_release)
#undef MFD_TBAR_GATED_HANDLER

static void ensure_instance(void)
{
	if (!g_instance[0]) {
		char *uuid = os_generate_uuid();
		if (uuid) {
			snprintf(g_instance, sizeof(g_instance), "%s", uuid);
			bfree(uuid);
		}
	}
}

/* The pin is a hard condition: a late call must still find this module's code (T-bar design v7, 3.1). */
static bool tbar_requests_wanted(void)
{
	const bool pinned = mfd_pin_module_for_late_callbacks();
	return pinned && g_tbar_ops != NULL && g_instance[0] != '\0';
}

/* Every reply leaves through obs-websocket, which writes it in strict UTF-8 mode with nothing to catch its error: each
 * handler's reply is made valid UTF-8 before it goes (C-01). The whole call, the UTF-8 pass included, runs inside
 * g_vendor_gate, so shutdown waits for all of it; a call that arrives after the gate closed touches nothing, not even
 * priv_data. The tests call the handlers themselves. */
#define MFD_UTF8_SAFE_HANDLER(handler)                                                                   \
	static void handler##_utf8(obs_data_t *request_data, obs_data_t *response_data, void *priv_data) \
	{                                                                                                \
		if (!mfd_call_gate_enter(&g_vendor_gate)) {                                              \
			return;                                                                          \
		}                                                                                        \
		handler(request_data, response_data, priv_data);                                         \
		mfd_vendor_make_utf8_valid(response_data);                                               \
		MFD_GATE_PROBE();                                                                        \
		mfd_call_gate_leave(&g_vendor_gate);                                                     \
	}
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_mix_reply)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_get_state)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_set_fader_value)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_nudge_fader)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_auto_fade)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_set_slot)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_load_profile)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_get_catalog)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_reset_fx)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_fill_from_scene)
MFD_UTF8_SAFE_HANDLER(mfd_vendor_handle_presence)
#undef MFD_UTF8_SAFE_HANDLER

#ifdef MFD_ENGINE_TEST_HOOKS
mfd_vendor_request_fn mfd_vendor_presence_callback_for_test(void)
{
	return mfd_vendor_handle_presence_utf8;
}

mfd_vendor_request_fn mfd_vendor_tbar_callback_for_test(const char *request_type)
{
	if (!request_type) {
		return NULL;
	}
	if (strcmp(request_type, "tbar_read") == 0) {
		return mfd_vendor_handle_tbar_read_utf8;
	}
	if (strcmp(request_type, "tbar_move") == 0) {
		return mfd_vendor_handle_tbar_move_utf8;
	}
	if (strcmp(request_type, "tbar_release") == 0) {
		return mfd_vendor_handle_tbar_release_utf8;
	}
	return NULL;
}

bool mfd_vendor_tbar_prepare_for_test(void)
{
	ensure_instance();
	const bool wanted = tbar_requests_wanted();
	os_atomic_store_bool(&g_tbar_advertised, wanted);
	return wanted;
}
#endif

bool mfd_vendor_api_register(struct mfd_engine *eng)
{
	os_atomic_store_bool(&g_vendor_shutting_down, false);
	proc_handler_t *global_ph = obs_get_proc_handler();
	signal_handler_t *global_sh = obs_get_signal_handler();

	/* libobs keeps the bridge procs until it exits, and obs-websocket copies a request's callback before it calls it:
	 * both can call this module after unload. Nothing is published unless the module stays loaded
	 * (obs/mfd-module-pin.h). */
	if (!mfd_pin_module_for_late_callbacks()) {
		obs_log(LOG_WARNING,
			"Could not keep the module loaded; skipping the in-process bridge and the vendor API");
		return false;
	}
	mfd_call_gate_open(&g_vendor_gate); /* only once something can be called */

	if (global_ph && global_sh) {
		mfd_bridge_register_with_handlers(global_ph, global_sh, eng);
		obs_log(LOG_INFO,
			"Registered in-process bridge procs (midi_fadester_get_slot_value, midi_fadester_set_fader_value) and signal (midi_fadester_fader_changed)");
	}

	if (!global_ph) {
		obs_log(LOG_INFO, "obs-websocket not available (no global proc_handler); skipping vendor API");
		return false;
	}

	g_vendor = obs_websocket_register_vendor(MFD_VENDOR_NAME);
	if (!g_vendor) {
		obs_log(LOG_INFO, "obs-websocket is not loaded; skipping 'midi-fadester' vendor API registration");
		return false;
	}

	/* BroadcastCustomEvent is delivered to network clients, not native OBS event callbacks.
	 * The provider sends the same correlated response to this fixed vendor request. */
	bool mix_reply =
		obs_websocket_vendor_register_request(g_vendor, "mix_reply", mfd_vendor_handle_mix_reply_utf8, eng);
	os_atomic_store_bool(&g_mix_reply_registered, mix_reply);
	bool r1 = obs_websocket_vendor_register_request(g_vendor, "get_state", mfd_vendor_handle_get_state_utf8, eng);
	bool r2 = obs_websocket_vendor_register_request(g_vendor, "set_fader_value",
							mfd_vendor_handle_set_fader_value_utf8, eng);
	bool r3 =
		obs_websocket_vendor_register_request(g_vendor, "nudge_fader", mfd_vendor_handle_nudge_fader_utf8, eng);
	bool r4 = obs_websocket_vendor_register_request(g_vendor, "auto_fade", mfd_vendor_handle_auto_fade_utf8, eng);
	bool r5 = obs_websocket_vendor_register_request(g_vendor, "set_slot", mfd_vendor_handle_set_slot_utf8, eng);
	bool r6 = obs_websocket_vendor_register_request(g_vendor, "load_profile", mfd_vendor_handle_load_profile_utf8,
							eng);
	bool r7 =
		obs_websocket_vendor_register_request(g_vendor, "get_catalog", mfd_vendor_handle_get_catalog_utf8, eng);
	bool r8 = obs_websocket_vendor_register_request(g_vendor, "reset_fx", mfd_vendor_handle_reset_fx_utf8, eng);
	bool r9 = obs_websocket_vendor_register_request(g_vendor, "fill_from_scene",
							mfd_vendor_handle_fill_from_scene_utf8, eng);
	/* The T-bar requests: only with the pin, the functions and the instance; "tbar" only when all three took. All
	 * of it before "presence" is registered, so the first hello already sees the instance and "tbar". */
	ensure_instance();
	bool tbar = false;
	if (tbar_requests_wanted()) {
		const bool t1 = obs_websocket_vendor_register_request(g_vendor, "tbar_read",
								      mfd_vendor_handle_tbar_read_utf8, eng);
		const bool t2 = obs_websocket_vendor_register_request(g_vendor, "tbar_move",
								      mfd_vendor_handle_tbar_move_utf8, eng);
		const bool t3 = obs_websocket_vendor_register_request(g_vendor, "tbar_release",
								      mfd_vendor_handle_tbar_release_utf8, eng);
		tbar = t1 && t2 && t3;
		if (!tbar) {
			obs_websocket_vendor_unregister_request(g_vendor, "tbar_read");
			obs_websocket_vendor_unregister_request(g_vendor, "tbar_move");
			obs_websocket_vendor_unregister_request(g_vendor, "tbar_release");
		}
	}
	os_atomic_store_bool(&g_tbar_advertised, tbar);
	obs_log(LOG_INFO, "T-bar requests for Fadester's apps: %s", tbar ? "registered" : "not registered");
	bool r10 = obs_websocket_vendor_register_request(g_vendor, "presence", mfd_vendor_handle_presence_utf8, eng);

	obs_log(LOG_INFO,
		"Registered obs-websocket vendor '%s' requests (get_state=%d, set_fader_value=%d, nudge_fader=%d, auto_fade=%d, set_slot=%d, load_profile=%d, get_catalog=%d, reset_fx=%d, fill_from_scene=%d, presence=%d)",
		MFD_VENDOR_NAME, (int)r1, (int)r2, (int)r3, (int)r4, (int)r5, (int)r6, (int)r7, (int)r8, (int)r9,
		(int)r10);
	return r1 && r2 && r3 && r4 && r5 && r6 && r7 && r8 && r9 && r10 && mix_reply;
}

void mfd_vendor_api_shutdown(struct mfd_engine *eng)
{
	os_atomic_store_bool(&g_vendor_shutting_down, true);
	mfd_call_gate_close(&g_vendor_gate); /* no websocket call enters after this */
	os_atomic_store_bool(&g_mix_reply_registered, false);
	const bool tbar_registered = os_atomic_load_bool(&g_tbar_advertised);
	os_atomic_store_bool(&g_tbar_advertised, false);
	/* A T-bar call waiting for OBS's thread (this thread, at unload) is woken now and leaves the gate: shutdown
	 * never waits for a started job (T-bar design v7, 3.1) */
	const struct mfd_vendor_tbar_ops *tbar_ops = g_tbar_ops;
	if (tbar_ops && tbar_ops->close) {
		tbar_ops->close();
	}
	if (g_vendor && obs_get_proc_handler()) {
		obs_websocket_vendor_unregister_request(g_vendor, "mix_reply");
		obs_websocket_vendor_unregister_request(g_vendor, "get_state");
		obs_websocket_vendor_unregister_request(g_vendor, "set_fader_value");
		obs_websocket_vendor_unregister_request(g_vendor, "nudge_fader");
		obs_websocket_vendor_unregister_request(g_vendor, "auto_fade");
		obs_websocket_vendor_unregister_request(g_vendor, "set_slot");
		obs_websocket_vendor_unregister_request(g_vendor, "load_profile");
		obs_websocket_vendor_unregister_request(g_vendor, "get_catalog");
		obs_websocket_vendor_unregister_request(g_vendor, "reset_fx");
		obs_websocket_vendor_unregister_request(g_vendor, "fill_from_scene");
		obs_websocket_vendor_unregister_request(g_vendor, "presence");
		if (tbar_registered) {
			obs_websocket_vendor_unregister_request(g_vendor, "tbar_read");
			obs_websocket_vendor_unregister_request(g_vendor, "tbar_move");
			obs_websocket_vendor_unregister_request(g_vendor, "tbar_release");
		}
	}
	if (!eng) {
		eng = mfd_engine_get();
	}
	if (eng) {
		mfd_engine_lock(eng);
		mfd_engine_unlock(eng);
	}
	unlocked_calls_wait_for_none();
	mfd_call_gate_wait_idle(&g_vendor_gate); /* every call that entered has left, its UTF-8 pass included */
	g_vendor = NULL;
	g_bridge_sh = NULL;
	g_event_sink = NULL;
	g_event_sink_user_data = NULL;
}
