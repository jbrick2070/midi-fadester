/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "obs/mfd-tbar.h"
#include "obs/mfd-engine.h"
#include "obs/mfd-layer-filter.h"
#include "obs/mfd-vendor-api.h"
#include "midi/winmm-device.h"
#include "core/tbar-logic.h"
#include "core/tbar-work.h"
#include "core/tbar-midi.h"
#include "core/mixer-math.h"
#include "obs/mfd-tbar-jobs.hpp"
#include "obs/mfd-tbar-refs.hpp"
#include "obs/mfd-tbar-slider.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <util/bmem.h>
#include <cassert>
#include <cmath>
#include <cstring>
#include "obs/obs-websocket-api.h"
#include "plugin-support.h"

#include <QApplication>
#include <QByteArray>
#include <QColor>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QImage>
#include <QLayout>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QThread>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

static QPointer<QWidget> g_main_win;
static QPointer<QSlider> g_tbar_slider;
static std::atomic<bool> g_studio_mode_active{false};
static std::atomic<bool> g_tbar_after_exit{false}; /* OBS's EXIT has run: nothing more is posted to OBS's thread */
static std::atomic<bool> g_slider_tbar_found{false};
static std::atomic<bool> g_logged_missing_error{false};
static std::atomic<bool> g_logged_disabled_warning{false}; /* once per stretch of the slider being disabled */
static std::atomic<int> g_last_pos_1024{0};
static std::atomic<bool> g_tbar_release_latched{false};
static std::atomic<uint64_t> g_tbar_throw_epoch{1ULL};
#ifdef MFD_ENABLE_SELF_TEST
/* Counters only the live self-test reads. They exist, and are fed, only in a build with the harness (C-09): an
 * ordinary build does none of this on a throw. */
static std::atomic<int> g_tbar_set_count{0};
static std::atomic<int> g_tbar_release_count{0};
static std::atomic<int> g_tbar_first_release_raw_cc{-1};
static std::atomic<int> g_tbar_releases_before_cc124{0};
static std::atomic<int> g_tbar_writes_since_release{0};
static std::atomic<int> g_tbar_post_first_release_writes{0};
static std::atomic<int> g_tbar_writes_before_unpark{0};
static std::atomic<bool> g_tbar_awaiting_unpark{false};
#endif
static std::atomic<bool> g_tbar_debug_log{false};

/* UI-thread-only per-transition latch & active-transition guard state (zero timers) */
static uint64_t g_tbar_ui_last_released_epoch = 0ULL;
static bool g_tbar_ui_throw_active = false;
static uint64_t g_tbar_ui_throw_epoch = 0ULL; /* the epoch of the MIDI throw under way on OBS's thread (when active) */
static bool g_tbar_frontend_cb = false;       /* UI thread: our frontend event callback is registered */
static bool g_tbar_awaiting_transition_stop = false;

struct mfd_deferred_tbar_cmd {
	bool active;
	int pos_1024;
	bool do_set;
	bool do_release;
	uint64_t epoch;
};

static mfd_deferred_tbar_cmd g_pending_deferred_tbar = {false, 0, false, false, 0ULL};

/*
 * ---- The T-bar requests for Fadester's apps (T-bar design v7) ----
 * obs-websocket calls tbar_read, tbar_move and tbar_release on its own thread (obs/mfd-vendor-api.c, through
 * g_tbar_ops below). The door (obs/mfd-tbar-jobs.hpp) posts each one as a job to g_tbar_receiver, a QObject the plugin
 * owns, so it runs on OBS's thread; the work itself is core/tbar-work.c, which touches OBS only through tbar_host().
 * Everything below but the door's own calls runs on OBS's thread, and reads g_main_win only there.
 */
static mfd::TbarDesk g_tbar_desk;
static QObject *g_tbar_receiver = nullptr; /* made in mfd_tbar_init, deleted in mfd_tbar_shutdown */
static mfd_tbar_record g_tbar_record;
static QPointer<QSlider> g_job_slider;       /* the slider this request found, written only while it still passes */
static QPointer<QSlider> g_record_slider;    /* the slider whose signals end the record */
static uint64_t g_record_connect_seq = 0ULL; /* connect_record_signals calls, to notice one made from inside another */
static QMetaObject::Connection g_record_value_conn;
static QMetaObject::Connection g_record_release_conn;
static obs_source_t *g_watch_source = nullptr;   /* the record's transition, held while it is watched */
static std::atomic<bool> g_watch_started{false}; /* transition_start on the record's transition */
static std::atomic<bool> g_watch_stopped{false}; /* transition_stop on it */
/* Output 0 as each read in a job (or an event) found it, held until that job or event is over, so the identities the
 * work compares stay alive and cannot be reused by another source meanwhile. Scoped by marks (obs/mfd-tbar-refs.hpp):
 * an event handled inside a job releases only its own. */
static void release_source_ref(void *src)
{
	obs_source_release(static_cast<obs_source_t *>(src));
}
static mfd::RefStack g_job_refs(release_source_ref);

static const mfd_tbar_host *tbar_host(void);

/*
 * The found flag (the engine's MIDI driver reads it on its own thread), set on OBS's thread. Found again after it was
 * not: the engine recorded a T-bar error when it refused a command meanwhile, and that error makes the T-bar strip
 * unavailable to every writer, so it is cleared, queued (the engine may be the caller, in the middle of a step).
 */
static void store_slider_found(bool found)
{
	const bool was = g_slider_tbar_found.exchange(found, std::memory_order_relaxed);
	QCoreApplication *app = QCoreApplication::instance();
	if (found && !was && app) {
		QMetaObject::invokeMethod(
			app,
			[]() {
				if (g_tbar_receiver && g_slider_tbar_found.load(std::memory_order_relaxed)) {
					mfd_engine_clear_tbar_error(mfd_engine_get());
				}
			},
			Qt::QueuedConnection);
	}
}

static QWidget *tbar_main_window(void)
{
	if (!g_main_win) {
		g_main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
	}
	return g_main_win.data();
}

/*
 * The record ends when the slider changes outside the job's own write, and when a hand lets go of it (3.3). Returns
 * the slider still alive afterwards, or nullptr: ending a throw open on the old slider releases its transition, and
 * the code that runs then (the last reference of a source going) could destroy the new one. Callers cache only what
 * this returns. Not connected (and not remembered as connected) while the receiver is gone (shutdown).
 */
static QSlider *connect_record_signals(QSlider *slider)
{
	if (slider && g_record_slider.data() == slider) {
		return slider;
	}
	if (!slider && g_record_slider.isNull()) {
		/* the slider it was bound to is gone; a no-op when no throw is open (also after shutdown, whose record is
		 * ended and freed: open is false) */
		mfd_tbar_record_end(&g_tbar_record, tbar_host());
		return nullptr;
	}
	/* Another slider (or none) from now on. The old slider's signals go first, so nothing it sends while the old
	 * throw ends (its transition released) can reach the record. A throw open on the old one was bound to it: it ends
	 * here, while the new slider is held by a QPointer. */
	QObject::disconnect(g_record_value_conn);
	QObject::disconnect(g_record_release_conn);
	g_record_slider.clear();
	const bool was_open = g_tbar_record.open;
	const uint64_t seq = ++g_record_connect_seq;
	slider = mfd_tbar_slider_survives(slider, []() { mfd_tbar_record_end(&g_tbar_record, tbar_host()); });
	/* The code that ran while the old throw ended may have called this again (a lookup of its own): that call's
	 * connections stand, and this older one hands back what it connected. */
	if (seq != g_record_connect_seq) {
		/* the inner call's slider (connected, still alive), so the caller caches what that lookup found instead of
		 * marking the slider missing; checked again first, as the code that ran after that call could have changed
		 * it; nullptr when it found none or it no longer passes. Stricter than a plain lookup (Studio Mode too):
		 * a slider handed back from inside a cleanup is only trusted with everything checked. */
		QSlider *inner = g_record_slider.data();
		if (!inner || !g_tbar_receiver || !obs_frontend_preview_program_mode_active() ||
		    !mfd_tbar_slider_passes(inner, tbar_main_window())) {
			return nullptr;
		}
		return inner;
	}
	if (!slider || !g_tbar_receiver) {
		return nullptr; /* gone, or shut down: nothing to connect, nothing to drive */
	}
	/* ...and may have changed the slider, added a second one, or turned Studio Mode off: when a throw was ended, the
	 * whole rule is checked again (one walk) */
	if (was_open &&
	    (!obs_frontend_preview_program_mode_active() || !mfd_tbar_slider_passes(slider, tbar_main_window()))) {
		return nullptr;
	}
	g_record_slider = slider;
	/* Direct: the record must hear a change while it happens, also one made from inside the job's own write. The
	 * receiver lives on OBS's thread, as the slider does. */
	Q_ASSERT(g_tbar_receiver->thread() == slider->thread());
	g_record_value_conn = QObject::connect(
		slider, &QSlider::valueChanged, g_tbar_receiver,
		[](int value) { mfd_tbar_record_on_value_changed(&g_tbar_record, tbar_host(), value); },
		Qt::DirectConnection);
	g_record_release_conn = QObject::connect(
		slider, &QSlider::sliderReleased, g_tbar_receiver,
		[]() { mfd_tbar_record_on_slider_released(&g_tbar_record, tbar_host()); }, Qt::DirectConnection);
	return slider;
}

/* The one T-bar slider of 3.5, for the requests and the MIDI path alike */
static QSlider *locate_slider_tbar_on_ui_thread(void)
{
	QWidget *main_win = tbar_main_window();
	QSlider *slider = main_win ? mfd_tbar_find_slider(main_win) : nullptr;
	return connect_record_signals(slider);
}

/* Any thread (OBS stops a transition from its video or audio side): only a flag; the record ends at its next use, on
 * OBS's thread (core/tbar-work.c decides how a stop counts) */
static void on_watched_transition_start(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(cd);
	g_watch_started.store(true, std::memory_order_release);
}

static void on_watched_transition_stop(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(cd);
	g_watch_stopped.store(true, std::memory_order_release);
}

static bool host_closed(void *)
{
	return g_tbar_desk.closed();
}

static bool host_studio_mode(void *)
{
	return obs_frontend_preview_program_mode_active();
}

static void host_output0(void *, mfd_tbar_out0 *out)
{
	std::memset(out, 0, sizeof(*out));
	obs_source_t *tr = obs_get_output_source(0);
	if (!tr) {
		return;
	}
	out->present = true;
	out->source = tr; /* held in g_job_refs until the job or event is over */
	out->is_transition = obs_source_get_type(tr) == OBS_SOURCE_TYPE_TRANSITION;
	if (out->is_transition) {
		out->active = obs_transition_is_active(tr);
		out->cursor = obs_transition_get_time(tr);
	}
	g_job_refs.push(tr);
}

static bool host_slider_find(void *)
{
	/* One walk over OBS's sliders per job: the one slider that passes now, which is the cached one when that still
	 * passes, and otherwise takes its place (none when nothing passes) */
	QWidget *main_win = tbar_main_window();
	QSlider *found = main_win ? mfd_tbar_find_slider(main_win) : nullptr;
	found = connect_record_signals(found); /* nullptr if it did not survive the old record's end */
	if (found != g_tbar_slider.data()) {
		g_tbar_slider = found;
	}
	store_slider_found(found != nullptr);
	g_job_slider = g_tbar_slider.data();
	/* a disabled slider stays the one slider (kept in the cache) but is not driven: the request is refused as if
	 * there were none (tbar_no_slider). Ending an old record (above) runs other code: the slider must still be OBS's
	 * T-bar by class, shape and place, not only alive (the work checks it all again before its first write). */
	return !g_job_slider.isNull() && mfd_tbar_slider_shape_passes(g_job_slider.data(), main_win) &&
	       mfd_tbar_slider_drivable(g_job_slider.data());
}

/* After every call into OBS within one job: the job's slider still alive (the QPointer), still the cached one, still
 * under OBS's main window with the class and shape, and enabled. The "only one" walk over every QSlider was made once,
 * by host_slider_find at the start of this job; it is not repeated after every call. */
static bool host_slider_still_ok(void *)
{
	QSlider *slider = g_job_slider.data();
	return slider && slider == g_tbar_slider.data() && mfd_tbar_slider_shape_passes(slider, g_main_win.data()) &&
	       mfd_tbar_slider_drivable(slider);
}

static int host_slider_value(void *)
{
	return g_job_slider.isNull() ? -1 : g_job_slider->value();
}

static int host_slider_max(void *)
{
	return g_job_slider.isNull() ? 0 : g_job_slider->maximum();
}

static bool host_slider_signals_blocked(void *)
{
	return g_job_slider.isNull() || g_job_slider->signalsBlocked();
}

static void host_slider_write(void *, int value, bool block_signals)
{
	QSlider *slider = g_job_slider.data();
	if (!slider) {
		return;
	}
	if (!block_signals) {
		slider->setValue(value); /* as a hand would: OBS's TBarChanged hears it */
		return;
	}
	QPointer<QSlider> guard(slider);
	const bool was_blocked = slider->blockSignals(true);
	slider->setValue(value);
	if (guard) {
		guard->blockSignals(was_blocked);
	}
}

static void host_set_transition_time(void *, const void *source, int value)
{
	/* held in g_job_refs since this job read it from output 0 */
	obs_source_t *tr = const_cast<obs_source_t *>(static_cast<const obs_source_t *>(source));
	if (!tr || obs_source_get_type(tr) != OBS_SOURCE_TYPE_TRANSITION) {
		return;
	}
	/* as OBS's TBarChanged (frontend/widgets/OBSBasic_Transitions.cpp:822-823) */
	const float t = std::clamp(static_cast<float>(value) / 1024.0f, 0.01f, 0.99f);
	obs_transition_set_manual_time(tr, t);
}

static void host_release_tbar(void *)
{
	obs_frontend_release_tbar();
}

static bool host_midi_throw_active(void *)
{
	return g_tbar_ui_throw_active || g_tbar_awaiting_transition_stop;
}

static bool host_midi_parked(void *)
{
	return g_pending_deferred_tbar.active;
}

static bool host_preview_is_program(void *)
{
	obs_source_t *preview = obs_frontend_get_current_preview_scene();
	obs_source_t *program = obs_frontend_get_current_scene();
	const bool same = preview && program && preview == program;
	obs_source_release(preview);
	obs_source_release(program);
	return same;
}

static void host_unwatch(void *)
{
	/* taken out first: code that runs while the source is released (its last reference) can call this again */
	obs_source_t *src = g_watch_source;
	g_watch_source = nullptr;
	if (!src) {
		return;
	}
	signal_handler_t *sh = obs_source_get_signal_handler(src);
	if (sh) {
		signal_handler_disconnect(sh, "transition_start", on_watched_transition_start, nullptr);
		signal_handler_disconnect(sh, "transition_stop", on_watched_transition_stop, nullptr);
		signal_handler_disconnect(sh, "transition_video_stop", on_watched_transition_stop, nullptr);
	}
	obs_source_release(src);
}

static void host_watch(void *ctx, const void *source)
{
	host_unwatch(ctx);
	g_watch_started.store(false, std::memory_order_release);
	g_watch_stopped.store(false, std::memory_order_release);
	/* a reference of our own, taken from output 0 itself: `source` is only compared, never followed */
	obs_source_t *src = obs_get_output_source(0);
	signal_handler_t *sh = (src && src == source) ? obs_source_get_signal_handler(src) : nullptr;
	if (!sh) {
		obs_source_release(src);
		g_watch_started.store(true,
				      std::memory_order_release); /* cannot be watched: the record is not trusted */
		return;
	}
	signal_handler_connect(sh, "transition_start", on_watched_transition_start, nullptr);
	signal_handler_connect(sh, "transition_stop", on_watched_transition_stop, nullptr);
	/* OBS's own "transition stopped" event comes from this one: heard here, the event is not a late one */
	signal_handler_connect(sh, "transition_video_stop", on_watched_transition_stop, nullptr);
	g_watch_source = src;
}

/* The first write's watch (core/tbar-work.h): output 0's transition and every one in OBS's list (a scene's own
 * transition and the Fade OBS falls back on come from that list), each held while watched. Stops come from OBS's video
 * and audio side, so what was heard is kept under a lock. */
static std::mutex g_first_watch_mutex;
static mfd_tbar_first_watch g_first_watch;
static std::vector<obs_source_t *> g_first_watch_sources;

static void on_first_watch_start(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(data);
	const void *src = calldata_ptr(cd, "source");
	std::lock_guard<std::mutex> lock(g_first_watch_mutex);
	mfd_tbar_first_watch_on_start(&g_first_watch, src);
}

static void on_first_watch_stop(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(data);
	const void *src = calldata_ptr(cd, "source");
	std::lock_guard<std::mutex> lock(g_first_watch_mutex);
	mfd_tbar_first_watch_on_stop(&g_first_watch, src);
}

static void host_first_watch_end(void *)
{
	/* taken out first: nothing that runs while a source is released can see (or release) it again */
	std::vector<obs_source_t *> sources;
	sources.swap(g_first_watch_sources);
	for (obs_source_t *src : sources) {
		signal_handler_t *sh = obs_source_get_signal_handler(src);
		if (sh) {
			signal_handler_disconnect(sh, "transition_start", on_first_watch_start, nullptr);
			signal_handler_disconnect(sh, "transition_stop", on_first_watch_stop, nullptr);
			signal_handler_disconnect(sh, "transition_video_stop", on_first_watch_stop, nullptr);
		}
		obs_source_release(src);
	}
}

static void first_watch_add(obs_source_t *src)
{
	if (!src ||
	    std::find(g_first_watch_sources.begin(), g_first_watch_sources.end(), src) != g_first_watch_sources.end()) {
		return;
	}
	signal_handler_t *sh = obs_source_get_signal_handler(src);
	if (!sh) {
		std::lock_guard<std::mutex> lock(g_first_watch_mutex);
		mfd_tbar_first_watch_uncertain(&g_first_watch);
		return;
	}
	obs_source_t *held = obs_source_get_ref(src);
	if (!held) {
		std::lock_guard<std::mutex> lock(g_first_watch_mutex);
		mfd_tbar_first_watch_uncertain(&g_first_watch);
		return;
	}
	signal_handler_connect(sh, "transition_start", on_first_watch_start, nullptr);
	signal_handler_connect(sh, "transition_stop", on_first_watch_stop, nullptr);
	signal_handler_connect(sh, "transition_video_stop", on_first_watch_stop, nullptr);
	g_first_watch_sources.push_back(held);
}

static void host_first_watch_begin(void *ctx)
{
	host_first_watch_end(ctx);
	{
		std::lock_guard<std::mutex> lock(g_first_watch_mutex);
		mfd_tbar_first_watch_reset(&g_first_watch);
	}
	obs_source_t *out0 = obs_get_output_source(0);
	first_watch_add(out0);
	obs_source_release(out0);
	obs_frontend_source_list list = {};
	obs_frontend_get_transitions(&list);
	for (size_t i = 0; i < list.sources.num; ++i) {
		first_watch_add(list.sources.array[i]);
	}
	obs_frontend_source_list_free(&list);
	if (g_first_watch_sources.empty()) {
		std::lock_guard<std::mutex> lock(g_first_watch_mutex);
		mfd_tbar_first_watch_uncertain(&g_first_watch);
	}
}

static bool host_first_watch_one_start(void *, const void *source)
{
	/* a transition the watch did not hold could have started unheard */
	if (std::find(g_first_watch_sources.begin(), g_first_watch_sources.end(), source) ==
	    g_first_watch_sources.end()) {
		return false;
	}
	std::lock_guard<std::mutex> lock(g_first_watch_mutex);
	return mfd_tbar_first_watch_one_start(&g_first_watch, source);
}

static bool host_first_watch_no_start(void *)
{
	std::lock_guard<std::mutex> lock(g_first_watch_mutex);
	return mfd_tbar_first_watch_no_start(&g_first_watch);
}

static bool host_watch_started(void *)
{
	return g_watch_started.load(std::memory_order_acquire);
}

static bool host_watch_stopped(void *)
{
	return g_watch_stopped.load(std::memory_order_acquire);
}

static uint64_t host_names_forgotten(void *)
{
	const uint64_t raised = g_tbar_desk.raise_epoch();
	if (raised != 0) {
		obs_log(LOG_INFO, "T-bar requests: the list of used throw names started over; the epoch was raised");
	}
	return raised;
}

static bool host_job_fenced_out(void *)
{
	return g_tbar_desk.current_job_fenced_out();
}

/* A number that changes whenever the recognised slider is another object: a different pointer, or the same address
 * after the old slider was destroyed (the QPointer cleared itself). 0 for none. OBS's thread. */
static uint64_t g_slider_gen = 1;
static QPointer<QSlider> g_slider_gen_of;
static bool g_slider_gen_held = false;

static uint64_t slider_generation_of(QSlider *slider)
{
	if (g_slider_gen_held && (g_slider_gen_of.isNull() || g_slider_gen_of.data() != slider)) {
		++g_slider_gen;
		g_slider_gen_held = false;
	}
	if (!g_slider_gen_held && slider) {
		g_slider_gen_of = slider;
		g_slider_gen_held = true;
	}
	return slider ? g_slider_gen : 0;
}

static uint64_t host_slider_generation(void *)
{
	return slider_generation_of(g_job_slider.data());
}

static const mfd_tbar_host *tbar_host(void)
{
	static const mfd_tbar_host host = {
		nullptr,
		host_closed,
		host_studio_mode,
		host_output0,
		host_slider_find,
		host_slider_still_ok,
		host_slider_value,
		host_slider_max,
		host_slider_signals_blocked,
		host_slider_write,
		host_set_transition_time,
		host_release_tbar,
		host_midi_throw_active,
		host_midi_parked,
		host_preview_is_program,
		host_watch,
		host_unwatch,
		host_watch_started,
		host_watch_stopped,
		host_first_watch_begin,
		host_first_watch_end,
		host_first_watch_one_start,
		host_first_watch_no_start,
		host_names_forgotten,
		host_job_fenced_out,
		host_slider_generation,
	};
	return &host;
}

/* obs-websocket's thread: the door, then the job on OBS's thread. At most 150 milliseconds for the job to start, at
 * most 300 more for it to end (3.1). */
static void tbar_ops_call(const mfd_tbar_request *req, mfd_tbar_answer *answer)
{
	const mfd_tbar_request request = *req;
	g_tbar_desk.call(
		request,
		[request](mfd_tbar_answer &a) {
			const size_t refs_mark = g_job_refs.mark();
			mfd_tbar_work(tbar_host(), &g_tbar_record, &request, &a);
			g_job_refs.release_since(refs_mark);
		},
		*answer, std::chrono::milliseconds(150), std::chrono::milliseconds(300));
}

static void tbar_ops_close(void)
{
	g_tbar_desk.close();
}

static uint64_t tbar_ops_epoch(void)
{
	return g_tbar_desk.epoch();
}

static const mfd_vendor_tbar_ops g_tbar_ops = {
	tbar_ops_call, tbar_ops_call, tbar_ops_call, tbar_ops_close, tbar_ops_epoch,
};

void mfd_tbar_reset_release_latch(void)
{
	g_tbar_throw_epoch.fetch_add(1ULL, std::memory_order_acq_rel);
	g_tbar_release_latched.store(false, std::memory_order_release);
	g_last_pos_1024.store(0, std::memory_order_relaxed);
}

bool mfd_tbar_is_release_latched(void)
{
	return g_tbar_release_latched.load(std::memory_order_acquire);
}

static const char *takeover_state_str(enum mfd_takeover_state st)
{
	switch (st) {
	case MFD_TAKEOVER_ENGAGED:
		return "ENGAGED";
	case MFD_TAKEOVER_WAITING:
		return "WAITING";
	case MFD_TAKEOVER_PARKED:
		return "PARKED";
	default:
		return "UNKNOWN";
	}
}

#ifdef MFD_ENABLE_SELF_TEST
/* OBS 33 gives the Studio Mode Transition button no object name and translates its text, so it is found by place:
 * the first visible push button with text in the layout that holds the T-bar slider (OBSBasic_StudioMode.cpp puts
 * the Transition button row above the quick transitions and the slider; the dots button beside it has no text). */
static QPushButton *first_text_button_in_layout(QLayout *layout)
{
	if (!layout) {
		return nullptr;
	}
	for (int i = 0; i < layout->count(); ++i) {
		QLayoutItem *item = layout->itemAt(i);
		if (!item) {
			continue;
		}
		if (auto *b = qobject_cast<QPushButton *>(item->widget())) {
			if (b->isVisible() && !b->text().trimmed().isEmpty()) {
				return b;
			}
		}
		if (QPushButton *b = first_text_button_in_layout(item->layout())) {
			return b;
		}
	}
	return nullptr;
}

static QPushButton *locate_studio_transition_button_on_ui_thread(void)
{
	if (!g_tbar_slider) {
		return nullptr;
	}
	for (QWidget *host = g_tbar_slider->parentWidget(); host; host = host->parentWidget()) {
		if (QPushButton *b = first_text_button_in_layout(host->layout())) {
			return b;
		}
		if (host->parentWidget() == static_cast<QWidget *>(obs_frontend_get_main_window())) {
			break;
		}
	}
	return nullptr;
}
#endif

static void refresh_studio_mode_state_on_ui_thread(void)
{
	if (!g_main_win) {
		g_main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
	}
	bool active = obs_frontend_preview_program_mode_active();
	g_studio_mode_active.store(active, std::memory_order_relaxed);

	if (!active) {
		g_tbar_slider.clear();
		store_slider_found(false);
		g_logged_missing_error.store(false, std::memory_order_relaxed);
		g_logged_disabled_warning.store(false, std::memory_order_relaxed);
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		return;
	}

	if (!g_tbar_slider.isNull() && mfd_tbar_slider_shape_passes(g_tbar_slider.data(), tbar_main_window())) {
		/* C-08: the slider found earlier is still alive (the QPointer clears itself when OBS destroys it) and still
		 * OBS's T-bar by class and shape, so the end of every transition does not search all of OBS's widgets again
		 * and write a log line. One that changed is looked up again below. */
		store_slider_found(true);
		return;
	}

	QSlider *slider = locate_slider_tbar_on_ui_thread();
	g_tbar_slider = slider;
	if (slider) {
		store_slider_found(true);
		g_logged_missing_error.store(false, std::memory_order_relaxed);
		g_logged_disabled_warning.store(false, std::memory_order_relaxed);
		obs_log(LOG_INFO, "Studio Mode T-bar QSlider ('slider-tbar') resolved (range %d..%d)",
			slider->minimum(), slider->maximum());
	} else {
		store_slider_found(false);
		if (!g_logged_missing_error.exchange(true, std::memory_order_relaxed)) {
			obs_log(LOG_ERROR,
				"CRITICAL: Studio Mode is active, but Qt QSlider with property class='slider-tbar' was not found in OBS main window! T-bar sync disabled.");
		}
	}
}

static void execute_tbar_on_ui_thread(int pos_1024, bool do_set, bool do_release, uint64_t epoch);

/* Whether the transition on output 0 is running and has not reached its end: a manual (T-bar) throw under way. */
static bool output0_transition_is_midway(void)
{
	obs_source_t *tr = obs_get_output_source(0);
	if (!tr) {
		return false;
	}
	const bool midway = obs_source_get_type(tr) == OBS_SOURCE_TYPE_TRANSITION && obs_transition_is_active(tr) &&
			    obs_transition_get_time(tr) < 1.0f;
	obs_source_release(tr);
	return midway;
}

/*
 * OBS 33 raises TRANSITION_STOPPED when the video side of a transition stops; the audio side stops later, and until
 * then obs_transition_is_active() stays true. A command parked in that gap has no later event to flush it, so it is
 * tried again until the transition is really over (at most about 3 s), then run. The retry has no timer of its own
 * (C-07): the engine's video tick sees g_deferred_retry_wanted through mfd_tbar_deferred() and asks the UI thread's
 * flush to call back, about every 25 ms.
 */
#define MFD_TBAR_DEFERRED_MAX_NS 3000000000ULL
static uint64_t g_deferred_tbar_since_ns = 0ULL; /* when the parked command began to wait; 0 = not waiting */
static std::atomic<bool> g_deferred_retry_wanted{false};

static void flush_deferred_tbar_on_ui_thread(void);

static void schedule_deferred_flush(void)
{
	if (g_deferred_tbar_since_ns == 0ULL) {
		g_deferred_tbar_since_ns = os_gettime_ns();
	}
	g_deferred_retry_wanted.store(true, std::memory_order_release);
}

/* mfd_tbar_deferred_fn: see mfd-engine.h. */
static bool slider_relook_wanted(void);
static void request_slider_reresolve(uint64_t refused_epoch);

/* Also the clock for looking for a missing or ambiguous slider again (slider_relook_wanted). */
static bool mfd_tbar_deferred(bool run)
{
	if (!run) {
		return g_deferred_retry_wanted.load(std::memory_order_acquire) || slider_relook_wanted();
	}
	if (g_deferred_retry_wanted.exchange(false, std::memory_order_acq_rel)) {
		flush_deferred_tbar_on_ui_thread();
	}
	if (slider_relook_wanted()) {
		request_slider_reresolve(g_tbar_throw_epoch.load(std::memory_order_acquire));
	}
	return g_deferred_retry_wanted.load(std::memory_order_acquire) || slider_relook_wanted();
}

/* The parked command is given up: the engine has counted its throw as running or done, so it is told to start over
 * (as when OBS resets the T-bar itself), or the strip would show a finished throw that never reached Program. Queued:
 * the caller may be inside an engine step. */
static void drop_deferred_tbar_on_ui_thread(void)
{
	g_pending_deferred_tbar.active = false;
	g_deferred_tbar_since_ns = 0ULL;
	g_deferred_retry_wanted.store(false, std::memory_order_release);
	QWidget *main_win = g_main_win.data();
	if (main_win) {
		QMetaObject::invokeMethod(
			main_win,
			[]() {
				if (!g_tbar_ui_throw_active && !g_pending_deferred_tbar.active) {
					mfd_engine_on_external_tbar_reset(mfd_engine_get());
				}
			},
			Qt::QueuedConnection);
	}
}

static void flush_deferred_tbar_on_ui_thread(void)
{
	if (!g_pending_deferred_tbar.active) {
		g_deferred_tbar_since_ns = 0ULL;
		return;
	}
	obs_source_t *tr = obs_get_output_source(0);
	const bool active_tr = tr ? obs_transition_is_active(tr) : false;
	if (tr) {
		obs_source_release(tr);
	}
	if (g_tbar_awaiting_transition_stop && active_tr) {
		return; /* the coming TRANSITION_STOPPED flushes it */
	}
	if (active_tr) {
		const uint64_t now_ns = os_gettime_ns();
		if (g_deferred_tbar_since_ns == 0ULL) {
			g_deferred_tbar_since_ns = now_ns;
		}
		if (now_ns - g_deferred_tbar_since_ns > MFD_TBAR_DEFERRED_MAX_NS || !g_main_win) {
			obs_log(LOG_WARNING, "Deferred T-bar command dropped: the previous transition did not finish.");
			drop_deferred_tbar_on_ui_thread();
			return;
		}
		schedule_deferred_flush();
		return;
	}
	g_deferred_tbar_since_ns = 0ULL;
	g_tbar_awaiting_transition_stop = false;
	const mfd_deferred_tbar_cmd cmd = g_pending_deferred_tbar;
	g_pending_deferred_tbar.active = false;
	/* a throw that started meanwhile is newer: the parked command must not move or release it */
	if (g_tbar_ui_throw_active || cmd.epoch < g_tbar_throw_epoch.load(std::memory_order_acquire)) {
		return;
	}
	execute_tbar_on_ui_thread(cmd.pos_1024, cmd.do_set, cmd.do_release, cmd.epoch);
}

/*
 * The MIDI path met OBS's T-bar slider disabled (a theme or another plugin; OBS 33 itself never disables it), or gone
 * (not recognised) in the middle of a throw. When in doubt, nothing is written (T-bar design v7): no slider write and no release, also when the engine has already
 * latched the release and counted the throw as done. A MIDI throw under way ends here, as when a hand takes it:
 * - Midi Fadester's own throw state is cleared, so the T-bar requests are not kept busy once the slider is enabled
 *   again, and a parked command is dropped;
 * - this throw's epoch counts as released, so no later command of it writes or releases;
 * - the engine is told, queued (it may be the caller, under its lock): a throw it still counts as running ends there,
 *   with its release latch, so the next throw can start.
 * OBS's T-bar stays where it is, for the operator to finish (drag it to an end and let go). A disabled slider is said
 * once per stretch of it being disabled; a missing one is said by the caller, as before.
 */
/* The MIDI path's throw state, through core/tbar-midi.h */
static struct mfd_tbar_midi_ui_state midi_ui_state(void)
{
	struct mfd_tbar_midi_ui_state st = {};
	st.throw_active = g_tbar_ui_throw_active;
	st.awaiting_stop = g_tbar_awaiting_transition_stop;
	st.parked = g_pending_deferred_tbar.active;
	st.last_released_epoch = g_tbar_ui_last_released_epoch;
	return st;
}

static void set_midi_ui_state(const struct mfd_tbar_midi_ui_state &st)
{
	g_tbar_ui_throw_active = st.throw_active;
	g_tbar_awaiting_transition_stop = st.awaiting_stop;
	g_pending_deferred_tbar.active = st.parked;
	g_tbar_ui_last_released_epoch = st.last_released_epoch;
}

static void midi_throw_left_to_operator_on_ui_thread(uint64_t epoch)
{
	if (!g_tbar_slider.isNull() && !mfd_tbar_slider_drivable(g_tbar_slider.data()) &&
	    !g_logged_disabled_warning.exchange(true, std::memory_order_relaxed)) {
		obs_log(LOG_WARNING,
			"Studio Mode 'slider-tbar' QSlider is disabled: the MIDI T-bar throw is left where it is, to the operator.");
	}
	struct mfd_tbar_midi_ui_state st = midi_ui_state();
	mfd_tbar_midi_leave_to_operator(&st, epoch);
	set_midi_ui_state(st);
	g_deferred_tbar_since_ns = 0ULL;
	QWidget *main_win = g_main_win.data();
	if (main_win) {
		QMetaObject::invokeMethod(
			main_win,
			[epoch]() {
				/* a throw that started after this was queued is a new one: leave it. Its first command may still
				 * be queued (g_tbar_ui_throw_active not yet set), but the engine let go of the latch for it, which
				 * raised the throw epoch past this one. */
				if (mfd_tbar_midi_engine_reset_applies(
					    g_tbar_ui_throw_active, g_tbar_throw_epoch.load(std::memory_order_acquire),
					    epoch)) {
					mfd_engine_on_external_tbar_reset(mfd_engine_get());
				}
			},
			Qt::QueuedConnection);
	}
}

static void execute_tbar_on_ui_thread(int pos_1024, bool do_set, bool do_release, uint64_t epoch)
{
	if (!obs_frontend_preview_program_mode_active()) {
		g_studio_mode_active.store(false, std::memory_order_relaxed);
		g_tbar_slider.clear();
		store_slider_found(false);
		g_tbar_ui_throw_active = false;
		g_tbar_awaiting_transition_stop = false;
		g_pending_deferred_tbar.active = false;
		return;
	}

	/* While OBS clears its scene data (a scene collection switch, or exit) it empties output 0 and runs queued
	 * events: OBS's T-bar code would then use the missing transition without a check (C-02). */
	obs_source_t *out0 = obs_get_output_source(0);
	if (!out0) {
		g_tbar_ui_throw_active = false;
		g_tbar_awaiting_transition_stop = false;
		g_pending_deferred_tbar.active = false;
		/* The engine counts this throw as running: end it there too, queued, because the engine may be the caller
		 * of this function, in the middle of a step under its lock. OBS runs queued events while it clears the
		 * collection, so this lands before the next collection's first throw. */
		QWidget *main_win = g_main_win.data();
		if (main_win && (do_set || do_release)) {
			QMetaObject::invokeMethod(
				main_win,
				[epoch]() {
					/* a throw that started after this was queued is the next collection's: leave it (QA-07),
					 * also while its first command is still queued (its throw epoch is higher) */
					if (mfd_tbar_midi_engine_reset_applies(
						    g_tbar_ui_throw_active,
						    g_tbar_throw_epoch.load(std::memory_order_acquire), epoch)) {
						mfd_engine_on_external_tbar_reset(mfd_engine_get());
					}
				},
				Qt::QueuedConnection);
		}
		return;
	}
	obs_source_release(out0);

	/* The exactly-one walk over OBS's sliders for every MIDI command, so a duplicate that appeared since the last
	 * command (also within a throw) is caught before anything is written. It costs one findChildren<QSlider *>(), which
	 * visits every QObject under OBS's main window and keeps the sliders, at most once per video frame: the engine
	 * sends the T-bar at most one command per tick. */
	{
		QSlider *now = mfd_tbar_slider_refresh(g_tbar_slider.data(), tbar_main_window(), true);
		now = connect_record_signals(now); /* nullptr if it did not survive the old record's end */
		if (now != g_tbar_slider.data()) {
			g_tbar_slider = now;
		}
		store_slider_found(now != nullptr);
	}

	/*
	 * core/tbar-midi.h decides, in this order:
	 * - the per-transition release latch: between one manual transition start and the next unpark (next epoch), at
	 *   most ONE release may execute and zero slider writes may occur after release; an old throw's move is dropped;
	 * - no slider recognised: nothing is written, and a throw under way is left to the operator (it would otherwise
	 *   keep the T-bar requests and the scene buttons busy);
	 * - the one slider, but disabled (a theme or another plugin; OBS 33 itself never disables it): not driven, and a
	 *   throw under way is left to the operator.
	 */
	struct mfd_tbar_midi_before before = {};
	before.epoch = epoch;
	before.last_released_epoch = g_tbar_ui_last_released_epoch;
	before.throw_epoch = g_tbar_throw_epoch.load(std::memory_order_acquire);
	before.do_set = do_set;
	before.do_release = do_release;
	before.throw_active = g_tbar_ui_throw_active;
	before.slider_present = !g_tbar_slider.isNull();
	before.slider_drivable = before.slider_present && mfd_tbar_slider_drivable(g_tbar_slider.data());
	struct mfd_tbar_midi_decision decision;
	mfd_tbar_midi_decide_before(&before, &decision);
	if (decision.step == MFD_TBAR_MIDI_NO_SLIDER &&
	    !g_logged_missing_error.exchange(true, std::memory_order_relaxed)) {
		obs_log(LOG_ERROR,
			"CRITICAL: Studio Mode 'slider-tbar' QSlider missing during T-bar throw! Aborting T-bar update.");
	}
	if (decision.hand_off) {
		midi_throw_left_to_operator_on_ui_thread(epoch);
	}
	if (decision.step != MFD_TBAR_MIDI_GO) {
		return;
	}
	g_logged_disabled_warning.store(false, std::memory_order_relaxed); /* drivable again: a later disable is said */

	/* the slider this command was decided on and writes to: every later step is checked against this one */
	const QPointer<QSlider> written = g_tbar_slider;
	/* Whether that slider is still the one (core/tbar-midi.h): alive, still the cached slider, still OBS's T-bar by
	 * class and shape, enabled, with Studio Mode on. Read after each step that runs other code. */
	const auto slider_still_ours = [&written]() {
		struct mfd_tbar_midi_after after = {};
		/* output 0 first, and its reference let go before anything else is read: releasing it can run other code
		 * (its last reference, when output 0 was replaced meanwhile), which could destroy or change the slider or
		 * turn Studio Mode off; the slider and Studio Mode are read after that, and nothing runs between those reads
		 * and the step they allow */
		obs_source_t *out0_now = obs_get_output_source(0);
		after.output0 = out0_now != nullptr;
		obs_source_release(out0_now);
		after.slider_alive = !written.isNull();
		after.same_slider = after.slider_alive && written.data() == g_tbar_slider.data();
		after.shape_passes = after.slider_alive &&
				     mfd_tbar_slider_shape_passes(written.data(), tbar_main_window());
		after.drivable = after.slider_alive && mfd_tbar_slider_drivable(written.data());
		after.studio_mode = obs_frontend_preview_program_mode_active();
		if (mfd_tbar_midi_may_go_on(&after)) {
			return true;
		}
		if (!after.slider_alive && !g_logged_missing_error.exchange(true, std::memory_order_relaxed)) {
			obs_log(LOG_ERROR,
				"CRITICAL: Studio Mode 'slider-tbar' QSlider missing during T-bar throw! Aborting T-bar update.");
		}
		return false;
	};

	/*
	 * Guard against OBSBasic::TransitionToScene stillTransitioning race:
	 * If a previous completed throw is still finishing its TransitionStopped swap,
	 * coalesce this new throw's start until TransitionStopped finishes.
	 */
	if (!g_tbar_ui_throw_active && (do_set || do_release)) {
		obs_source_t *tr_chk = obs_get_output_source(0);
		const bool tr_busy = g_tbar_awaiting_transition_stop || (tr_chk && obs_transition_is_active(tr_chk));
		if (tr_chk) {
			obs_source_release(tr_chk);
		}
		if (tr_busy) {
			if (!g_pending_deferred_tbar.active || epoch > g_pending_deferred_tbar.epoch) {
				g_pending_deferred_tbar = {true, pos_1024, do_set, do_release, epoch};
				g_deferred_tbar_since_ns = 0ULL; /* a new command gets the whole wait */
			} else if (epoch == g_pending_deferred_tbar.epoch && !g_pending_deferred_tbar.do_release) {
				g_pending_deferred_tbar.pos_1024 = pos_1024;
				g_pending_deferred_tbar.do_set = g_pending_deferred_tbar.do_set || do_set;
				g_pending_deferred_tbar.do_release = g_pending_deferred_tbar.do_release || do_release;
			}
			if (!g_tbar_awaiting_transition_stop) {
				/* parked after TRANSITION_STOPPED already came (audio tail): no event will flush it */
				schedule_deferred_flush();
			}
			return;
		}
	}

	const bool dbg = g_tbar_debug_log.load(std::memory_order_relaxed) ||
			 qEnvironmentVariableIsSet("MFD_TBAR_DEBUG");
	if (dbg && (do_set || do_release)) {
		struct mfd_engine *eng_dbg = mfd_engine_get();
		int raw_cc = -1;
		float raw_norm = -1.0f;
		const char *st_str = "NO_ENGINE";
		float peak = -1.0f;
		int pol_rev = 0;
		if (eng_dbg) {
			mfd_engine_lock(eng_dbg);
			raw_cc = eng_dbg->has_last_midi ? (int)eng_dbg->last_midi_decoded.raw_value : -1;
			raw_norm = eng_dbg->fader_slots[0].last_raw_norm;
			st_str = takeover_state_str(eng_dbg->fader_slots[0].takeover.state);
			peak = eng_dbg->fader_slots[0].takeover.parked_peak;
			pol_rev = (int)eng_dbg->fader_slots[0].takeover.polarity_reversed;
			mfd_engine_unlock(eng_dbg);
		}
		obs_source_t *tr_dbg = obs_get_output_source(0);
		float tr_t = tr_dbg ? obs_transition_get_time(tr_dbg) : -1.0f;
		if (tr_dbg) {
			obs_source_release(tr_dbg);
		}
		obs_source_t *prev_s = obs_frontend_get_current_preview_scene();
		obs_source_t *prog_s = obs_frontend_get_current_scene();
		obs_log(LOG_INFO,
			"TBAR DEBUG: write=%d(pos=%d slider_before=%d) release=%d raw_cc=%d raw_norm=%.4f state=%s peak=%.4f pol_rev=%d tr_time=%.4f epoch=%llu preview='%s' program='%s'",
			(int)do_set, pos_1024, g_tbar_slider ? g_tbar_slider->value() : -1, (int)do_release, raw_cc,
			raw_norm, st_str, peak, pol_rev, tr_t, static_cast<unsigned long long>(epoch),
			(prev_s && obs_source_get_name(prev_s)) ? obs_source_get_name(prev_s) : "",
			(prog_s && obs_source_get_name(prog_s)) ? obs_source_get_name(prog_s) : "");
		if (prev_s) {
			obs_source_release(prev_s);
		}
		if (prog_s) {
			obs_source_release(prog_s);
		}
	}

	/* the MIDI path writes the T-bar: a throw an app opened is over (T-bar design v7, 3.3) */
	if (do_set || do_release) {
		mfd_tbar_record_on_midi_write(&g_tbar_record, tbar_host());
		/* ending the record stops its watch, which releases a source: other code may have run */
		if (!slider_still_ours()) {
			midi_throw_left_to_operator_on_ui_thread(epoch);
			return;
		}
	}

	if (do_set) {
		/*
		 * Sync both OBSBasic::tBar QSlider value and OBS transition position so that
		 * obs_frontend_release_tbar() sees tBar->value() >= 921 at completion and does not
		 * snap back to the old scene (OBSStudioAPI.cpp:115 vs OBSBasic_Transitions.cpp:752).
		 */
		g_tbar_ui_throw_active = true;
		g_tbar_ui_throw_epoch = epoch;
		QSlider *slider = written.data(); /* alive: just checked, and nothing ran since */
		slider->blockSignals(true);
		slider->setValue(pos_1024);
		if (written) {
			written->blockSignals(false);
		}
		obs_frontend_set_tbar_position(pos_1024);
#ifdef MFD_ENABLE_SELF_TEST
		g_tbar_set_count.fetch_add(1, std::memory_order_relaxed);
		g_tbar_writes_since_release.fetch_add(1, std::memory_order_relaxed);
		if (g_tbar_release_count.load(std::memory_order_relaxed) >= 1) {
			g_tbar_post_first_release_writes.fetch_add(1, std::memory_order_relaxed);
		}
#endif
	}

	/* obs_frontend_set_tbar_position runs OBS's T-bar code, which tells other plugins at once (and the record's end
	 * may release a source): one of them may have destroyed, replaced or disabled the slider, or turned Studio Mode
	 * off, and a nested request may have cached another slider. The slider written to must still be the one: alive,
	 * still the cached slider, still OBS's T-bar by class and shape, enabled, with Studio Mode on. Otherwise the throw
	 * (and a release still to come) is left to the operator. */
	if (do_set && !slider_still_ours()) {
		midi_throw_left_to_operator_on_ui_thread(epoch);
		return;
	}

	if (do_release) {
		struct mfd_tbar_midi_ui_state st = midi_ui_state();
		mfd_tbar_midi_mark_released(&st, epoch); /* never goes back */
		set_midi_ui_state(st);
		obs_frontend_release_tbar();
		obs_source_t *tr_rel = obs_get_output_source(0);
		if (tr_rel) {
			obs_transition_set_manual_torque(tr_rel, 0.0f, 0.0f);
			if (obs_transition_is_active(tr_rel)) {
				g_tbar_awaiting_transition_stop = true;
			}
			obs_source_release(tr_rel);
		}
#ifdef MFD_ENABLE_SELF_TEST
		g_tbar_release_count.fetch_add(1, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);
#endif
	}
}

#ifdef MFD_ENABLE_SELF_TEST
static obs_data_t *call_real_ws_vendor_request_for_vendor(const char *vendor_name, const char *request_type,
							  obs_data_t *vendor_req_data)
{
	obs_data_t *outer = obs_data_create();
	obs_data_set_string(outer, "vendorName", vendor_name);
	obs_data_set_string(outer, "requestType", request_type);
	if (vendor_req_data) {
		obs_data_set_obj(outer, "requestData", vendor_req_data);
	}

	struct obs_websocket_request_response *resp = obs_websocket_call_request("CallVendorRequest", outer);
	obs_data_release(outer);

	if (!resp) {
		return nullptr;
	}
	obs_data_t *parsed = nullptr;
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

static obs_data_t *call_real_ws_vendor_request(const char *request_type, obs_data_t *vendor_req_data)
{
	return call_real_ws_vendor_request_for_vendor(MFD_VENDOR_NAME, request_type, vendor_req_data);
}

static double srgb_nonlinear_to_linear_channel(double u)
{
	return (u <= 0.04045) ? (u / 12.92) : std::pow((u + 0.055) / 1.055, 2.4);
}

static bool capture_source_screenshot_avg_rgb(const char *source_name, float *out_r, float *out_g, float *out_b,
					      float *out_srgb_brightness)
{
	obs_data_t *req = obs_data_create();
	obs_data_set_string(req, "sourceName", source_name);
	obs_data_set_string(req, "imageFormat", "bmp");
	obs_data_set_int(req, "imageWidth", 64);
	obs_data_set_int(req, "imageHeight", 64);

	struct obs_websocket_request_response *resp = obs_websocket_call_request("GetSourceScreenshot", req);
	obs_data_release(req);

	if (!resp) {
		obs_log(LOG_ERROR, "GetSourceScreenshot returned null response for '%s'", source_name);
		return false;
	}

	bool ok = false;
	if (resp->status_code == 100 && resp->response_data) {
		obs_data_t *full = obs_data_create_from_json(resp->response_data);
		if (full) {
			const char *img_data = obs_data_get_string(full, "imageData");
			obs_data_t *rdata = nullptr;
			if (!img_data || img_data[0] == '\0') {
				rdata = obs_data_get_obj(full, "responseData");
				if (rdata) {
					img_data = obs_data_get_string(rdata, "imageData");
				}
			}
			const char *comma = img_data ? std::strchr(img_data, ',') : nullptr;
			if (comma && comma[1] != '\0') {
				QByteArray b64(comma + 1);
				QByteArray raw = QByteArray::fromBase64(b64);
				QImage img = QImage::fromData(raw, "BMP");
				if (!img.isNull() && img.width() > 0 && img.height() > 0) {
					double sum_r = 0.0;
					double sum_g = 0.0;
					double sum_b = 0.0;
					double sum_srgb = 0.0;
					const int w = img.width();
					const int h = img.height();
					for (int y = 0; y < h; ++y) {
						for (int x = 0; x < w; ++x) {
							const QColor c = img.pixelColor(x, y);
							sum_r += srgb_nonlinear_to_linear_channel(c.redF());
							sum_g += srgb_nonlinear_to_linear_channel(c.greenF());
							sum_b += srgb_nonlinear_to_linear_channel(c.blueF());
							sum_srgb += c.redF() + c.greenF() + c.blueF();
						}
					}
					const double total = static_cast<double>(w) * static_cast<double>(h);
					*out_r = static_cast<float>(sum_r / total);
					*out_g = static_cast<float>(sum_g / total);
					*out_b = static_cast<float>(sum_b / total);
					if (out_srgb_brightness) {
						*out_srgb_brightness = static_cast<float>(sum_srgb / total);
					}
					ok = true;
				}
			}
			if (rdata) {
				obs_data_release(rdata);
			}
			obs_data_release(full);
		}
	} else {
		obs_log(LOG_ERROR, "GetSourceScreenshot failed for '%s': status=%u comment=%s", source_name,
			resp->status_code, resp->comment ? resp->comment : "");
	}

	obs_websocket_request_response_free(resp);
	return ok;
}

static bool capture_source_screenshot_by_uuid_srgb(const char *source_uuid, float *out_srgb_r, float *out_srgb_g,
						   float *out_srgb_b)
{
	if (!source_uuid || source_uuid[0] == '\0') {
		return false;
	}
	obs_data_t *req = obs_data_create();
	obs_data_set_string(req, "sourceUuid", source_uuid);
	obs_data_set_string(req, "imageFormat", "bmp");
	obs_data_set_int(req, "imageWidth", 64);
	obs_data_set_int(req, "imageHeight", 64);

	struct obs_websocket_request_response *resp = obs_websocket_call_request("GetSourceScreenshot", req);
	obs_data_release(req);

	if (!resp) {
		obs_log(LOG_ERROR, "GetSourceScreenshot returned null response for uuid '%s'", source_uuid);
		return false;
	}

	bool ok = false;
	if (resp->status_code == 100 && resp->response_data) {
		obs_data_t *full = obs_data_create_from_json(resp->response_data);
		if (full) {
			const char *img_data = obs_data_get_string(full, "imageData");
			obs_data_t *rdata = nullptr;
			if (!img_data || img_data[0] == '\0') {
				rdata = obs_data_get_obj(full, "responseData");
				if (rdata) {
					img_data = obs_data_get_string(rdata, "imageData");
				}
			}
			const char *comma = img_data ? std::strchr(img_data, ',') : nullptr;
			if (comma && comma[1] != '\0') {
				QByteArray b64(comma + 1);
				QByteArray raw = QByteArray::fromBase64(b64);
				QImage img = QImage::fromData(raw, "BMP");
				if (!img.isNull() && img.width() > 0 && img.height() > 0) {
					double sum_r = 0.0;
					double sum_g = 0.0;
					double sum_b = 0.0;
					const int w = img.width();
					const int h = img.height();
					for (int y = 0; y < h; ++y) {
						for (int x = 0; x < w; ++x) {
							const QColor c = img.pixelColor(x, y);
							sum_r += c.redF();
							sum_g += c.greenF();
							sum_b += c.blueF();
						}
					}
					const double total = static_cast<double>(w) * static_cast<double>(h);
					if (out_srgb_r) {
						*out_srgb_r = static_cast<float>(sum_r / total);
					}
					if (out_srgb_g) {
						*out_srgb_g = static_cast<float>(sum_g / total);
					}
					if (out_srgb_b) {
						*out_srgb_b = static_cast<float>(sum_b / total);
					}
					ok = true;
				}
			}
			if (rdata) {
				obs_data_release(rdata);
			}
			obs_data_release(full);
		}
	} else {
		obs_log(LOG_ERROR, "GetSourceScreenshot failed for uuid '%s': status=%u comment=%s", source_uuid,
			resp->status_code, resp->comment ? resp->comment : "");
	}

	obs_websocket_request_response_free(resp);
	return ok;
}

static const char *selftest_program_tap_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return "Midi Fadester — Self-Test Program Tap";
}

static void *selftest_program_tap_create(obs_data_t *settings, obs_source_t *source)
{
	UNUSED_PARAMETER(settings);
	return source;
}

static void selftest_program_tap_destroy(void *data)
{
	UNUSED_PARAMETER(data);
}

static uint32_t selftest_program_tap_get_width(void *data)
{
	UNUSED_PARAMETER(data);
	obs_source_t *tr = obs_get_output_source(0);
	uint32_t w = tr ? obs_source_get_width(tr) : 1920U;
	if (tr) {
		obs_source_release(tr);
	}
	return w ? w : 1920U;
}

static uint32_t selftest_program_tap_get_height(void *data)
{
	UNUSED_PARAMETER(data);
	obs_source_t *tr = obs_get_output_source(0);
	uint32_t h = tr ? obs_source_get_height(tr) : 1080U;
	if (tr) {
		obs_source_release(tr);
	}
	return h ? h : 1080U;
}

static void selftest_program_tap_video_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(effect);
	obs_source_t *tr = obs_get_output_source(0);
	if (tr) {
		obs_source_video_render(tr);
		obs_source_release(tr);
	}
}

static bool g_selftest_tap_registered = false;

static void register_selftest_program_tap_once(void)
{
	if (g_selftest_tap_registered) {
		return;
	}
	struct obs_source_info info = {};
	info.id = "mfd_selftest_program_tap";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB | OBS_SOURCE_CAP_DISABLED;
	info.get_name = selftest_program_tap_get_name;
	info.create = selftest_program_tap_create;
	info.destroy = selftest_program_tap_destroy;
	info.get_width = selftest_program_tap_get_width;
	info.get_height = selftest_program_tap_get_height;
	info.video_render = selftest_program_tap_video_render;
	obs_register_source(&info);
	g_selftest_tap_registered = true;
}

struct selftest_sig_capture {
	int count;
	char slot[32];
	float value;
	char origin[32];
	char display_value[64];
};

static void on_selftest_fader_signal(void *data, calldata_t *cd)
{
	auto *cap = static_cast<selftest_sig_capture *>(data);
	if (!cap || !cd) {
		return;
	}
	++cap->count;
	const char *s = calldata_string(cd, "slot");
	const char *o = calldata_string(cd, "origin");
	const char *dv = calldata_string(cd, "display_value");
	std::snprintf(cap->slot, sizeof(cap->slot), "%s", s ? s : "");
	std::snprintf(cap->origin, sizeof(cap->origin), "%s", o ? o : "");
	std::snprintf(cap->display_value, sizeof(cap->display_value), "%s", dv ? dv : "");
	cap->value = static_cast<float>(calldata_float(cd, "value"));
}

static log_handler_t g_orig_log_handler = nullptr;
static void *g_orig_log_param = nullptr;
static std::atomic<int> g_obs_manual_started{0};
static std::atomic<int> g_obs_manual_finished{0};
static std::atomic<int> g_obs_manual_cancelled{0};

static void selftest_log_handler(int lvl, const char *msg, va_list args, void *p)
{
	if (msg) {
		char formatted[512];
		va_list copy;
		va_copy(copy, args);
		std::vsnprintf(formatted, sizeof(formatted), msg, copy);
		va_end(copy);

		if (std::strstr(formatted, "User started manual transition to scene ") != nullptr) {
			g_obs_manual_started.fetch_add(1, std::memory_order_relaxed);
		} else if (std::strstr(formatted, "Manual transition to scene ") != nullptr &&
			   std::strstr(formatted, " finished") != nullptr) {
			g_obs_manual_finished.fetch_add(1, std::memory_order_relaxed);
		} else if (std::strstr(formatted, "Manual transition cancelled") != nullptr) {
			g_obs_manual_cancelled.fetch_add(1, std::memory_order_relaxed);
		}
	}
	if (g_orig_log_handler) {
		g_orig_log_handler(lvl, msg, args, g_orig_log_param);
	} else {
		(void)p;
	}
}

static void run_live_selftest_worker(void)
{
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	obs_log(LOG_INFO, "Running live OBS 33 vendor API & integration self-test (MFD_SELF_TEST=1)...");

	base_get_log_handler(&g_orig_log_handler, &g_orig_log_param);
	base_set_log_handler(selftest_log_handler, nullptr);

	QWidget *main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
	struct mfd_engine *eng = mfd_engine_get();

	bool was_studio = false;
	obs_source_t *prev_scene = nullptr;
	obs_scene_t *test_scene = nullptr;
	obs_scene_t *test_scene_b = nullptr;
	obs_scene_t *tbar_red_scene = nullptr;
	obs_scene_t *tbar_blue_scene = nullptr;
	obs_source_t *src_a = nullptr;
	obs_source_t *src_b = nullptr;
	obs_source_t *tbar_src_red = nullptr;
	obs_source_t *tbar_src_blue = nullptr;

	char src_a_actual_name[128] = "__mfd_selftest_source_a__";
	char src_b_actual_name[128] = "__mfd_selftest_source_b__";

	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			was_studio = obs_frontend_preview_program_mode_active();
			if (was_studio) {
				obs_frontend_set_preview_program_mode(false);
				refresh_studio_mode_state_on_ui_thread();
			}

			/* Remove any leftover self-test sources/scenes from prior interrupted runs */
			const char *stale_names[] = {
				"__mfd_selftest_source_a__",     "__mfd_selftest_source_b__",
				"__mfd_selftest_source_a__ 2",   "__mfd_selftest_source_b__ 2",
				"__mfd_selftest_scene__",        "__mfd_selftest_scene__ 2",
				"__mfd_selftest_scene_b__",      "__mfd_selftest_scene_b__ 2",
				"__mfd_selftest_tbar_red__",     "__mfd_selftest_tbar_red__ 2",
				"__mfd_selftest_tbar_blue__",    "__mfd_selftest_tbar_blue__ 2",
				"__mfd_selftest_tbar_red_src__", "__mfd_selftest_tbar_blue_src__",
				"__mfd_selftest_program_tap__",  "__mfd_selftest_program_tap__ 2",
				"mfd_selftest_fx_src",           "mfd_selftest_fx_src_renamed",
			};
			for (const char *sn : stale_names) {
				obs_source_t *old = obs_get_source_by_name(sn);
				if (old) {
					obs_source_remove(old);
					obs_source_release(old);
				}
			}

			prev_scene = obs_frontend_get_current_scene();

			test_scene = obs_scene_create("__mfd_selftest_scene__");
			test_scene_b = obs_scene_create("__mfd_selftest_scene_b__");
			tbar_red_scene = obs_scene_create("__mfd_selftest_tbar_red__");
			tbar_blue_scene = obs_scene_create("__mfd_selftest_tbar_blue__");

			obs_data_t *red_settings = obs_data_create();
			obs_data_set_int(red_settings, "color", 0xFF0000FFLL);
			obs_data_set_int(red_settings, "width", 1920);
			obs_data_set_int(red_settings, "height", 1080);
			src_a = obs_source_create("color_source", "__mfd_selftest_source_a__", red_settings, nullptr);
			tbar_src_red = obs_source_create("color_source", "__mfd_selftest_tbar_red_src__", red_settings,
							 nullptr);
			obs_data_release(red_settings);

			obs_data_t *blue_settings = obs_data_create();
			obs_data_set_int(blue_settings, "color", 0xFFFF0000LL);
			obs_data_set_int(blue_settings, "width", 1920);
			obs_data_set_int(blue_settings, "height", 1080);
			src_b = obs_source_create("color_source", "__mfd_selftest_source_b__", blue_settings, nullptr);
			tbar_src_blue = obs_source_create("color_source", "__mfd_selftest_tbar_blue_src__",
							  blue_settings, nullptr);
			obs_data_release(blue_settings);

			if (src_a && obs_source_get_name(src_a)) {
				std::snprintf(src_a_actual_name, sizeof(src_a_actual_name), "%s",
					      obs_source_get_name(src_a));
			}
			if (src_b && obs_source_get_name(src_b)) {
				std::snprintf(src_b_actual_name, sizeof(src_b_actual_name), "%s",
					      obs_source_get_name(src_b));
			}

			obs_scene_add(test_scene, src_a);
			obs_scene_add(test_scene, src_b);
			if (tbar_red_scene && tbar_src_red) {
				obs_scene_add(tbar_red_scene, tbar_src_red);
			}
			if (tbar_blue_scene && tbar_src_blue) {
				obs_scene_add(tbar_blue_scene, tbar_src_blue);
			}

			obs_frontend_set_current_scene(obs_scene_get_source(test_scene));
		},
		Qt::BlockingQueuedConnection);

	/* Wait for program scene transition to settle */
	std::this_thread::sleep_for(std::chrono::milliseconds(400));

	obs_data_t *req = obs_data_create();
	obs_data_set_string(req, "name", "apc40mk2");
	obs_data_t *res = call_real_ws_vendor_request("load_profile", req);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);

	req = obs_data_create();
	obs_data_set_string(req, "slot", "fader_1");
	obs_data_set_string(req, "target_mode", "crossfade_ab");
	obs_data_set_string(req, "curve", "dip_free");
	obs_data_set_string(req, "source_a", src_a_actual_name);
	obs_data_set_string(req, "source_b", src_b_actual_name);
	res = call_real_ws_vendor_request("set_slot", req);
	bool slot_avail = res ? obs_data_get_bool(res, "available") : false;
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);

	/* Measure isolated source brightness at t=0.0 (pure Red) and t=1.0 (pure Blue) on program output */
	char program_scene_name[128] = "__mfd_selftest_scene__";
	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			obs_source_t *cur = obs_frontend_get_current_scene();
			if (cur) {
				const char *nm = obs_source_get_name(cur);
				if (nm) {
					std::snprintf(program_scene_name, sizeof(program_scene_name), "%s", nm);
				}
				obs_source_release(cur);
			}
		},
		Qt::BlockingQueuedConnection);

	auto set_fader1_and_wait = [&](double t_val) {
		obs_data_t *r = obs_data_create();
		obs_data_set_string(r, "slot", "fader_1");
		obs_data_set_double(r, "value", t_val);
		obs_data_t *rs = call_real_ws_vendor_request("set_fader_value", r);
		if (rs) {
			obs_data_release(rs);
		}
		obs_data_release(r);
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
	};

	set_fader1_and_wait(1.0);
	float r1 = 0.0f, g1 = 0.0f, b1 = 0.0f, srgb1 = 0.0f;
	bool ss1_ok = capture_source_screenshot_avg_rgb(program_scene_name, &r1, &g1, &b1, &srgb1);
	float bright_blue = r1 + g1 + b1;

	obs_source_t *flt_a = src_a ? obs_source_get_filter_by_name(src_a, MFD_INTERNAL_OPACITY_FILTER_NAME) : nullptr;
	obs_source_t *flt_b = src_b ? obs_source_get_filter_by_name(src_b, MFD_INTERNAL_OPACITY_FILTER_NAME) : nullptr;
	float read_a_end = flt_a ? mfd_layer_filter_get_opacity(flt_a) : -1.0f;
	float read_b_end = flt_b ? mfd_layer_filter_get_opacity(flt_b) : -1.0f;

	set_fader1_and_wait(0.0);
	float r0 = 0.0f, g0 = 0.0f, b0 = 0.0f, srgb0 = 0.0f;
	bool ss0_ok = capture_source_screenshot_avg_rgb(program_scene_name, &r0, &g0, &b0, &srgb0);
	float bright_red = r0 + g0 + b0;
	float min_source_brightness = std::min(bright_red, bright_blue);

	/*
	 * Check (2): Program output GetSourceScreenshot at t = 0.25, 0.50, 0.75, 0.92, 0.97
	 * driven through the live MIDI queue + takeover + smoother + rail check on fader_1 (Ch 1, 14-bit CC 7/39).
	 * Temporarily pause WinMM input so eng->midi_queue remains strictly single-producer.
	 */
	char prev_midi_for_ss[MFD_MIDI_DEV_NAME_MAX] = {0};
	bool reopen_midi_after_ss = false;
	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			if (eng->midi_dev.is_open) {
				std::snprintf(prev_midi_for_ss, sizeof(prev_midi_for_ss), "%s",
					      eng->midi_dev.opened_name);
				mfd_winmm_close(&eng->midi_dev);
				reopen_midi_after_ss = true;
			}
		},
		Qt::BlockingQueuedConnection);
	std::this_thread::sleep_for(std::chrono::milliseconds(40));

	mfd_takeover_init(&eng->fader_slots[1].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, false);
	mfd_takeover_set_two_rail_mode(&eng->fader_slots[1].takeover, true);
	eng->fader_slots[1].takeover.state = MFD_TAKEOVER_ENGAGED;
	mfd_smoother_reset(&eng->fader_slots[1].smoother, 0.0f);
	eng->fader_slots[1].last_applied_val = 0.0f;

	auto send_fader1_midi14_and_wait = [&](float t_norm) {
		int v14 = static_cast<int>(std::ceil(static_cast<double>(t_norm) * 16383.0));
		if (v14 < 0) {
			v14 = 0;
		} else if (v14 > 16383) {
			v14 = 16383;
		}
		const uint32_t msb = static_cast<uint32_t>((v14 >> 7) & 0x7F);
		const uint32_t lsb = static_cast<uint32_t>(v14 & 0x7F);
		const uint32_t msg_msb = 0xB0U | (7U << 8U) | (msb << 16U);
		const uint32_t msg_lsb = 0xB0U | (39U << 8U) | (lsb << 16U);
		mfd_midi_queue_push(&eng->midi_queue, msg_msb, 0U);
		mfd_midi_queue_push(&eng->midi_queue, msg_lsb, 0U);
		std::this_thread::sleep_for(std::chrono::milliseconds(220));
	};

	const float test_ts[5] = {0.25f, 0.50f, 0.75f, 0.92f, 0.97f};
	bool screenshot_all_pass = ss0_ok && ss1_ok;
	float read_a_mid = -1.0f;
	float read_b_mid = -1.0f;

	for (int i = 0; i < 5; ++i) {
		const float t = test_ts[i];
		send_fader1_midi14_and_wait(t);
		if (i == 1) {
			read_a_mid = flt_a ? mfd_layer_filter_get_opacity(flt_a) : -1.0f;
			read_b_mid = flt_b ? mfd_layer_filter_get_opacity(flt_b) : -1.0f;
		}
		float avg_r = 0.0f, avg_g = 0.0f, avg_b = 0.0f, srgb_bright = 0.0f;
		bool cap_ok =
			capture_source_screenshot_avg_rgb(program_scene_name, &avg_r, &avg_g, &avg_b, &srgb_bright);
		const float exp_r = 1.0f - t;
		const float exp_g = 0.0f;
		const float exp_b = t;
		const float err_r = std::fabs(avg_r - exp_r);
		const float err_g = std::fabs(avg_g - exp_g);
		const float err_b = std::fabs(avg_b - exp_b);
		const float brightness = avg_r + avg_g + avg_b;
		const bool mix_ok = cap_ok && (err_r <= 0.02f) && (err_g <= 0.02f) && (err_b <= 0.02f);
		/* 8-bit sRGB integer quantization of 224/255 is 0.0044 (1 LSB = 0.0075); require no dip in both linear and sRGB */
		const bool bright_ok = cap_ok && (brightness >= min_source_brightness - 0.008f) &&
				       (srgb_bright >= srgb0 - 1e-4f) && (srgb_bright >= srgb1 - 1e-4f);
		const bool is_parked = (eng->fader_slots[1].takeover.state == MFD_TAKEOVER_PARKED);
		const bool expected_parked = (t >= MFD_TWO_RAIL_UPPER_PARK_THRESHOLD);
		const bool parked_ok = (is_parked == expected_parked);
		const bool step_ok = mix_ok && bright_ok && parked_ok;
		if (!step_ok) {
			screenshot_all_pass = false;
		}
		obs_log(step_ok ? LOG_INFO : LOG_ERROR,
			"SCREENSHOT CHECK t=%.2f [%s]: program='%s' avg_rgb=(%.4f, %.4f, %.4f) expected=(%.4f, %.4f, %.4f) max_err=%.4f brightness=%.4f srgb_brightness=%.4f (src_red=%.4f src_blue=%.4f) mix_within_2pct=%d bright_no_dip=%d parked=%d(expected=%d)",
			t, step_ok ? "PASS" : "FAIL", program_scene_name, avg_r, avg_g, avg_b, exp_r, exp_g, exp_b,
			std::max({err_r, err_g, err_b}), brightness, srgb_bright, bright_red, bright_blue, (int)mix_ok,
			(int)bright_ok, (int)is_parked, (int)expected_parked);
	}

	/*
	 * Check (2b): Live libobs "reorder", "item_remove", and "item_add" signal verification (zero timers):
	 *   1. Move src_a (Left / Red) to OBS_ORDER_MOVE_TOP so Left is ABOVE Right (Blue) in test_scene.
	 *   2. Set fader_1 = 0.25 and capture GetSourceScreenshot -> must render (0.75 Red, 0.25 Blue) with zero dip.
	 *   3. Remove src_b from test_scene -> get_state immediately reports available=false and
	 *      "<src_b> is no longer in scene <program_scene_name>." via libobs "item_remove" signal.
	 *   4. Re-add src_b to test_scene -> get_state immediately reports available=true, reason="" via "item_add".
	 */
	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			obs_sceneitem_t *item_a = test_scene ? obs_scene_find_source(test_scene, src_a_actual_name)
							     : nullptr;
			if (item_a) {
				obs_sceneitem_set_order(item_a, OBS_ORDER_MOVE_TOP);
			}
		},
		Qt::BlockingQueuedConnection);

	set_fader1_and_wait(0.25);
	float inv_r = 0.0f, inv_g = 0.0f, inv_b = 0.0f, inv_srgb = 0.0f;
	bool inv_cap_ok = capture_source_screenshot_avg_rgb(program_scene_name, &inv_r, &inv_g, &inv_b, &inv_srgb);
	bool inv_order_ok = eng->fader_slots[1].a_is_above_b && inv_cap_ok && (std::fabs(inv_r - 0.75f) <= 0.02f) &&
			    (std::fabs(inv_g - 0.0f) <= 0.02f) && (std::fabs(inv_b - 0.25f) <= 0.02f) &&
			    ((inv_r + inv_g + inv_b) >= min_source_brightness - 0.008f);

	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			obs_sceneitem_t *item_b = test_scene ? obs_scene_find_source(test_scene, src_b_actual_name)
							     : nullptr;
			if (item_b) {
				obs_sceneitem_remove(item_b);
			}
		},
		Qt::BlockingQueuedConnection);

	bool rm_unavail_ok = false;
	char expected_rm_reason[256] = {0};
	std::snprintf(expected_rm_reason, sizeof(expected_rm_reason), "%s is no longer in scene %s.", src_b_actual_name,
		      program_scene_name);
	{
		obs_data_t *gs_req = obs_data_create();
		obs_data_t *gs_res = call_real_ws_vendor_request("get_state", gs_req);
		if (gs_res) {
			obs_data_array_t *arr = obs_data_get_array(gs_res, "slots");
			obs_data_t *s1 = arr ? obs_data_array_item(arr, 1) : nullptr;
			if (s1) {
				const bool av = obs_data_get_bool(s1, "available");
				const char *rsn = obs_data_get_string(s1, "reason");
				rm_unavail_ok = (!av) && rsn && (std::strcmp(rsn, expected_rm_reason) == 0);
				obs_data_release(s1);
			}
			if (arr) {
				obs_data_array_release(arr);
			}
			obs_data_release(gs_res);
		}
		obs_data_release(gs_req);
	}

	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			if (test_scene && src_b) {
				obs_scene_add(test_scene, src_b);
			}
		},
		Qt::BlockingQueuedConnection);

	bool readd_avail_ok = false;
	{
		obs_data_t *gs_req = obs_data_create();
		obs_data_t *gs_res = call_real_ws_vendor_request("get_state", gs_req);
		if (gs_res) {
			obs_data_array_t *arr = obs_data_get_array(gs_res, "slots");
			obs_data_t *s1 = arr ? obs_data_array_item(arr, 1) : nullptr;
			if (s1) {
				const bool av = obs_data_get_bool(s1, "available");
				const char *rsn = obs_data_get_string(s1, "reason");
				readd_avail_ok = av && rsn && (rsn[0] == '\0') && (!eng->fader_slots[1].a_is_above_b);
				obs_data_release(s1);
			}
			if (arr) {
				obs_data_array_release(arr);
			}
			obs_data_release(gs_res);
		}
		obs_data_release(gs_req);
	}

	const bool scene_signals_ok = inv_order_ok && rm_unavail_ok && readd_avail_ok;
	if (!scene_signals_ok) {
		screenshot_all_pass = false;
	}
	obs_log(scene_signals_ok ? LOG_INFO : LOG_ERROR,
		"SCENE SIGNALS & STACK INVERSION CHECK [%s]: inv_order_ok=%d (avg_rgb=%.4f,%.4f,%.4f) rm_unavail_ok=%d ('%s') readd_avail_ok=%d",
		scene_signals_ok ? "PASS" : "FAIL", (int)inv_order_ok, inv_r, inv_g, inv_b, (int)rm_unavail_ok,
		expected_rm_reason, (int)readd_avail_ok);

	if (reopen_midi_after_ss && prev_midi_for_ss[0] != '\0') {
		QMetaObject::invokeMethod(
			main_win, [&]() { mfd_engine_reconnect_midi(eng, prev_midi_for_ss); },
			Qt::BlockingQueuedConnection);
	}

	if (flt_a) {
		obs_source_release(flt_a);
	}
	if (flt_b) {
		obs_source_release(flt_b);
	}

	/* Switch to Studio Mode for T-bar & loopMIDI checks */
	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			if (!obs_frontend_preview_program_mode_active()) {
				obs_frontend_set_preview_program_mode(true);
			}
			if (test_scene_b) {
				obs_frontend_set_current_preview_scene(obs_scene_get_source(test_scene_b));
			}
			refresh_studio_mode_state_on_ui_thread();
		},
		Qt::BlockingQueuedConnection);

	req = obs_data_create();
	obs_data_set_string(req, "slot", "crossfader");
	obs_data_set_double(req, "value", 0.5);
	res = call_real_ws_vendor_request("set_fader_value", req);
	bool mid_ok = res && (obs_data_get_double(res, "value") > 0.49);
	int slider_mid = -1;
	QMetaObject::invokeMethod(
		main_win, [&]() { slider_mid = g_tbar_slider ? g_tbar_slider->value() : -1; },
		Qt::BlockingQueuedConnection);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);

	req = obs_data_create();
	obs_data_set_string(req, "slot", "crossfader");
	obs_data_set_double(req, "value", 1.0);
	obs_data_set_bool(req, "release", true);
	res = call_real_ws_vendor_request("set_fader_value", req);
	bool end_ok = res && (obs_data_get_double(res, "value") == 0.0);
	bool completed = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);

	/* Verify get_state exposes build identity, parked=true, repeated "Finish T-bar" is a one-shot no-op, and nudge_fader unparks */
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	int rel_after_first_finish = g_tbar_release_count.load(std::memory_order_relaxed);
	bool ws_parked_true = false;
	bool ws_build_ok = false;
	char ws_ver[64] = {0};
	char ws_commit[64] = {0};
	char ws_built_at[64] = {0};
	obs_data_t *gs_res = call_real_ws_vendor_request("get_state", nullptr);
	if (gs_res) {
		const char *v = obs_data_get_string(gs_res, "version");
		if (v) {
			std::snprintf(ws_ver, sizeof(ws_ver), "%s", v);
		}
		obs_data_t *bobj = obs_data_get_obj(gs_res, "build");
		if (bobj) {
			const char *cm = obs_data_get_string(bobj, "commit");
			const char *ba = obs_data_get_string(bobj, "built_at");
			if (cm) {
				std::snprintf(ws_commit, sizeof(ws_commit), "%s", cm);
			}
			if (ba) {
				std::snprintf(ws_built_at, sizeof(ws_built_at), "%s", ba);
			}
			obs_data_release(bobj);
		}
		ws_build_ok = (std::strcmp(ws_ver, PLUGIN_VERSION) == 0) &&
			      (std::strcmp(ws_commit, PLUGIN_GIT_COMMIT) == 0) &&
			      (std::strcmp(ws_built_at, PLUGIN_BUILT_AT) == 0) && (ws_commit[0] != '\0') &&
			      (ws_built_at[0] != '\0');
		obs_log(ws_build_ok ? LOG_INFO : LOG_ERROR,
			"BUILD IDENTITY CHECK [%s]: version='%s' build={ commit='%s', built_at='%s' }",
			ws_build_ok ? "PASS" : "FAIL", ws_ver, ws_commit, ws_built_at);

		obs_data_array_t *gs_slots = obs_data_get_array(gs_res, "slots");
		if (gs_slots) {
			obs_data_t *gs_s0 = obs_data_array_item(gs_slots, 0);
			if (gs_s0) {
				ws_parked_true = obs_data_get_bool(gs_s0, "parked");
				obs_data_release(gs_s0);
			}
			obs_data_array_release(gs_slots);
		}
		obs_data_release(gs_res);
	}

	req = obs_data_create();
	obs_data_set_string(req, "slot", "crossfader");
	obs_data_set_double(req, "value", 1.0);
	obs_data_set_bool(req, "release", true);
	res = call_real_ws_vendor_request("set_fader_value", req);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	bool finish_tbar_oneshot_ok = (g_tbar_release_count.load(std::memory_order_relaxed) == rel_after_first_finish);

	/* Allow the vendor API T-bar release transition to finish before nudge + loopMIDI sweeps */
	std::this_thread::sleep_for(std::chrono::milliseconds(550));

	req = obs_data_create();
	obs_data_set_string(req, "slot", "crossfader");
	obs_data_set_double(req, "delta", -0.05);
	res = call_real_ws_vendor_request("nudge_fader", req);
	bool nudge_val_ok = res && (std::fabs(obs_data_get_double(res, "value") - 0.05) < 1e-4);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);

	bool ws_unparked_false = false;
	gs_res = call_real_ws_vendor_request("get_state", nullptr);
	if (gs_res) {
		obs_data_array_t *gs_slots = obs_data_get_array(gs_res, "slots");
		if (gs_slots) {
			obs_data_t *gs_s0 = obs_data_array_item(gs_slots, 0);
			if (gs_s0) {
				ws_unparked_false = !obs_data_get_bool(gs_s0, "parked");
				obs_data_release(gs_s0);
			}
			obs_data_array_release(gs_slots);
		}
		obs_data_release(gs_res);
	}

	req = obs_data_create();
	obs_data_set_string(req, "slot", "crossfader");
	obs_data_set_double(req, "value", 1.0);
	obs_data_set_bool(req, "release", true);
	res = call_real_ws_vendor_request("set_fader_value", req);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);
	std::this_thread::sleep_for(std::chrono::milliseconds(550));

	obs_log((ws_parked_true && finish_tbar_oneshot_ok && nudge_val_ok && ws_unparked_false) ? LOG_INFO : LOG_ERROR,
		"WS RAIL CHECK [%s]: get_state_parked=%d finish_tbar_oneshot=%d nudge_after_throw_ok=%d get_state_unparked=%d",
		(ws_parked_true && finish_tbar_oneshot_ok && nudge_val_ok && ws_unparked_false) ? "PASS" : "FAIL",
		(int)ws_parked_true, (int)finish_tbar_oneshot_ok, (int)nudge_val_ok, (int)ws_unparked_false);

	/* Check (1): loopMIDI + tests/midi-send.c live CC sweep & soft takeover test */
	char loopmidi_port[128] = {0};
	struct mfd_midi_device_info devs[32];
	size_t dev_count = mfd_winmm_enumerate(devs, 32);
	for (size_t i = 0; i < dev_count; ++i) {
		if (strstr(devs[i].name, "loopMIDI") != nullptr || strstr(devs[i].name, "loopmidi") != nullptr) {
			std::snprintf(loopmidi_port, sizeof(loopmidi_port), "%s", devs[i].name);
			break;
		}
	}

	bool loopmidi_tested = false;
	bool loopmidi_pass = false;
	if (loopmidi_port[0] != '\0') {
		loopmidi_tested = true;
		char prev_midi_dev[MFD_MIDI_DEV_NAME_MAX] = {0};
		std::snprintf(prev_midi_dev, sizeof(prev_midi_dev), "%s",
			      eng->midi_dev.opened_name[0] != '\0' ? eng->midi_dev.opened_name
								   : eng->configured_device_name);
		QString midi_send_exe = qEnvironmentVariable(
			"MFD_MIDI_SEND_EXE", "C:/midi-fadester/build_x64/tests/RelWithDebInfo/midi-send.exe");
		bool connected = mfd_engine_reconnect_midi(eng, loopmidi_port);

		/* Configure crossfader on Ch 1 CC 15 -> tbar, synced at 0.50 so a sweep from 0 starts away from current value */
		req = obs_data_create();
		obs_data_set_string(req, "name", "apc40mk2");
		res = call_real_ws_vendor_request("load_profile", req);
		if (res) {
			obs_data_release(res);
		}
		obs_data_release(req);

		/* Place crossfader at 0.50 (512) and arm soft takeover waiting for physical fader to cross 0.50 */
		mfd_tbar_reset_release_latch();
		mfd_takeover_sync_external(&eng->fader_slots[0].takeover, 0.50f);
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.50f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_THROWING;
		eng->fader_slots[0].last_applied_val = 0.50f;
		g_last_pos_1024.store(512, std::memory_order_relaxed);
		const uint64_t ep_p1a = g_tbar_throw_epoch.load(std::memory_order_acquire);
		QMetaObject::invokeMethod(
			main_win, [&]() { execute_tbar_on_ui_thread(512, true, false, ep_p1a); },
			Qt::BlockingQueuedConnection);

		/* Part 1a: Sweep 0..30 (0.00..0.236, away from 0.50) -> soft takeover must stay WAITING and T-bar must stay at 512 */
		int rc_pre = QProcess::execute(midi_send_exe, QStringList() << QString::fromUtf8(loopmidi_port) << "1"
									    << "15"
									    << "60"
									    << "0"
									    << "30");
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		bool pre_waiting_ok = (rc_pre == 0) && (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_WAITING) &&
				      (eng->last_midi_decoded.raw_value == 30);
		int slider_pre = -1;
		QMetaObject::invokeMethod(
			main_win, [&]() { slider_pre = g_tbar_slider ? g_tbar_slider->value() : -1; },
			Qt::BlockingQueuedConnection);
		bool pre_slider_held = (slider_pre == 512);

		/* Part 1b: Full sweep 0..127 over 450 ms -> soft takeover engages at ~64 (0.50), T-bar follows within smoothing window, completes in 3% rail zone and parks */
		mfd_takeover_sync_external(&eng->fader_slots[0].takeover, 0.50f);
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.50f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_THROWING;
		eng->fader_slots[0].last_applied_val = 0.50f;
		g_last_pos_1024.store(512, std::memory_order_relaxed);
		QMetaObject::invokeMethod(
			main_win, [&]() { execute_tbar_on_ui_thread(512, true, false, ep_p1a); },
			Qt::BlockingQueuedConnection);

		QProcess sweep_proc;
		sweep_proc.start(midi_send_exe, QStringList() << QString::fromUtf8(loopmidi_port) << "1"
							      << "15"
							      << "450"
							      << "0"
							      << "127");
		sweep_proc.waitForStarted(1000);

		bool saw_waiting_before_pickup = false;
		bool saw_engaged_after_pickup = false;
		int mid_sweep_samples = 0;
		float max_smoothing_lag = 0.0f;

		for (int poll = 0; poll < 35; ++poll) {
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
			uint16_t cc_now = eng->last_midi_decoded.raw_value;
			enum mfd_takeover_state st_now = eng->fader_slots[0].takeover.state;
			float target_now = eng->fader_slots[0].smoother.target;
			int slider_now = -1;
			QMetaObject::invokeMethod(
				main_win, [&]() { slider_now = g_tbar_slider ? g_tbar_slider->value() : -1; },
				Qt::BlockingQueuedConnection);

			if (cc_now > 5 && cc_now < 58 && st_now == MFD_TAKEOVER_WAITING && slider_now == 512) {
				saw_waiting_before_pickup = true;
			}
			if (cc_now >= 66 && cc_now <= 110 && st_now == MFD_TAKEOVER_ENGAGED && slider_now > 512) {
				saw_engaged_after_pickup = true;
				float tbar_norm = static_cast<float>(slider_now) / 1023.0f;
				float lag = std::fabs(target_now - tbar_norm);
				if (lag > max_smoothing_lag) {
					max_smoothing_lag = lag;
				}
				++mid_sweep_samples;
			}
			if (sweep_proc.state() == QProcess::NotRunning && poll > 28) {
				break;
			}
		}
		sweep_proc.waitForFinished(2000);
		std::this_thread::sleep_for(std::chrono::milliseconds(550));

		bool sweep_completed_throw = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);
		uint16_t final_cc = eng->last_midi_decoded.raw_value;
		bool smoothing_ok = (mid_sweep_samples >= 2) && (max_smoothing_lag <= 0.12f);

		/*
		 * Case (2): loopMIDI bidirectional sweep 0 -> 127, dwell, then 127 -> 0.
		 * Assert:
		 * - exactly 1 "started" and 1 "finished" per direction,
		 * - T-bar released once per throw,
		 * - 0 slider writes between completion and the fader leaving the rail (> 8% from peak).
		 */
		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_obs_manual_cancelled.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);
		g_tbar_post_first_release_writes.store(0, std::memory_order_relaxed);
		g_tbar_writes_before_unpark.store(0, std::memory_order_relaxed);
		g_tbar_awaiting_unpark.store(false, std::memory_order_relaxed);

		int rc_c2_d1 = QProcess::execute(midi_send_exe, QStringList() << QString::fromUtf8(loopmidi_port) << "1"
									      << "15"
									      << "400"
									      << "0"
									      << "127");
		/* Dwell at rail (550 ms) */
		std::this_thread::sleep_for(std::chrono::milliseconds(550));

		int c2_d1_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c2_d1_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c2_d1_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c2_d1_post_writes = g_tbar_writes_since_release.load(std::memory_order_relaxed);
		bool c2_d1_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);
		float c2_d1_peak = eng->fader_slots[0].takeover.parked_peak;

		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);

		int rc_c2_d2 = QProcess::execute(midi_send_exe, QStringList() << QString::fromUtf8(loopmidi_port) << "1"
									      << "15"
									      << "400"
									      << "127"
									      << "0");
		std::this_thread::sleep_for(std::chrono::milliseconds(550));

		int c2_d2_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c2_d2_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c2_d2_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c2_d2_post_writes = g_tbar_writes_since_release.load(std::memory_order_relaxed);
		int c2_writes_before_unpark = g_tbar_writes_before_unpark.load(std::memory_order_relaxed);
		bool c2_d2_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);
		float c2_d2_peak = eng->fader_slots[0].takeover.parked_peak;

		bool case2_ok = (rc_c2_d1 == 0) && (rc_c2_d2 == 0) && (c2_d1_started == 1) && (c2_d1_finished == 1) &&
				(c2_d1_releases == 1) && (c2_d1_post_writes == 0) && c2_d1_parked &&
				(c2_d2_started == 1) && (c2_d2_finished == 1) && (c2_d2_releases == 1) &&
				(c2_d2_post_writes == 0) && (c2_writes_before_unpark == 0) && c2_d2_parked;

		obs_log(case2_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 2 (0->127->0) [%s]: dir1(started=%d finished=%d releases=%d parked=%d peak=%.4f post_completion_writes=%d) dir2(started=%d finished=%d releases=%d parked=%d peak=%.4f post_completion_writes=%d writes_before_leaving_rail=%d)",
			case2_ok ? "PASS" : "FAIL", c2_d1_started, c2_d1_finished, c2_d1_releases, (int)c2_d1_parked,
			c2_d1_peak, c2_d1_post_writes, c2_d2_started, c2_d2_finished, c2_d2_releases, (int)c2_d2_parked,
			c2_d2_peak, c2_d2_post_writes, c2_writes_before_unpark);

		/*
		 * Case (3): Calibrated short-travel fader [0, 125] (R-MIDI-5 + R-TBAR-SM, zero timers):
		 * - Calibrate crossfader to [0, 125] via set_slot; a fader that mechanically stops at 125 is at its 1.0 rail at 125.
		 * - Sweep 0 -> 125, dwell, then 125 -> 0: assert 1 started + 1 finished + 1 release per direction, 0 post-completion writes.
		 * - Then send CC 127 (> cal_max 125) and verify auto-widening immediately updates and persists cal_max = 127 in get_state.
		 */
		obs_data_t *cal_req = obs_data_create();
		obs_data_set_string(cal_req, "slot", "crossfader");
		obs_data_set_int(cal_req, "cal_min", 0);
		obs_data_set_int(cal_req, "cal_max", 125);
		obs_data_t *cal_res = call_real_ws_vendor_request("set_slot", cal_req);
		bool cal_set_125_ok = cal_res && (obs_data_get_int(cal_res, "cal_min") == 0) &&
				      (obs_data_get_int(cal_res, "cal_max") == 125);
		if (cal_res) {
			obs_data_release(cal_res);
		}
		obs_data_release(cal_req);

		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);
		g_tbar_post_first_release_writes.store(0, std::memory_order_relaxed);
		g_tbar_writes_before_unpark.store(0, std::memory_order_relaxed);
		g_tbar_awaiting_unpark.store(false, std::memory_order_relaxed);

		int rc_c3_d1 = QProcess::execute(midi_send_exe, QStringList() << QString::fromUtf8(loopmidi_port) << "1"
									      << "15"
									      << "400"
									      << "0"
									      << "125");
		/* Dwell at calibrated 125 rail (550 ms) */
		std::this_thread::sleep_for(std::chrono::milliseconds(550));

		int c3_d1_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c3_d1_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c3_d1_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c3_d1_post_writes = g_tbar_writes_since_release.load(std::memory_order_relaxed);
		bool c3_d1_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);
		float c3_d1_peak = eng->fader_slots[0].takeover.parked_peak;

		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);

		int rc_c3_d2 = QProcess::execute(midi_send_exe, QStringList() << QString::fromUtf8(loopmidi_port) << "1"
									      << "15"
									      << "400"
									      << "125"
									      << "0");
		std::this_thread::sleep_for(std::chrono::milliseconds(550));

		int c3_d2_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c3_d2_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c3_d2_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c3_d2_post_writes = g_tbar_writes_since_release.load(std::memory_order_relaxed);
		int c3_writes_before_unpark = g_tbar_writes_before_unpark.load(std::memory_order_relaxed);
		bool c3_d2_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);
		float c3_d2_peak = eng->fader_slots[0].takeover.parked_peak;

		/* Auto-widen check: reporting 127 beyond stored cal_max=125 widens to [0, 127] and persists */
		int rc_c3_widen = QProcess::execute(midi_send_exe, QStringList()
									   << QString::fromUtf8(loopmidi_port) << "1"
									   << "15"
									   << "200"
									   << "0"
									   << "127");
		std::this_thread::sleep_for(std::chrono::milliseconds(550));
		int c3_widened_max = -1;
		obs_data_t *c3_gs = call_real_ws_vendor_request("get_state", nullptr);
		if (c3_gs) {
			obs_data_array_t *c3_arr = obs_data_get_array(c3_gs, "slots");
			if (c3_arr) {
				obs_data_t *c3_s0 = obs_data_array_item(c3_arr, 0);
				if (c3_s0) {
					c3_widened_max = static_cast<int>(obs_data_get_int(c3_s0, "cal_max"));
					obs_data_release(c3_s0);
				}
				obs_data_array_release(c3_arr);
			}
			obs_data_release(c3_gs);
		}

		bool case3_ok = cal_set_125_ok && (rc_c3_d1 == 0) && (rc_c3_d2 == 0) && (rc_c3_widen == 0) &&
				(c3_d1_started == 1) && (c3_d1_finished == 1) && (c3_d1_releases == 1) &&
				(c3_d1_post_writes == 0) && c3_d1_parked && (std::fabs(c3_d1_peak - 1.0f) < 1e-4f) &&
				(c3_d2_started == 1) && (c3_d2_finished == 1) && (c3_d2_releases == 1) &&
				(c3_d2_post_writes == 0) && (c3_writes_before_unpark == 0) && c3_d2_parked &&
				(c3_widened_max == 127);

		obs_log(case3_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 3 (calibrated [0,125] 0->125->0 + auto-widen->127) [%s]: cal_set_125=%d dir1(started=%d finished=%d releases=%d parked=%d peak=%.4f post_writes=%d) dir2(started=%d finished=%d releases=%d parked=%d peak=%.4f post_writes=%d writes_before_unpark=%d) widened_cal_max=%d",
			case3_ok ? "PASS" : "FAIL", (int)cal_set_125_ok, c3_d1_started, c3_d1_finished, c3_d1_releases,
			(int)c3_d1_parked, c3_d1_peak, c3_d1_post_writes, c3_d2_started, c3_d2_finished, c3_d2_releases,
			(int)c3_d2_parked, c3_d2_peak, c3_d2_post_writes, c3_writes_before_unpark, c3_widened_max);

		/*
		 * Case (4): Rail jitter 127/126/127 every 100 ms for 3.0 s (30 steps) after a 0 -> 127 throw,
		 * with full TBAR DEBUG logging of every slider write and every release.
		 * Asserts: 1 started, 1 finished, 0 releases after the first, 0 slider writes after the first release,
		 * and Preview/Program ending swapped on the exact expected scenes.
		 */
		auto set_studio_scenes_and_wait = [&](obs_scene_t *prog_sc, obs_scene_t *prev_sc) {
			QMetaObject::invokeMethod(
				main_win,
				[&]() {
					if (prog_sc) {
						obs_frontend_set_current_scene(obs_scene_get_source(prog_sc));
					}
				},
				Qt::BlockingQueuedConnection);
			std::this_thread::sleep_for(std::chrono::milliseconds(650));
			QMetaObject::invokeMethod(
				main_win,
				[&]() {
					if (prev_sc) {
						obs_frontend_set_current_preview_scene(obs_scene_get_source(prev_sc));
					}
				},
				Qt::BlockingQueuedConnection);
			std::this_thread::sleep_for(std::chrono::milliseconds(60));
		};

		set_studio_scenes_and_wait(test_scene, test_scene_b);

		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_obs_manual_cancelled.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);
		g_tbar_post_first_release_writes.store(0, std::memory_order_relaxed);
		g_tbar_writes_before_unpark.store(0, std::memory_order_relaxed);
		g_tbar_awaiting_unpark.store(false, std::memory_order_relaxed);
		g_tbar_debug_log.store(true, std::memory_order_relaxed);

		obs_log(LOG_INFO, "LOOPMIDI CASE 4 (0->127 + 127/126/127 x 100ms for 3s): starting...");
		int rc_c4_throw = QProcess::execute(midi_send_exe, QStringList()
									   << QString::fromUtf8(loopmidi_port) << "1"
									   << "15"
									   << "200"
									   << "0"
									   << "127");
		int rc_c4_jitter = QProcess::execute(midi_send_exe, QStringList()
									    << "--jitter"
									    << QString::fromUtf8(loopmidi_port) << "1"
									    << "15"
									    << "100"
									    << "30"
									    << "126"
									    << "127");
		std::this_thread::sleep_for(std::chrono::milliseconds(100));

		int c4_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c4_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c4_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c4_post_releases = (c4_releases > 1) ? (c4_releases - 1) : 0;
		int c4_post_writes = std::max(g_tbar_writes_since_release.load(std::memory_order_relaxed),
					      g_tbar_post_first_release_writes.load(std::memory_order_relaxed));
		bool c4_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);

		char c4_prev_name[128] = {0};
		char c4_prog_name[128] = {0};
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				obs_source_t *ps = obs_frontend_get_current_preview_scene();
				obs_source_t *cs = obs_frontend_get_current_scene();
				if (ps && obs_source_get_name(ps)) {
					std::snprintf(c4_prev_name, sizeof(c4_prev_name), "%s",
						      obs_source_get_name(ps));
				}
				if (cs && obs_source_get_name(cs)) {
					std::snprintf(c4_prog_name, sizeof(c4_prog_name), "%s",
						      obs_source_get_name(cs));
				}
				if (ps) {
					obs_source_release(ps);
				}
				if (cs) {
					obs_source_release(cs);
				}
			},
			Qt::BlockingQueuedConnection);

		const char *exp_scene_a = (test_scene && obs_source_get_name(obs_scene_get_source(test_scene)))
						  ? obs_source_get_name(obs_scene_get_source(test_scene))
						  : "__mfd_selftest_scene__";
		const char *exp_scene_b = (test_scene_b && obs_source_get_name(obs_scene_get_source(test_scene_b)))
						  ? obs_source_get_name(obs_scene_get_source(test_scene_b))
						  : "__mfd_selftest_scene_b__";

		bool c4_scenes_ok = (std::strcmp(c4_prev_name, exp_scene_a) == 0) &&
				    (std::strcmp(c4_prog_name, exp_scene_b) == 0);
		bool case4_ok = (rc_c4_throw == 0) && (rc_c4_jitter == 0) && (c4_started == 1) && (c4_finished == 1) &&
				(c4_releases == 1) && (c4_post_releases == 0) && (c4_post_writes == 0) && c4_parked &&
				c4_scenes_ok;

		obs_log(case4_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 4 (127/126/127 x 100ms 3s) [%s]: started=%d finished=%d releases=%d post_first_releases=%d post_first_writes=%d parked=%d preview='%s'(exp='%s') program='%s'(exp='%s')",
			case4_ok ? "PASS" : "FAIL", c4_started, c4_finished, c4_releases, c4_post_releases,
			c4_post_writes, (int)c4_parked, c4_prev_name, exp_scene_a, c4_prog_name, exp_scene_b);

		/*
		 * Case (5): Rapid back-and-forth throws within OBS's ~530 ms manual-torque tail
		 * (0 -> 127, 250 ms pause, 127 -> 0, 250 ms pause, 0 -> 127 — matching video 17:41:58.815..17:42:01.948).
		 * Asserts: started == finished (never multiple finishes per start!) and Preview != Program on expected scenes.
		 */
		set_studio_scenes_and_wait(test_scene, test_scene_b);

		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);
		g_tbar_post_first_release_writes.store(0, std::memory_order_relaxed);

		obs_log(LOG_INFO, "LOOPMIDI CASE 5 (rapid throws 0->127->0->127 every 200ms): starting...");
		int rc_c5 = QProcess::execute(midi_send_exe, QStringList() << "--rapid-throws"
									   << QString::fromUtf8(loopmidi_port) << "1"
									   << "15"
									   << "150"
									   << "200");
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		g_tbar_debug_log.store(false, std::memory_order_relaxed);

		int c5_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c5_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c5_releases = g_tbar_release_count.load(std::memory_order_relaxed);

		char c5_prev_name[128] = {0};
		char c5_prog_name[128] = {0};
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				obs_source_t *ps = obs_frontend_get_current_preview_scene();
				obs_source_t *cs = obs_frontend_get_current_scene();
				if (ps && obs_source_get_name(ps)) {
					std::snprintf(c5_prev_name, sizeof(c5_prev_name), "%s",
						      obs_source_get_name(ps));
				}
				if (cs && obs_source_get_name(cs)) {
					std::snprintf(c5_prog_name, sizeof(c5_prog_name), "%s",
						      obs_source_get_name(cs));
				}
				if (ps) {
					obs_source_release(ps);
				}
				if (cs) {
					obs_source_release(cs);
				}
			},
			Qt::BlockingQueuedConnection);

		bool c5_scenes_ok = (std::strcmp(c5_prev_name, exp_scene_a) == 0) &&
				    (std::strcmp(c5_prog_name, exp_scene_b) == 0);
		bool case5_ok = (rc_c5 == 0) && (c5_started == 3) && (c5_finished == 3) && (c5_releases == 3) &&
				c5_scenes_ok;

		obs_log(case5_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 5 (rapid throws <530ms) [%s]: started=%d finished=%d releases=%d preview='%s'(exp='%s') program='%s'(exp='%s')",
			case5_ok ? "PASS" : "FAIL", c5_started, c5_finished, c5_releases, c5_prev_name, exp_scene_a,
			c5_prog_name, exp_scene_b);

		/*
		 * Case (6): Slow crossfader sweep at 2 CC per 100 ms (0 -> 127 over 6350 ms = 50 ms/CC):
		 *   6A: Asserts no release before CC 124, manual transition time monotonic to 1.0, and exactly 1 release.
		 *   6B: GetSourceScreenshot of the Program output at CC 119 showing ~93% mix, NOT 100%.
		 */
		obs_source_t *saved_transition = nullptr;
		obs_source_t *program_tap = nullptr;
		char program_tap_uuid[128] = {0};
		char program_tr_id[64] = {0};
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				obs_source_t *cur_tr = obs_frontend_get_current_transition();
				if (cur_tr) {
					const char *cid = obs_source_get_id(cur_tr);
					if (!cid || std::strcmp(cid, "fade_transition") != 0) {
						struct obs_frontend_source_list tr_list = {};
						obs_frontend_get_transitions(&tr_list);
						for (size_t ti = 0; ti < tr_list.sources.num; ++ti) {
							obs_source_t *cand = tr_list.sources.array[ti];
							const char *tid = cand ? obs_source_get_id(cand) : nullptr;
							if (tid && std::strcmp(tid, "fade_transition") == 0) {
								saved_transition = obs_source_get_ref(cur_tr);
								obs_frontend_set_current_transition(cand);
								break;
							}
						}
						obs_frontend_source_list_free(&tr_list);
					}
					obs_source_release(cur_tr);
				}
				if (tbar_red_scene) {
					obs_frontend_set_current_scene(obs_scene_get_source(tbar_red_scene));
				}
			},
			Qt::BlockingQueuedConnection);
		/* Wait for Program auto-transition to tbar_red_scene (and its swapScenesMode callback) to finish */
		std::this_thread::sleep_for(std::chrono::milliseconds(650));

		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				if (tbar_blue_scene) {
					obs_frontend_set_current_preview_scene(obs_scene_get_source(tbar_blue_scene));
				}
				program_tap = obs_source_create("mfd_selftest_program_tap",
								"__mfd_selftest_program_tap__", nullptr, nullptr);
				if (program_tap) {
					const char *uu = obs_source_get_uuid(program_tap);
					if (uu) {
						std::snprintf(program_tap_uuid, sizeof(program_tap_uuid), "%s", uu);
					}
				}
				obs_source_t *prog_tr = obs_get_output_source(0);
				if (prog_tr) {
					const char *tid = obs_source_get_id(prog_tr);
					if (tid) {
						std::snprintf(program_tr_id, sizeof(program_tr_id), "%s", tid);
					}
					obs_source_release(prog_tr);
				}
			},
			Qt::BlockingQueuedConnection);
		std::this_thread::sleep_for(std::chrono::milliseconds(100));

		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		eng->last_midi_decoded.raw_value = 0U;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_obs_manual_cancelled.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_first_release_raw_cc.store(-1, std::memory_order_relaxed);
		g_tbar_releases_before_cc124.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);
		g_tbar_post_first_release_writes.store(0, std::memory_order_relaxed);

		obs_log(LOG_INFO,
			"LOOPMIDI CASE 6 (0->100 then 1 CC/300ms 100->127 with 2000ms pause at CC 116, tr='%s' tap_uuid='%s'): starting...",
			program_tr_id, program_tap_uuid);

		/* Bring fader from 0 to 100, then run 1 CC every 300 ms from 100 to 127 with a 2 s pause at CC 116 */
		int rc_c6_pre = QProcess::execute(midi_send_exe, QStringList()
									 << QString::fromUtf8(loopmidi_port) << "1"
									 << "15"
									 << "250"
									 << "0"
									 << "100");
		std::this_thread::sleep_for(std::chrono::milliseconds(60));

		QProcess slow_proc;
		slow_proc.start(midi_send_exe, QStringList()
						       << "--slow-pause" << QString::fromUtf8(loopmidi_port) << "1"
						       << "15"
						       << "100"
						       << "127"
						       << "300"
						       << "116"
						       << "2000");
		slow_proc.waitForStarted(1500);

		bool saw_sweep_start = false;
		bool has_tr_sample = false;
		float max_tr_time = 0.0f;
		int monotonic_violations = 0;
		int polled_releases_before_cc124 = 0;
		int releases_during_cc116_pause = 0;
		bool saw_cc116 = false;
		std::chrono::steady_clock::time_point cc116_first_tp{};
		std::chrono::steady_clock::time_point cc116_last_tp{};
		float tr_at_cc100 = -1.0f;
		float tr_at_cc116 = -1.0f;
		float tr_at_cc119 = -1.0f;
		float tr_at_cc123 = -1.0f;

		bool captured_cc119 = false;
		bool cc119_cap_ok = false;
		uint16_t cc119_cc_seen = 0;
		int cc119_rel_so_far = -1;
		int cc119_slider_pos = -1;
		float cc119_r = -1.0f;
		float cc119_g = -1.0f;
		float cc119_b = -1.0f;

		while (!slow_proc.waitForFinished(10)) {
			uint16_t cc_now = eng->last_midi_decoded.raw_value;
			if (cc_now >= 100U && cc_now <= 102U) {
				saw_sweep_start = true;
			}
			int rel_now = g_tbar_release_count.load(std::memory_order_relaxed);
			if (saw_sweep_start && cc_now < 124U && rel_now > polled_releases_before_cc124) {
				polled_releases_before_cc124 = rel_now;
			}
			if (cc_now == 116U) {
				const auto now_tp = std::chrono::steady_clock::now();
				if (!saw_cc116) {
					saw_cc116 = true;
					cc116_first_tp = now_tp;
				}
				cc116_last_tp = now_tp;
				if (rel_now > releases_during_cc116_pause) {
					releases_during_cc116_pause = rel_now;
				}
			}

			if (g_obs_manual_started.load(std::memory_order_relaxed) >= 1) {
				obs_source_t *tr_s = obs_get_output_source(0);
				if (tr_s) {
					float tr_t = obs_transition_get_time(tr_s);
					obs_source_release(tr_s);
					if (has_tr_sample && (tr_t + 1e-4f < max_tr_time)) {
						++monotonic_violations;
					}
					has_tr_sample = true;
					if (tr_t > max_tr_time) {
						max_tr_time = tr_t;
					}
					if (cc_now == 100U && tr_at_cc100 < 0.0f) {
						tr_at_cc100 = tr_t;
					}
					if (cc_now == 116U) {
						tr_at_cc116 = tr_t;
					}
					if (cc_now == 123U && tr_at_cc123 < 0.0f) {
						tr_at_cc123 = tr_t;
					}
				}
			}

			if (saw_sweep_start && !captured_cc119 && cc_now >= 119U) {
				captured_cc119 = true;
				cc119_cc_seen = cc_now;
				std::this_thread::sleep_for(std::chrono::milliseconds(40));
				cc119_rel_so_far = g_tbar_release_count.load(std::memory_order_relaxed);
				obs_source_t *tr_119 = obs_get_output_source(0);
				if (tr_119) {
					tr_at_cc119 = obs_transition_get_time(tr_119);
					obs_source_release(tr_119);
				}
				QMetaObject::invokeMethod(
					main_win,
					[&]() { cc119_slider_pos = g_tbar_slider ? g_tbar_slider->value() : -1; },
					Qt::BlockingQueuedConnection);
				cc119_cap_ok = capture_source_screenshot_by_uuid_srgb(program_tap_uuid, &cc119_r,
										      &cc119_g, &cc119_b);
			}
		}

		int rc_c6 = (rc_c6_pre == 0 && slow_proc.exitStatus() == QProcess::NormalExit) ? slow_proc.exitCode()
											       : -1;
		std::this_thread::sleep_for(std::chrono::milliseconds(350));

		const long long cc116_dwell_ms =
			saw_cc116
				? std::chrono::duration_cast<std::chrono::milliseconds>(cc116_last_tp - cc116_first_tp)
					  .count()
				: 0LL;

		float final_tr_time = -1.0f;
		obs_source_t *tr_end = obs_get_output_source(0);
		if (tr_end) {
			final_tr_time = obs_transition_get_time(tr_end);
			obs_source_release(tr_end);
			if (has_tr_sample && (final_tr_time + 1e-4f < max_tr_time)) {
				++monotonic_violations;
			}
			if (final_tr_time > max_tr_time) {
				max_tr_time = final_tr_time;
			}
		}

		float end_srgb_r = -1.0f;
		float end_srgb_g = -1.0f;
		float end_srgb_b = -1.0f;
		bool end_cap_ok =
			capture_source_screenshot_by_uuid_srgb(program_tap_uuid, &end_srgb_r, &end_srgb_g, &end_srgb_b);

		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				if (program_tap) {
					obs_source_remove(program_tap);
					obs_source_release(program_tap);
					program_tap = nullptr;
				}
				if (saved_transition) {
					obs_frontend_set_current_transition(saved_transition);
					obs_source_release(saved_transition);
					saved_transition = nullptr;
				}
			},
			Qt::BlockingQueuedConnection);

		int c6_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c6_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c6_cancelled = g_obs_manual_cancelled.load(std::memory_order_relaxed);
		int c6_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int first_rel_cc = g_tbar_first_release_raw_cc.load(std::memory_order_relaxed);
		int rel_before_124 = std::max(g_tbar_releases_before_cc124.load(std::memory_order_relaxed),
					      polled_releases_before_cc124);
		bool c6_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);

		bool case6a_slow_sweep_ok =
			(rc_c6 == 0) && saw_cc116 && (cc116_dwell_ms >= 1800LL) && (releases_during_cc116_pause == 0) &&
			(rel_before_124 == 0) && (first_rel_cc == 124) && (c6_releases == 1) && (c6_started == 1) &&
			(c6_finished == 1) && (c6_cancelled == 0) && has_tr_sample && (monotonic_violations == 0) &&
			(std::fabs(final_tr_time - 1.0f) <= 1e-4f) && c6_parked;

		bool case6b_cc119_mix_ok = cc119_cap_ok && (cc119_b >= 0.89f && cc119_b <= 0.965f) &&
					   (cc119_r >= 0.035f && cc119_r <= 0.11f) && (cc119_g <= 0.02f) &&
					   end_cap_ok && (end_srgb_b >= 0.99f && end_srgb_r <= 0.01f);

		bool case6_ok = case6a_slow_sweep_ok && case6b_cc119_mix_ok;

		obs_log(case6a_slow_sweep_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 6A (1 CC/300ms 100->127 + 2s pause at CC 116) [%s]: rc=%d cc116_dwell_ms=%lld releases_at_cc116=%d releases_before_cc124=%d first_release_cc=%d total_releases=%d started=%d finished=%d cancelled=%d monotonic_violations=%d tr_time(cc100=%.4f cc116=%.4f cc119=%.4f cc123=%.4f final=%.4f) parked=%d",
			case6a_slow_sweep_ok ? "PASS" : "FAIL", rc_c6, cc116_dwell_ms, releases_during_cc116_pause,
			rel_before_124, first_rel_cc, c6_releases, c6_started, c6_finished, c6_cancelled,
			monotonic_violations, tr_at_cc100, tr_at_cc116, tr_at_cc119, tr_at_cc123, final_tr_time,
			(int)c6_parked);

		obs_log(case6b_cc119_mix_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 6B (Program GetSourceScreenshot at CC %u) [%s]: cap_ok=%d srgb_rgb=(%.4f, %.4f, %.4f) mix_pct=%.1f%% (expected ~93.7%%, NOT 100%%) tr_time_at_cc119=%.4f slider_pos=%d releases_at_cc119=%d end_srgb_rgb=(%.4f, %.4f, %.4f)",
			(unsigned)cc119_cc_seen, case6b_cc119_mix_ok ? "PASS" : "FAIL", (int)cc119_cap_ok, cc119_r,
			cc119_g, cc119_b, cc119_b * 100.0f, tr_at_cc119, cc119_slider_pos, cc119_rel_so_far, end_srgb_r,
			end_srgb_g, end_srgb_b);

		/*
		 * Case (7): Throwing -> Idle (Aborted throw at origin rail) & follow-up throw (R-TBAR-SM):
		 *   7A: loopMIDI 0 -> 60 -> 0 asserts 1 release, Program unchanged, Transition button enabled again, 0 further writes.
		 *   7B: loopMIDI 0 -> 60 -> pause -> 127 asserts 1 release at the rail only.
		 */
		set_studio_scenes_and_wait(test_scene, test_scene_b);

		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_obs_manual_cancelled.store(0, std::memory_order_relaxed);
		g_tbar_set_count.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);

		bool btn_tr_found = false;
		bool btn_tr_enabled_before = false;
		bool btn_tr_enabled_mid = true;
		bool btn_tr_enabled_after = false;
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				QPushButton *btn_tr = locate_studio_transition_button_on_ui_thread();
				btn_tr_found = (btn_tr != nullptr);
				btn_tr_enabled_before = btn_tr ? btn_tr->isEnabled() : false;
			},
			Qt::BlockingQueuedConnection);

		int rc_c7a_up = QProcess::execute(midi_send_exe, QStringList()
									 << QString::fromUtf8(loopmidi_port) << "1"
									 << "15"
									 << "250"
									 << "0"
									 << "60");
		std::this_thread::sleep_for(std::chrono::milliseconds(100));

		int c7a_mid_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		enum mfd_tbar_state c7a_mid_state = eng->fader_slots[0].tbar_state;
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				QPushButton *btn_tr = locate_studio_transition_button_on_ui_thread();
				btn_tr_enabled_mid = btn_tr ? btn_tr->isEnabled() : true;
			},
			Qt::BlockingQueuedConnection);

		int rc_c7a_down = QProcess::execute(midi_send_exe, QStringList()
									   << QString::fromUtf8(loopmidi_port) << "1"
									   << "15"
									   << "250"
									   << "60"
									   << "0");
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		int c7a_writes_at_abort = g_tbar_set_count.load(std::memory_order_relaxed);

		int rc_c7a_idle_jitter = QProcess::execute(
			midi_send_exe, QStringList() << "--jitter" << QString::fromUtf8(loopmidi_port) << "1"
						     << "15"
						     << "30"
						     << "4"
						     << "2"
						     << "0");
		std::this_thread::sleep_for(std::chrono::milliseconds(100));

		int c7a_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c7a_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c7a_cancelled = g_obs_manual_cancelled.load(std::memory_order_relaxed);
		int c7a_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c7a_further_writes = g_tbar_writes_since_release.load(std::memory_order_relaxed) +
					 (g_tbar_set_count.load(std::memory_order_relaxed) - c7a_writes_at_abort);
		enum mfd_tbar_state c7a_end_state = eng->fader_slots[0].tbar_state;
		bool c7a_pol_rev = eng->fader_slots[0].takeover.polarity_reversed;
		bool c7a_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);

		char c7a_prev_name[128] = {0};
		char c7a_prog_name[128] = {0};
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				QPushButton *btn_tr = locate_studio_transition_button_on_ui_thread();
				btn_tr_enabled_after = btn_tr ? btn_tr->isEnabled() : false;
				obs_source_t *ps = obs_frontend_get_current_preview_scene();
				obs_source_t *cs = obs_frontend_get_current_scene();
				if (ps && obs_source_get_name(ps)) {
					std::snprintf(c7a_prev_name, sizeof(c7a_prev_name), "%s",
						      obs_source_get_name(ps));
				}
				if (cs && obs_source_get_name(cs)) {
					std::snprintf(c7a_prog_name, sizeof(c7a_prog_name), "%s",
						      obs_source_get_name(cs));
				}
				if (ps) {
					obs_source_release(ps);
				}
				if (cs) {
					obs_source_release(cs);
				}
			},
			Qt::BlockingQueuedConnection);

		bool c7a_prog_unchanged = (std::strcmp(c7a_prog_name, exp_scene_a) == 0) &&
					  (std::strcmp(c7a_prev_name, exp_scene_b) == 0);
		bool c7a_btn_ok = btn_tr_found && btn_tr_enabled_before && !btn_tr_enabled_mid && btn_tr_enabled_after;
		bool case7a_ok = (rc_c7a_up == 0) && (rc_c7a_down == 0) && (rc_c7a_idle_jitter == 0) &&
				 (c7a_mid_releases == 0) && (c7a_mid_state == MFD_TBAR_THROWING) &&
				 (c7a_started == 1) && (c7a_cancelled == 1) && (c7a_finished == 0) &&
				 (c7a_releases == 1) && c7a_prog_unchanged && c7a_btn_ok &&
				 (c7a_end_state == MFD_TBAR_IDLE) && !c7a_pol_rev && !c7a_parked &&
				 (c7a_further_writes == 0);

		obs_log(case7a_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 7A (0->60->0 aborted throw) [%s]: started=%d cancelled=%d finished=%d releases=%d(mid=%d) further_writes=%d program='%s'(unchanged_exp='%s') preview='%s' transition_btn(found=%d before=%d mid=%d after=%d) end_state=%d pol_rev=%d parked=%d",
			case7a_ok ? "PASS" : "FAIL", c7a_started, c7a_cancelled, c7a_finished, c7a_releases,
			c7a_mid_releases, c7a_further_writes, c7a_prog_name, exp_scene_a, c7a_prev_name,
			(int)btn_tr_found, (int)btn_tr_enabled_before, (int)btn_tr_enabled_mid,
			(int)btn_tr_enabled_after, (int)c7a_end_state, (int)c7a_pol_rev, (int)c7a_parked);

		/* Case 7B: Immediately after abort (no slot reset), 0 -> 60 -> pause (800 ms) -> 127 */
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_obs_manual_cancelled.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_first_release_raw_cc.store(-1, std::memory_order_relaxed);
		g_tbar_releases_before_cc124.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);

		int rc_c7b_p1 = QProcess::execute(midi_send_exe, QStringList()
									 << QString::fromUtf8(loopmidi_port) << "1"
									 << "15"
									 << "250"
									 << "0"
									 << "60");
		/* Pause 800 ms at CC 60 */
		std::this_thread::sleep_for(std::chrono::milliseconds(800));
		int c7b_pause_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		enum mfd_tbar_state c7b_pause_state = eng->fader_slots[0].tbar_state;

		int rc_c7b_p2 = QProcess::execute(midi_send_exe, QStringList()
									 << QString::fromUtf8(loopmidi_port) << "1"
									 << "15"
									 << "350"
									 << "60"
									 << "127");
		std::this_thread::sleep_for(std::chrono::milliseconds(550));

		int c7b_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c7b_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c7b_cancelled = g_obs_manual_cancelled.load(std::memory_order_relaxed);
		int c7b_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		int c7b_first_rel_cc = g_tbar_first_release_raw_cc.load(std::memory_order_relaxed);
		int c7b_rel_before_124 = g_tbar_releases_before_cc124.load(std::memory_order_relaxed);
		int c7b_post_writes = g_tbar_writes_since_release.load(std::memory_order_relaxed);
		bool c7b_parked = (eng->fader_slots[0].takeover.state == MFD_TAKEOVER_PARKED);

		char c7b_prev_name[128] = {0};
		char c7b_prog_name[128] = {0};
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				obs_source_t *ps = obs_frontend_get_current_preview_scene();
				obs_source_t *cs = obs_frontend_get_current_scene();
				if (ps && obs_source_get_name(ps)) {
					std::snprintf(c7b_prev_name, sizeof(c7b_prev_name), "%s",
						      obs_source_get_name(ps));
				}
				if (cs && obs_source_get_name(cs)) {
					std::snprintf(c7b_prog_name, sizeof(c7b_prog_name), "%s",
						      obs_source_get_name(cs));
				}
				if (ps) {
					obs_source_release(ps);
				}
				if (cs) {
					obs_source_release(cs);
				}
			},
			Qt::BlockingQueuedConnection);

		bool c7b_scenes_swapped = (std::strcmp(c7b_prev_name, exp_scene_a) == 0) &&
					  (std::strcmp(c7b_prog_name, exp_scene_b) == 0);
		bool case7b_ok = (rc_c7b_p1 == 0) && (rc_c7b_p2 == 0) && (c7b_pause_releases == 0) &&
				 (c7b_pause_state == MFD_TBAR_THROWING) && (c7b_started == 1) && (c7b_finished == 1) &&
				 (c7b_cancelled == 0) && (c7b_releases == 1) && (c7b_rel_before_124 == 0) &&
				 (c7b_first_rel_cc == 124) && (c7b_post_writes == 0) && c7b_parked &&
				 c7b_scenes_swapped;

		obs_log(case7b_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 7B (0->60->pause 800ms->127) [%s]: pause_releases=%d pause_state=%d started=%d finished=%d cancelled=%d releases=%d first_release_cc=%d releases_before_124=%d post_writes=%d parked=%d program='%s'(exp='%s') preview='%s'(exp='%s')",
			case7b_ok ? "PASS" : "FAIL", c7b_pause_releases, (int)c7b_pause_state, c7b_started,
			c7b_finished, c7b_cancelled, c7b_releases, c7b_first_rel_cc, c7b_rel_before_124,
			c7b_post_writes, (int)c7b_parked, c7b_prog_name, exp_scene_b, c7b_prev_name, exp_scene_a);

		bool case7_ok = case7a_ok && case7b_ok;

		/*
		 * Case (8): 0.1.3 Bottom-Rail 6% Hysteresis Start Band (R-TBAR-SM / D-8):
		 *   8A: CC 3,4,3,4,3,4 five times (30 steps) from Idle -> zero transitions (0 starts, 0 cancels, 0 finishes, 0 writes).
		 *   8B: CC 0 -> 8 -> 3 -> one start (at CC 8 > 6%) and one cancel (at CC 3 <= 3%), Program unchanged, Transition button enabled.
		 */
		set_studio_scenes_and_wait(test_scene, test_scene_b);

		mfd_tbar_reset_release_latch();
		mfd_takeover_init(&eng->fader_slots[0].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, true);
		eng->fader_slots[0].takeover.state = MFD_TAKEOVER_ENGAGED;
		mfd_smoother_reset(&eng->fader_slots[0].smoother, 0.0f);
		eng->fader_slots[0].tbar_state = MFD_TBAR_IDLE;
		eng->fader_slots[0].tbar_from_idle_band = false;
		eng->fader_slots[0].last_applied_val = 0.0f;
		eng->fader_slots[0].tbar_midi_active = false;
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		g_obs_manual_started.store(0, std::memory_order_relaxed);
		g_obs_manual_finished.store(0, std::memory_order_relaxed);
		g_obs_manual_cancelled.store(0, std::memory_order_relaxed);
		g_tbar_set_count.store(0, std::memory_order_relaxed);
		g_tbar_release_count.store(0, std::memory_order_relaxed);
		g_tbar_writes_since_release.store(0, std::memory_order_relaxed);

		int rc_c8a = QProcess::execute(
			midi_send_exe, QStringList() << "--seq" << QString::fromUtf8(loopmidi_port) << "1"
						     << "15"
						     << "20"
						     << "3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4,3,4");
		std::this_thread::sleep_for(std::chrono::milliseconds(150));

		int c8a_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c8a_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c8a_cancelled = g_obs_manual_cancelled.load(std::memory_order_relaxed);
		int c8a_writes = g_tbar_set_count.load(std::memory_order_relaxed);
		int c8a_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		enum mfd_tbar_state c8a_state = eng->fader_slots[0].tbar_state;
		bool case8a_ok = (rc_c8a == 0) && (c8a_started == 0) && (c8a_finished == 0) && (c8a_cancelled == 0) &&
				 (c8a_writes == 0) && (c8a_releases == 0) && (c8a_state == MFD_TBAR_IDLE);

		obs_log(case8a_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 8A (CC 3,4,3,4,3,4 x5 bottom-rail hysteresis) [%s]: started=%d finished=%d cancelled=%d writes=%d releases=%d state=%d",
			case8a_ok ? "PASS" : "FAIL", c8a_started, c8a_finished, c8a_cancelled, c8a_writes, c8a_releases,
			(int)c8a_state);

		int rc_c8b = QProcess::execute(midi_send_exe, QStringList() << "--seq"
									    << QString::fromUtf8(loopmidi_port) << "1"
									    << "15"
									    << "40"
									    << "0,8,3");
		std::this_thread::sleep_for(std::chrono::milliseconds(150));

		int c8b_started = g_obs_manual_started.load(std::memory_order_relaxed);
		int c8b_finished = g_obs_manual_finished.load(std::memory_order_relaxed);
		int c8b_cancelled = g_obs_manual_cancelled.load(std::memory_order_relaxed);
		int c8b_releases = g_tbar_release_count.load(std::memory_order_relaxed);
		enum mfd_tbar_state c8b_state = eng->fader_slots[0].tbar_state;
		bool c8b_btn_after = false;
		char c8b_prev_name[128] = {0};
		char c8b_prog_name[128] = {0};
		QMetaObject::invokeMethod(
			main_win,
			[&]() {
				QPushButton *btn_tr = locate_studio_transition_button_on_ui_thread();
				c8b_btn_after = btn_tr ? btn_tr->isEnabled() : false;
				obs_source_t *ps = obs_frontend_get_current_preview_scene();
				obs_source_t *cs = obs_frontend_get_current_scene();
				if (ps && obs_source_get_name(ps)) {
					std::snprintf(c8b_prev_name, sizeof(c8b_prev_name), "%s",
						      obs_source_get_name(ps));
				}
				if (cs && obs_source_get_name(cs)) {
					std::snprintf(c8b_prog_name, sizeof(c8b_prog_name), "%s",
						      obs_source_get_name(cs));
				}
				if (ps) {
					obs_source_release(ps);
				}
				if (cs) {
					obs_source_release(cs);
				}
			},
			Qt::BlockingQueuedConnection);

		bool c8b_prog_unchanged = (std::strcmp(c8b_prog_name, exp_scene_a) == 0) &&
					  (std::strcmp(c8b_prev_name, exp_scene_b) == 0);
		bool case8b_ok = (rc_c8b == 0) && (c8b_started == 1) && (c8b_cancelled == 1) && (c8b_finished == 0) &&
				 (c8b_releases == 1) && (c8b_state == MFD_TBAR_IDLE) && c8b_btn_after &&
				 c8b_prog_unchanged;

		obs_log(case8b_ok ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI CASE 8B (CC 0->8->3 one start & one cancel) [%s]: started=%d cancelled=%d finished=%d releases=%d state=%d btn_enabled=%d program='%s'(exp='%s') preview='%s'(exp='%s')",
			case8b_ok ? "PASS" : "FAIL", c8b_started, c8b_cancelled, c8b_finished, c8b_releases,
			(int)c8b_state, (int)c8b_btn_after, c8b_prog_name, exp_scene_a, c8b_prev_name, exp_scene_b);

		bool case8_ok = case8a_ok && case8b_ok;

		loopmidi_pass = connected && pre_waiting_ok && pre_slider_held && saw_waiting_before_pickup &&
				saw_engaged_after_pickup && smoothing_ok && sweep_completed_throw &&
				(final_cc == 127) && case2_ok && case3_ok && case4_ok && case5_ok && case6_ok &&
				case7_ok && case8_ok;

		obs_log(loopmidi_pass ? LOG_INFO : LOG_ERROR,
			"LOOPMIDI SWEEP CHECK [%s]: port='%s' connected=%d pre_waiting=%d(slider=%d) saw_waiting_pre_pickup=%d saw_engaged_post_pickup=%d mid_samples=%d max_smoothing_lag=%.4f final_cc=%u throw_completed=%d case2_ok=%d case3_ok=%d case4_ok=%d case5_ok=%d case6_ok=%d case7_ok=%d case8_ok=%d",
			loopmidi_pass ? "PASS" : "FAIL", loopmidi_port, (int)connected, (int)pre_waiting_ok, slider_pre,
			(int)saw_waiting_before_pickup, (int)saw_engaged_after_pickup, mid_sweep_samples,
			max_smoothing_lag, (unsigned)final_cc, (int)sweep_completed_throw, (int)case2_ok, (int)case3_ok,
			(int)case4_ok, (int)case5_ok, (int)case6_ok, (int)case7_ok, (int)case8_ok);

		mfd_engine_reconnect_midi(eng, prev_midi_dev);
	} else {
		obs_log(LOG_INFO, "LOOPMIDI SWEEP CHECK [SKIPPED]: no WinMM input port matching 'loopMIDI' found.");
	}

	/* In-Process Bridge (proc + signal) and Visual Sidechain cross-plugin arrival */
	selftest_sig_capture sig_cap{};
	signal_handler_t *sh = obs_get_signal_handler();
	proc_handler_t *ph = obs_get_proc_handler();
	if (sh) {
		signal_handler_connect(sh, "midi_fadester_fader_changed", on_selftest_fader_signal, &sig_cap);
	}

	bool bridge_set_ok = false;
	bool bridge_get_ok = false;
	float bridge_get_val = -1.0f;
	float vs_fader2_val = -1.0f;

	if (ph) {
		struct calldata cd;
		calldata_init(&cd);
		calldata_set_string(&cd, "slot", "fader_2");
		calldata_set_float(&cd, "value", 0.65);
		if (proc_handler_call(ph, "midi_fadester_set_fader_value", &cd)) {
			bridge_set_ok = calldata_bool(&cd, "ok");
		}
		calldata_free(&cd);

		calldata_init(&cd);
		calldata_set_string(&cd, "slot", "fader_2");
		if (proc_handler_call(ph, "midi_fadester_get_slot_value", &cd)) {
			bridge_get_ok = calldata_bool(&cd, "ok");
			bridge_get_val = static_cast<float>(calldata_float(&cd, "value"));
		}
		calldata_free(&cd);
	}

	/* A rate-limited fader_changed is emitted on the next engine tick; let it arrive before disconnecting. */
	std::this_thread::sleep_for(std::chrono::milliseconds(80));

	if (sh) {
		signal_handler_disconnect(sh, "midi_fadester_fader_changed", on_selftest_fader_signal, &sig_cap);
	}
	const bool bridge_pass = bridge_set_ok && bridge_get_ok && std::fabs(bridge_get_val - 0.65f) < 0.01f &&
				 sig_cap.count >= 1 && std::strcmp(sig_cap.slot, "fader_2") == 0 &&
				 std::fabs(sig_cap.value - 0.65f) < 0.01f;

	/* Verify Visual Sidechain (commit 26d9089) receives fader_2=0.65 via in-process bridge and modulates sibling filter */
	obs_source_t *vs_test_src = obs_source_create("color_source", "__mfd_vs_bridge_src__", nullptr, nullptr);
	obs_source_t *vs_col_flt = obs_source_create("color_filter", "__mfd_vs_col__", nullptr, nullptr);
	obs_data_t *vs_mod_set = obs_data_create();
	obs_data_set_bool(vs_mod_set, "slot_1_enabled", true);
	obs_data_set_string(vs_mod_set, "slot_1_target_filter", "__mfd_vs_col__");
	obs_data_set_string(vs_mod_set, "slot_1_target_setting", "opacity");
	obs_data_set_int(vs_mod_set, "slot_1_signal", 202); /* VS_SIG_FADER_2 */
	obs_data_set_double(vs_mod_set, "slot_1_amount_pct", 100.0);
	obs_data_set_double(vs_mod_set, "slot_1_min_value", 0.0);
	obs_data_set_double(vs_mod_set, "slot_1_max_value", 1.0);
	obs_source_t *vs_mod_flt =
		obs_source_create("visual_sidechain_modulator_filter", "__mfd_vs_mod__", vs_mod_set, nullptr);
	obs_data_release(vs_mod_set);

	if (vs_test_src && vs_col_flt && vs_mod_flt) {
		obs_source_filter_add(vs_test_src, vs_col_flt);
		obs_source_filter_add(vs_test_src, vs_mod_flt);
		if (ph) {
			struct calldata cd;
			calldata_init(&cd);
			calldata_set_string(&cd, "slot", "fader_2");
			calldata_set_float(&cd, "value", 0.65);
			proc_handler_call(ph, "midi_fadester_set_fader_value", &cd);
			calldata_free(&cd);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		obs_data_t *col_s = obs_source_get_settings(vs_col_flt);
		if (col_s) {
			vs_fader2_val = static_cast<float>(obs_data_get_double(col_s, "opacity"));
			obs_data_release(col_s);
		}
	}
	if (vs_mod_flt) {
		if (vs_test_src) {
			obs_source_filter_remove(vs_test_src, vs_mod_flt);
		}
		obs_source_release(vs_mod_flt);
	}
	if (vs_col_flt) {
		if (vs_test_src) {
			obs_source_filter_remove(vs_test_src, vs_col_flt);
		}
		obs_source_release(vs_col_flt);
	}
	if (vs_test_src) {
		obs_source_remove(vs_test_src);
		obs_source_release(vs_test_src);
	}

	/*
	 * 0.4.0 Live FX Bank, get_catalog, filter_param (color_filter_v2), live filter/source signals,
	 * GetSourceScreenshot GPU pixel check, reset_fx (CLEAN / ALL FX OFF), and bypass lease restore check.
	 */
	bool fx_catalog_ok = false;
	bool fx_bind_ok = false;
	bool fx_pixel_dark_ok = false;
	bool fx_ext_update_ok = false;
	bool fx_props_enable_ok = false;
	bool fx_rename_ok = false;
	bool fx_remove_readd_ok = false;
	bool fx_reset_clean_ok = false;
	bool fx_unbind_restore_ok = false;

	{
		obs_data_t *fx_src_set = obs_data_create();
		obs_data_set_int(fx_src_set, "color", 0xFF00FF00LL); /* Pure Green */
		obs_data_set_int(fx_src_set, "width", 256);
		obs_data_set_int(fx_src_set, "height", 256);
		obs_source_t *fx_src = obs_source_create("color_source", "mfd_selftest_fx_src", fx_src_set, nullptr);
		obs_data_release(fx_src_set);

		obs_data_t *fx_flt_set = obs_data_create();
		obs_data_set_double(fx_flt_set, "brightness", 0.0);
		obs_source_t *fx_flt =
			obs_source_create("color_filter_v2", "mfd_selftest_color_fx", fx_flt_set, nullptr);
		if (!fx_flt) {
			fx_flt = obs_source_create("color_filter", "mfd_selftest_color_fx", fx_flt_set, nullptr);
		}
		obs_data_release(fx_flt_set);

		if (fx_src && fx_flt) {
			obs_source_filter_add(fx_src, fx_flt);
			std::this_thread::sleep_for(std::chrono::milliseconds(60));

			/* 1. get_catalog (host summary + source-scoped filter/property discovery) */
			bool saw_host = false;
			bool saw_brightness = false;
			obs_data_t *cat_res = call_real_ws_vendor_request("get_catalog", nullptr);
			if (cat_res) {
				obs_data_array_t *hosts = obs_data_get_array(cat_res, "filter_hosts");
				const size_t nh = hosts ? obs_data_array_count(hosts) : 0U;
				for (size_t i = 0U; i < nh; ++i) {
					obs_data_t *h = obs_data_array_item(hosts, i);
					const char *sn = h ? obs_data_get_string(h, "source") : "";
					if (sn && std::strcmp(sn, "mfd_selftest_fx_src") == 0 &&
					    obs_data_get_int(h, "filter_count") == 1) {
						saw_host = true;
					}
					if (h) {
						obs_data_release(h);
					}
				}
				if (hosts) {
					obs_data_array_release(hosts);
				}
				obs_data_release(cat_res);
			}

			obs_data_t *cat_sreq = obs_data_create();
			obs_data_set_string(cat_sreq, "source", "mfd_selftest_fx_src");
			obs_data_t *cat_sres = call_real_ws_vendor_request("get_catalog", cat_sreq);
			obs_data_release(cat_sreq);
			if (cat_sres) {
				obs_data_array_t *flts = obs_data_get_array(cat_sres, "filters");
				obs_data_t *f0 = (flts && obs_data_array_count(flts) > 0U)
							 ? obs_data_array_item(flts, 0U)
							 : nullptr;
				if (f0 && std::strcmp(obs_data_get_string(f0, "name"), "mfd_selftest_color_fx") == 0) {
					obs_data_array_t *parr = obs_data_get_array(f0, "properties");
					const size_t np = parr ? obs_data_array_count(parr) : 0U;
					for (size_t pi = 0U; pi < np; ++pi) {
						obs_data_t *p = obs_data_array_item(parr, pi);
						const char *pn = p ? obs_data_get_string(p, "name") : "";
						if (pn && std::strcmp(pn, "brightness") == 0) {
							saw_brightness = true;
						}
						if (p) {
							obs_data_release(p);
						}
					}
					if (parr) {
						obs_data_array_release(parr);
					}
				}
				if (f0) {
					obs_data_release(f0);
				}
				if (flts) {
					obs_data_array_release(flts);
				}
				obs_data_release(cat_sres);
			}
			fx_catalog_ok = saw_host && saw_brightness;

			/* 2. Baseline pure-green screenshot + bind fx_1 to brightness [0.0 .. -1.0], bypass_at_zero=true */
			const char *fx_uuid = obs_source_get_uuid(fx_src);
			float fx_r0 = 0.0f, fx_g0 = 0.0f, fx_b0 = 0.0f;
			const bool fx_ss0_ok = capture_source_screenshot_by_uuid_srgb(fx_uuid, &fx_r0, &fx_g0, &fx_b0);

			obs_data_t *ss_req = obs_data_create();
			obs_data_set_string(ss_req, "slot", "fx_1");
			obs_data_set_string(ss_req, "target_mode", "filter_param");
			obs_data_set_string(ss_req, "source_a", "mfd_selftest_fx_src");
			obs_data_set_string(ss_req, "filter_name", "mfd_selftest_color_fx");
			obs_data_set_string(ss_req, "filter_prop", "brightness");
			obs_data_set_double(ss_req, "from_val", 0.0);
			obs_data_set_double(ss_req, "to_val", -1.0);
			obs_data_set_bool(ss_req, "bypass_at_zero", true);
			obs_data_t *ss_res = call_real_ws_vendor_request("set_slot", ss_req);
			obs_data_release(ss_req);
			if (ss_res) {
				fx_bind_ok = obs_data_get_bool(ss_res, "available") &&
					     !obs_data_has_user_value(ss_res, "error");
				obs_data_release(ss_res);
			}

			/* 3. Drive fx_1 = 1.0 -> brightness = -1.0 -> verify rendered GPU pixels darken to black */
			obs_data_t *fv_req = obs_data_create();
			obs_data_set_string(fv_req, "slot", "fx_1");
			obs_data_set_double(fv_req, "value", 1.0);
			obs_data_t *fv_res = call_real_ws_vendor_request("set_fader_value", fv_req);
			if (fv_res) {
				obs_data_release(fv_res);
			}
			obs_data_release(fv_req);
			std::this_thread::sleep_for(std::chrono::milliseconds(80));

			float fx_r1 = 1.0f, fx_g1 = 1.0f, fx_b1 = 1.0f;
			const bool fx_ss1_ok = capture_source_screenshot_by_uuid_srgb(fx_uuid, &fx_r1, &fx_g1, &fx_b1);
			fx_pixel_dark_ok = fx_ss0_ok && (fx_g0 > 0.85f) && fx_ss1_ok && (fx_g1 < 0.12f) &&
					   obs_source_enabled(fx_flt);

			/* 4. External OBS "update" signal -> inverse sync + origin=="obs" + display_value */
			selftest_sig_capture fx_sig{};
			if (sh) {
				signal_handler_connect(sh, "midi_fadester_fader_changed", on_selftest_fader_signal,
						       &fx_sig);
			}
			obs_data_t *ext_upd = obs_data_create();
			obs_data_set_double(ext_upd, "brightness", -0.5);
			obs_source_update(fx_flt, ext_upd);
			obs_data_release(ext_upd);
			std::this_thread::sleep_for(std::chrono::milliseconds(80));
			if (sh) {
				signal_handler_disconnect(sh, "midi_fadester_fader_changed", on_selftest_fader_signal,
							  &fx_sig);
			}
			fx_ext_update_ok = (fx_sig.count >= 1) && (std::strcmp(fx_sig.slot, "fx_1") == 0) &&
					   (std::strcmp(fx_sig.origin, "obs") == 0) &&
					   (std::fabs(fx_sig.value - 0.50f) < 0.03f) &&
					   (fx_sig.display_value[0] != '\0');

			/* 5. Live "enable" and "update_properties" signals (non-deadlocking) */
			obs_source_set_enabled(fx_flt, false);
			obs_source_set_enabled(fx_flt, true);
			obs_source_update_properties(fx_flt);
			std::this_thread::sleep_for(std::chrono::milliseconds(40));

			auto read_fx1_slot = [&]() -> obs_data_t * {
				obs_data_t *gr = call_real_ws_vendor_request("get_state", nullptr);
				if (!gr) {
					return nullptr;
				}
				obs_data_array_t *arr = obs_data_get_array(gr, "slots");
				obs_data_t *found = nullptr;
				const size_t ns = arr ? obs_data_array_count(arr) : 0U;
				for (size_t i = 0U; i < ns; ++i) {
					obs_data_t *it = obs_data_array_item(arr, i);
					if (it && std::strcmp(obs_data_get_string(it, "id"), "fx_1") == 0) {
						found = it;
						break;
					}
					if (it) {
						obs_data_release(it);
					}
				}
				if (arr) {
					obs_data_array_release(arr);
				}
				obs_data_release(gr);
				return found;
			};

			if (obs_data_t *s_fx1 = read_fx1_slot()) {
				fx_props_enable_ok = obs_data_get_bool(s_fx1, "available");
				obs_data_release(s_fx1);
			}

			/* 6. Live filter rename + host source rename */
			obs_source_set_name(fx_flt, "mfd_selftest_color_fx_renamed");
			obs_source_set_name(fx_src, "mfd_selftest_fx_src_renamed");
			std::this_thread::sleep_for(std::chrono::milliseconds(40));
			if (obs_data_t *s_fx1 = read_fx1_slot()) {
				fx_rename_ok = obs_data_get_bool(s_fx1, "available") &&
					       (std::strcmp(obs_data_get_string(s_fx1, "source_a"),
							    "mfd_selftest_fx_src_renamed") == 0) &&
					       (std::strcmp(obs_data_get_string(s_fx1, "filter_name"),
							    "mfd_selftest_color_fx_renamed") == 0);
				obs_data_release(s_fx1);
			}

			/* 7. Live filter remove -> available=false, then re-add -> available=true */
			obs_source_filter_remove(fx_src, fx_flt);
			std::this_thread::sleep_for(std::chrono::milliseconds(40));
			bool unavail_on_rm = false;
			if (obs_data_t *s_fx1 = read_fx1_slot()) {
				unavail_on_rm = !obs_data_get_bool(s_fx1, "available") &&
						(std::strstr(obs_data_get_string(s_fx1, "reason"),
							     "mfd_selftest_color_fx_renamed") != nullptr);
				obs_data_release(s_fx1);
			}
			obs_source_filter_add(fx_src, fx_flt);
			std::this_thread::sleep_for(std::chrono::milliseconds(40));
			bool avail_on_readd = false;
			if (obs_data_t *s_fx1 = read_fx1_slot()) {
				avail_on_readd = obs_data_get_bool(s_fx1, "available");
				obs_data_release(s_fx1);
			}
			fx_remove_readd_ok = unavail_on_rm && avail_on_readd;

			/* 8. Drive fx_1 back to 1.0, then reset_fx({ ms: 0 }) -> clean green pixels + filter disabled */
			fv_req = obs_data_create();
			obs_data_set_string(fv_req, "slot", "fx_1");
			obs_data_set_double(fv_req, "value", 1.0);
			fv_res = call_real_ws_vendor_request("set_fader_value", fv_req);
			if (fv_res) {
				obs_data_release(fv_res);
			}
			obs_data_release(fv_req);
			std::this_thread::sleep_for(std::chrono::milliseconds(60));

			obs_data_t *rfx_req = obs_data_create();
			obs_data_set_int(rfx_req, "ms", 0);
			obs_data_t *rfx_res = call_real_ws_vendor_request("reset_fx", rfx_req);
			obs_data_release(rfx_req);
			bool rfx_counts_ok = false;
			if (rfx_res) {
				rfx_counts_ok = (obs_data_get_int(rfx_res, "eligible_count") >= 1) &&
						(obs_data_get_int(rfx_res, "reset_count") >= 1);
				obs_data_release(rfx_res);
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(80));
			float fx_rc = 0.0f, fx_gc = 0.0f, fx_bc = 0.0f;
			const bool fx_ssc_ok = capture_source_screenshot_by_uuid_srgb(fx_uuid, &fx_rc, &fx_gc, &fx_bc);
			fx_reset_clean_ok = rfx_counts_ok && !obs_source_enabled(fx_flt) && fx_ssc_ok &&
					    (fx_gc > 0.85f);

			/* 9. Unbind fx_1 -> bypass lease restores obs_source_enabled(fx_flt) == true */
			obs_data_t *ub_req = obs_data_create();
			obs_data_set_string(ub_req, "slot", "fx_1");
			obs_data_set_string(ub_req, "target_mode", "unassigned");
			obs_data_t *ub_res = call_real_ws_vendor_request("set_slot", ub_req);
			if (ub_res) {
				obs_data_release(ub_res);
			}
			obs_data_release(ub_req);
			fx_unbind_restore_ok = obs_source_enabled(fx_flt);
		}

		if (fx_flt) {
			if (fx_src) {
				obs_source_filter_remove(fx_src, fx_flt);
			}
			obs_source_release(fx_flt);
		}
		if (fx_src) {
			obs_source_remove(fx_src);
			obs_source_release(fx_src);
		}
	}

	const bool fx_filter_pass = fx_catalog_ok && fx_bind_ok && fx_pixel_dark_ok && fx_ext_update_ok &&
				    fx_props_enable_ok && fx_rename_ok && fx_remove_readd_ok && fx_reset_clean_ok &&
				    fx_unbind_restore_ok;
	obs_log(fx_filter_pass ? LOG_INFO : LOG_ERROR,
		"FX FILTER LIVE CHECK [%s]: catalog=%d bind=%d pixel_dark=%d ext_update=%d props_enable=%d rename=%d remove_readd=%d reset_clean=%d unbind_restore=%d",
		fx_filter_pass ? "PASS" : "FAIL", (int)fx_catalog_ok, (int)fx_bind_ok, (int)fx_pixel_dark_ok,
		(int)fx_ext_update_ok, (int)fx_props_enable_ok, (int)fx_rename_ok, (int)fx_remove_readd_ok,
		(int)fx_reset_clean_ok, (int)fx_unbind_restore_ok);

	req = obs_data_create();
	obs_data_set_string(req, "name", "apc40mk2");
	res = call_real_ws_vendor_request("load_profile", req);
	if (res) {
		obs_data_release(res);
	}
	obs_data_release(req);

	/* Clean up test scenes/sources and always leave Studio Mode OFF before closing OBS */
	bool studio_off_after = false;
	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			if (obs_frontend_preview_program_mode_active()) {
				obs_frontend_set_preview_program_mode(false);
				refresh_studio_mode_state_on_ui_thread();
			}
			if (prev_scene) {
				obs_frontend_set_current_scene(prev_scene);
				obs_source_release(prev_scene);
			}
			studio_off_after = !obs_frontend_preview_program_mode_active();
		},
		Qt::BlockingQueuedConnection);

	std::this_thread::sleep_for(std::chrono::milliseconds(600));

	QMetaObject::invokeMethod(
		main_win,
		[&]() {
			auto detach_opacity_filter = [](obs_source_t *src) {
				if (!src) {
					return;
				}
				obs_source_t *flt =
					obs_source_get_filter_by_name(src, MFD_INTERNAL_OPACITY_FILTER_NAME);
				if (flt) {
					obs_source_filter_remove(src, flt);
					obs_source_release(flt);
				}
			};
			if (src_a) {
				detach_opacity_filter(src_a);
				obs_source_remove(src_a);
				obs_source_release(src_a);
			}
			if (src_b) {
				detach_opacity_filter(src_b);
				obs_source_remove(src_b);
				obs_source_release(src_b);
			}
			if (tbar_src_red) {
				obs_source_remove(tbar_src_red);
				obs_source_release(tbar_src_red);
			}
			if (tbar_src_blue) {
				obs_source_remove(tbar_src_blue);
				obs_source_release(tbar_src_blue);
			}
			if (tbar_blue_scene) {
				obs_source_remove(obs_scene_get_source(tbar_blue_scene));
				obs_scene_release(tbar_blue_scene);
			}
			if (tbar_red_scene) {
				obs_source_remove(obs_scene_get_source(tbar_red_scene));
				obs_scene_release(tbar_red_scene);
			}
			if (test_scene_b) {
				obs_source_remove(obs_scene_get_source(test_scene_b));
				obs_scene_release(test_scene_b);
			}
			if (test_scene) {
				obs_source_remove(obs_scene_get_source(test_scene));
				obs_scene_release(test_scene);
			}
		},
		Qt::BlockingQueuedConnection);

	base_set_log_handler(g_orig_log_handler, g_orig_log_param);

	obs_log(LOG_INFO,
		"SELF-TEST RESULT: build_ok=%d slot_avail=%d filter_a=%.2f->%.2f filter_b=%.2f->%.2f screenshot_all_pass=%d loopmidi_tested=%d loopmidi_pass=%d slider_mid=%d tbar_mid_ok=%d tbar_end_ok=%d tbar_completed=%d studio_off=%d bridge_ok=%d/%.2f sig_val=%.2f(%s) bridge_pass=%d vs_received_fader_2=%.2f fx_filter_pass=%d",
		(int)ws_build_ok, (int)slot_avail, read_a_mid, read_a_end, read_b_mid, read_b_end,
		(int)screenshot_all_pass, (int)loopmidi_tested, (int)loopmidi_pass, slider_mid, (int)mid_ok,
		(int)end_ok, (int)completed, (int)studio_off_after, (int)(bridge_set_ok && bridge_get_ok),
		bridge_get_val, sig_cap.value, sig_cap.slot, (int)bridge_pass, vs_fader2_val, (int)fx_filter_pass);
}

static std::thread g_selftest_thread;
static std::atomic<bool> g_selftest_running{false};

static void run_live_selftest_entry(void)
{
	run_live_selftest_worker();
	g_selftest_running.store(false, std::memory_order_release);
}

static void run_live_selftest_if_requested(void)
{
	if (qgetenv("MFD_SELF_TEST") != "1") { /* "1" and nothing else, as in the engine and the dialog (H-02) */
		return;
	}
	if (g_selftest_running.exchange(true, std::memory_order_acq_rel)) {
		return;
	}
	if (g_selftest_thread.joinable()) {
		g_selftest_thread.join();
	}
	g_selftest_thread = std::thread(run_live_selftest_entry);
}
#endif

static void on_tbar_frontend_event(enum obs_frontend_event event, void *unused)
{
	UNUSED_PARAMETER(unused);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		refresh_studio_mode_state_on_ui_thread();
#ifdef MFD_ENABLE_SELF_TEST
		run_live_selftest_if_requested();
#endif
		break;
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
		mfd_tbar_record_end(&g_tbar_record, tbar_host());
		g_tbar_ui_throw_active = false;
		g_tbar_awaiting_transition_stop = false;
		g_pending_deferred_tbar.active = false;
		refresh_studio_mode_state_on_ui_thread();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
	case OBS_FRONTEND_EVENT_EXIT: {
		/* OBS empties its output channels with the collection: drop a parked command and end a throw here, so
		 * nothing reaches OBS's T-bar code without a transition (C-02). */
		mfd_tbar_record_end(&g_tbar_record, tbar_host());
		if (event == OBS_FRONTEND_EVENT_EXIT) {
			g_tbar_after_exit.store(true, std::memory_order_release);
			g_tbar_desk.close(); /* every T-bar request waiting is woken; new ones are refused */
		}
		const bool was_throwing = g_tbar_ui_throw_active;
		g_tbar_ui_throw_active = false;
		g_tbar_awaiting_transition_stop = false;
		g_pending_deferred_tbar.active = false;
		if (was_throwing) {
			mfd_engine_on_external_tbar_reset(mfd_engine_get());
		}
		if (event == OBS_FRONTEND_EVENT_EXIT && g_tbar_frontend_cb) {
			/* OBS takes its callbacks away right after EXIT, before modules unload (A-06) */
			g_tbar_frontend_cb = false;
			obs_frontend_remove_event_callback(on_tbar_frontend_event, nullptr);
		}
		break;
	}
	case OBS_FRONTEND_EVENT_TRANSITION_STOPPED: {
		/* OBS says a transition stopped (3.3); a late one from the transition before an app's throw leaves it */
		const size_t refs_mark = g_job_refs.mark(); /* this may run inside a job: release only its own */
		mfd_tbar_record_on_transition_stopped(&g_tbar_record, tbar_host());
		g_job_refs.release_since(refs_mark);
		if (g_tbar_ui_throw_active && !g_tbar_awaiting_transition_stop && output0_transition_is_midway()) {
			/*
			 * C-03: OBS sends this for any transition whose video side ends, and it can arrive late: the
			 * transition before this throw ended, the throw's first move ran, and only now does the event
			 * come. Output 0's transition is still running part-way, which is this throw. Ending it in the
			 * engine here would leave OBS's manual transition stuck half-way with nothing to release it.
			 */
			obs_log(LOG_INFO, "T-bar: a transition-stopped event from an earlier transition was ignored");
			break;
		}
		const bool external_reset = g_tbar_ui_throw_active && !g_tbar_awaiting_transition_stop;
		g_tbar_ui_throw_active = false;
		g_tbar_awaiting_transition_stop = false;
		refresh_studio_mode_state_on_ui_thread();
		if (external_reset) {
			mfd_engine_on_external_tbar_reset(mfd_engine_get());
		}
		if (g_pending_deferred_tbar.active) {
			if (!g_main_win) {
				g_main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
			}
			QWidget *main_win = g_main_win.data();
			if (main_win) {
				/*
				 * Queue on the Qt event loop (zero timers) so OBSBasic::TransitionStopped()
				 * finishes clearing swapScene = nullptr (OBSBasic_Transitions.cpp:271)
				 * before the next throw starts.
				 */
				QMetaObject::invokeMethod(
					main_win, []() { flush_deferred_tbar_on_ui_thread(); }, Qt::QueuedConnection);
			}
		}
		break;
	}
	default:
		break;
	}
}

bool mfd_tbar_is_studio_mode_active(void)
{
	QCoreApplication *app = QCoreApplication::instance();
	if (app && !g_tbar_after_exit.load(std::memory_order_acquire) && QThread::currentThread() == app->thread()) {
		bool active = obs_frontend_preview_program_mode_active();
		g_studio_mode_active.store(active, std::memory_order_relaxed);
		if (active && g_tbar_slider.isNull()) {
			refresh_studio_mode_state_on_ui_thread();
		}
	}
	return g_studio_mode_active.load(std::memory_order_relaxed);
}

/*
 * The MIDI path is refused before it reaches OBS's thread while no slider is recognised (g_slider_tbar_found false:
 * missing, or ambiguous, also when a T-bar request's walk found that), and only OBS's thread looks for one again. So
 * the refusal asks it to: at most one request queued, and at most one every MFD_TBAR_RERESOLVE_GAP_NS (the engine
 * refuses up to once per video frame); a request whose event never ran (dropped) stops blocking the next one after
 * MFD_TBAR_RERESOLVE_EXPIRY_NS. On OBS's thread: the look (once the duplicate is gone, or the slider is back, the next
 * MIDI command finds it); and when there is still no slider while the refused throw is under way there, it is left to
 * the operator, as when the slider is missing at a write (its throw state would otherwise keep the T-bar requests
 * and the scene buttons busy). The event goes to the application object, which is not destroyed before the process
 * ends (no widget pointer is read here, off OBS's thread); it does nothing once the T-bar's receiver is gone.
 */
#define MFD_TBAR_RERESOLVE_GAP_NS 250000000ULL
#define MFD_TBAR_RERESOLVE_EXPIRY_NS 2000000000ULL
/* when the last look was asked for and whether it is still queued, in one word (mfd_tbar_midi_reresolve_pack) */
static std::atomic<uint64_t> g_reresolve_state{0ULL};

static void request_slider_reresolve(uint64_t refused_epoch)
{
	if (g_tbar_after_exit.load(std::memory_order_acquire)) {
		return; /* OBS is closing */
	}
	QCoreApplication *app = QCoreApplication::instance();
	if (!app) {
		return;
	}
	/* Two callers on two threads (the engine's driver, on its tick; the re-look, on OBS's thread): the due check and
	 * the claim are one compare-exchange of the whole word the check saw (time and queued together), so exactly one
	 * of them posts, also when a queued look has expired. */
	const uint64_t now = os_gettime_ns();
	uint64_t seen = g_reresolve_state.load(std::memory_order_acquire);
	if (!mfd_tbar_midi_reresolve_due(now, mfd_tbar_midi_reresolve_last(seen), mfd_tbar_midi_reresolve_queued(seen),
					 MFD_TBAR_RERESOLVE_GAP_NS, MFD_TBAR_RERESOLVE_EXPIRY_NS) ||
	    !g_reresolve_state.compare_exchange_strong(seen, mfd_tbar_midi_reresolve_pack(now, true),
						       std::memory_order_acq_rel)) {
		return;
	}
	const bool posted = QMetaObject::invokeMethod(
		app,
		[refused_epoch]() {
			g_reresolve_state.fetch_and(~1ULL, std::memory_order_acq_rel); /* no longer queued */
			if (!g_tbar_receiver) {
				return; /* shut down */
			}
			if (g_tbar_after_exit.load(std::memory_order_acquire)) {
				return; /* OBS is closing */
			}
			refresh_studio_mode_state_on_ui_thread();
			if (mfd_tbar_midi_refusal_hands_off(g_tbar_ui_throw_active,
							    !g_tbar_slider.isNull() &&
								    mfd_tbar_slider_drivable(g_tbar_slider.data()),
							    g_tbar_ui_throw_epoch, refused_epoch)) {
				midi_throw_left_to_operator_on_ui_thread(refused_epoch);
			}
		},
		Qt::QueuedConnection);
	if (!posted) {
		g_reresolve_state.fetch_and(~1ULL, std::memory_order_acq_rel);
	}
}

/*
 * agy round 9: when the driver refuses a command for lack of a slider, the engine gives the throw up at once (its next
 * state is IDLE), so OBS's thread must let it go as well, whether or not the slider is back by then, and without
 * waiting for the look's rate limit: otherwise g_tbar_ui_throw_active (or a parked command) stays and keeps the T-bar
 * requests busy. Once per throw epoch (atomic, any thread); the hand-off itself runs on OBS's thread, only for that
 * epoch, and only when that throw is still under way or parked there.
 */
static std::atomic<uint64_t> g_refused_hand_off_epoch{0ULL};

static void post_refusal_hand_off(uint64_t epoch)
{
	if (g_tbar_after_exit.load(std::memory_order_acquire)) {
		return; /* OBS is closing */
	}
	QCoreApplication *app = QCoreApplication::instance();
	if (!app || g_refused_hand_off_epoch.exchange(epoch, std::memory_order_acq_rel) == epoch) {
		return;
	}
	const bool posted = QMetaObject::invokeMethod(
		app,
		[epoch]() {
			if (!g_tbar_receiver) {
				return; /* shut down */
			}
			if (g_tbar_after_exit.load(std::memory_order_acquire)) {
				return; /* OBS is closing */
			}
			if (mfd_tbar_midi_refused_throw_left(g_tbar_ui_throw_active,
							     g_pending_deferred_tbar.active &&
								     g_pending_deferred_tbar.epoch == epoch,
							     g_tbar_ui_throw_epoch, epoch)) {
				midi_throw_left_to_operator_on_ui_thread(epoch);
			}
		},
		Qt::QueuedConnection);
	if (!posted) {
		/* not posted: a later refusal of the same throw may try again */
		uint64_t expected = epoch;
		g_refused_hand_off_epoch.compare_exchange_strong(expected, 0ULL, std::memory_order_acq_rel);
	}
}

/*
 * Sonnet round 9: once the engine has recorded a T-bar error the strip is unavailable and the driver is not called
 * again, so a refusal no longer asks for a look. While Studio Mode is on and no slider is recognised, the engine's
 * tick (through mfd_tbar_deferred) keeps asking OBS's thread to look again, at most once per
 * MFD_TBAR_RERESOLVE_GAP_NS; it stops when the slider is found, Studio Mode goes off, or the T-bar is shut down (the
 * engine drops the hook). Any thread: atomics and the clock only (core/tbar-midi.h decides).
 */
static bool slider_relook_wanted(void)
{
	return mfd_tbar_midi_relook_wanted(g_studio_mode_active.load(std::memory_order_relaxed),
					   g_slider_tbar_found.load(std::memory_order_relaxed), os_gettime_ns(),
					   g_reresolve_state.load(std::memory_order_acquire), MFD_TBAR_RERESOLVE_GAP_NS,
					   MFD_TBAR_RERESOLVE_EXPIRY_NS);
}

bool mfd_tbar_driver_apply(enum mfd_tbar_state state, float t_norm, bool force_complete, bool force_abort,
			   bool in_target_rail_zone, bool in_origin_rail_zone, bool in_start_deadband,
			   enum mfd_tbar_state *out_next_state, bool *out_completed_throw, bool *out_aborted_throw,
			   char *out_err, size_t err_size)
{
	if (out_next_state) {
		*out_next_state = state;
	}
	if (out_completed_throw) {
		*out_completed_throw = false;
	}
	if (out_aborted_throw) {
		*out_aborted_throw = false;
	}
	if (out_err && err_size > 0U) {
		out_err[0] = '\0';
	}

	bool studio_active = mfd_tbar_is_studio_mode_active();
	bool slider_found = g_slider_tbar_found.load(std::memory_order_relaxed);
	bool latched = g_tbar_release_latched.load(std::memory_order_acquire);
	uint64_t epoch = g_tbar_throw_epoch.load(std::memory_order_acquire);
	int last_pos = g_last_pos_1024.load(std::memory_order_relaxed);

	struct mfd_tbar_release_input in;
	std::memset(&in, 0, sizeof(in));
	in.studio_mode_active = studio_active;
	in.slider_tbar_found = slider_found;
	in.state = state;
	in.release_latched = latched;
	in.force_complete = force_complete;
	in.force_abort = force_abort;
	in.in_target_rail_zone = in_target_rail_zone;
	in.in_origin_rail_zone = in_origin_rail_zone;
	in.in_start_deadband = in_start_deadband;
	in.t_norm = t_norm;
	in.last_pos_1024 = last_pos;

	struct mfd_tbar_action act;
	mfd_tbar_compute_action_full(&in, &act);
	if (out_next_state) {
		*out_next_state = act.next_state;
	}

	if (act.report_missing_slider_error) {
		/* the flag is only set on OBS's thread: ask it to look again (an ambiguous or missing slider may be gone) */
		request_slider_reresolve(epoch);
		/* the engine has given this throw up (its next state is IDLE): OBS's thread lets it go too */
		post_refusal_hand_off(epoch);
		if (!g_logged_missing_error.exchange(true, std::memory_order_relaxed)) {
			obs_log(LOG_ERROR,
				"CRITICAL: Studio Mode is active, but Qt QSlider 'slider-tbar' was not found in OBS main window! T-bar sync disabled.");
		}
		if (out_err && err_size > 0U) {
			std::snprintf(
				out_err, err_size,
				"CRITICAL: Studio Mode 'slider-tbar' widget not found in this OBS version. T-bar sync disabled.");
		}
		return false;
	}

	if (!act.allow_frontend_calls) {
		return true;
	}

	if (act.call_release_tbar) {
		if (g_tbar_release_latched.exchange(true, std::memory_order_acq_rel)) {
			/* Per-transition release latch already tripped; block both slider write and release. */
			return true;
		}
#ifdef MFD_ENABLE_SELF_TEST
		if (act.completed_throw) {
			struct mfd_engine *eng_rel = mfd_engine_get();
			if (eng_rel && eng_rel->has_last_midi) {
				int raw_cc = static_cast<int>(eng_rel->last_midi_decoded.raw_value);
				int expected_unset = -1;
				g_tbar_first_release_raw_cc.compare_exchange_strong(expected_unset, raw_cc,
										    std::memory_order_relaxed);
				bool pol_rev = eng_rel->fader_slots[0].takeover.polarity_reversed;
				float x_cal = eng_rel->fader_slots[0].last_raw_norm;
				if (!mfd_tbar_is_in_target_rail_zone(x_cal, pol_rev)) {
					g_tbar_releases_before_cc124.fetch_add(1, std::memory_order_relaxed);
				}
			}
		}
#endif
		g_last_pos_1024.store(0, std::memory_order_relaxed);
		if (out_completed_throw) {
			*out_completed_throw = act.completed_throw;
		}
		if (out_aborted_throw) {
			*out_aborted_throw = act.aborted_throw;
		}
	} else {
		if (g_tbar_release_latched.load(std::memory_order_acquire)) {
			return true;
		}
		g_last_pos_1024.store(act.target_pos_1024, std::memory_order_relaxed);
	}

	if (!act.call_set_tbar && !act.call_release_tbar) {
		return true;
	}

#ifdef MFD_ENABLE_SELF_TEST
	if (g_tbar_awaiting_unpark.load(std::memory_order_relaxed)) {
		struct mfd_engine *eng_now = mfd_engine_get();
		if (eng_now) {
			const struct mfd_takeover &tk = eng_now->fader_slots[0].takeover;
			const float retreat = std::fabs(tk.parked_peak - eng_now->fader_slots[0].last_raw_norm);
			if (tk.state == MFD_TAKEOVER_PARKED || retreat <= MFD_PARKED_UNPARK_HYSTERESIS) {
				g_tbar_writes_before_unpark.fetch_add(1, std::memory_order_relaxed);
			} else {
				g_tbar_awaiting_unpark.store(false, std::memory_order_relaxed);
			}
		}
	}
	if (act.completed_throw) {
		g_tbar_awaiting_unpark.store(true, std::memory_order_relaxed);
	}
#endif

	QCoreApplication *app = QCoreApplication::instance();
	if (!app || g_tbar_after_exit.load(std::memory_order_acquire)) {
		return true;
	}

	const int pos = act.target_pos_1024;
	const bool do_set = act.call_set_tbar;
	const bool do_rel = act.call_release_tbar;

	if (QThread::currentThread() == app->thread()) {
		execute_tbar_on_ui_thread(pos, do_set, do_rel, epoch);
	} else {
		QMetaObject::invokeMethod(
			app,
			[pos, do_set, do_rel, epoch]() {
				if (!g_tbar_receiver || g_tbar_after_exit.load(std::memory_order_acquire)) {
					return; /* shut down, or OBS is closing */
				}
				execute_tbar_on_ui_thread(pos, do_set, do_rel, epoch);
			},
			Qt::QueuedConnection);
	}

	return true;
}

void mfd_tbar_init(void)
{
	g_main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
	g_studio_mode_active.store(false, std::memory_order_relaxed);
	g_tbar_after_exit.store(false, std::memory_order_release);
	g_slider_tbar_found.store(false, std::memory_order_relaxed);
	g_logged_missing_error.store(false, std::memory_order_relaxed);
	g_logged_disabled_warning.store(false, std::memory_order_relaxed);
	g_last_pos_1024.store(0, std::memory_order_relaxed);
	g_tbar_release_latched.store(false, std::memory_order_relaxed);
	g_tbar_throw_epoch.store(1ULL, std::memory_order_relaxed);
	g_tbar_ui_last_released_epoch = 0ULL;
	g_tbar_ui_throw_active = false;
	g_tbar_awaiting_transition_stop = false;
	g_pending_deferred_tbar.active = false;
	g_reresolve_state.store(0ULL, std::memory_order_relaxed);
	g_refused_hand_off_epoch.store(0ULL, std::memory_order_relaxed);
	QObject::disconnect(g_record_value_conn);
	QObject::disconnect(g_record_release_conn);
	g_record_slider.clear(); /* connected again by the next lookup, now that the receiver exists */
	g_slider_gen_of.clear();
	g_slider_gen_held = false;

#ifdef MFD_ENABLE_SELF_TEST
	register_selftest_program_tap_once();
#endif
	mfd_engine_set_tbar_driver(mfd_tbar_driver_apply);
	mfd_engine_set_tbar_unlatch_fn(mfd_tbar_reset_release_latch);
	mfd_engine_set_tbar_deferred_fn(mfd_tbar_deferred);
	obs_frontend_add_event_callback(on_tbar_frontend_event, nullptr);
	g_tbar_frontend_cb = true;

	/* The T-bar requests: the plugin's own receiver for the jobs, the door opened, the functions handed to the
	 * vendor file (which registers the requests only when the module pin holds) */
	mfd_tbar_record_init(&g_tbar_record);
	g_watch_started.store(false, std::memory_order_release);
	g_watch_stopped.store(false, std::memory_order_release);
	if (!g_tbar_receiver) {
		g_tbar_receiver = new QObject();
	}
	QObject *receiver = g_tbar_receiver;
	g_tbar_desk.open([receiver](std::function<void()> job) -> bool {
		return QMetaObject::invokeMethod(receiver, std::move(job), Qt::QueuedConnection);
	});
	mfd_vendor_set_tbar_ops(&g_tbar_ops);
}

void mfd_tbar_shutdown(void)
{
#ifdef MFD_ENABLE_SELF_TEST
	while (g_selftest_running.load(std::memory_order_acquire)) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	if (g_selftest_thread.joinable()) {
		g_selftest_thread.join();
	}
#endif
	if (g_tbar_frontend_cb) { /* already gone when OBS sent EXIT */
		g_tbar_frontend_cb = false;
		obs_frontend_remove_event_callback(on_tbar_frontend_event, nullptr);
	}
	mfd_engine_set_tbar_deferred_fn(nullptr);
	g_deferred_retry_wanted.store(false, std::memory_order_release);
	g_deferred_tbar_since_ns = 0ULL;
	mfd_engine_set_tbar_unlatch_fn(nullptr);
	mfd_engine_set_tbar_driver(nullptr);
	g_pending_deferred_tbar.active = false;

	/* the door is closed first (nothing is posted after this), then the receiver goes: a job still queued for it is
	 * dropped by Qt, and dropping it frees it without a libobs call */
	g_tbar_desk.close();
	mfd_vendor_set_tbar_ops(nullptr);
	mfd_tbar_record_end(&g_tbar_record, tbar_host());
	host_unwatch(nullptr);
	host_first_watch_end(nullptr);
	g_job_refs.release_since(0);
	mfd_tbar_record_free(&g_tbar_record);
	QObject::disconnect(g_record_value_conn);
	QObject::disconnect(g_record_release_conn);
	g_record_slider.clear();
	g_job_slider.clear();
	g_slider_gen_of.clear();
	g_slider_gen_held = false;
	g_reresolve_state.store(0ULL, std::memory_order_relaxed);
	delete g_tbar_receiver;
	g_tbar_receiver = nullptr;

	g_tbar_slider.clear();
	g_main_win.clear();
}
