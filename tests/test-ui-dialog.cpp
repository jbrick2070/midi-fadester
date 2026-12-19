/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ui/mfd-desk-dock.hpp"
#include "ui/mfd-controller-svg.hpp"
#include "ui/mfd-settings-dialog.hpp"
#include "ui/mfd-svg-canvas.hpp"
#include "obs/mfd-engine.h"
#include "obs/mfd-blackout.h"
#include "obs/mfd-vendor-api.h"
#include "obs/mfd-help-open.h"
#include "obs/mfd-hotkeys.h"
#include "obs/mfd-module-pin.h"
#include "obs/mfd-update-check.h"
#include "obs/mfd-updater.h"
#include "core/desk-hotkeys.h"
#include "core/help-url.h"
#include "core/mixer-math.h"
#include "core/tbar-logic.h"
#include "core/mfd-text.h"
#include "core/ui-sentences.h"
#include "ui/mfd-text-qt.hpp"
#include <plugin-support.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/text-lookup.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("midi-fadester", "en-US")

/* en-US.ini through OBS's own text lookup, as the plugin loads it, so English assertions pass through the real keys */
static const char *test_locale_text(const char *key)
{
	const char *text = NULL;
	return (obs_module_get_string(key, &text) && text) ? text : NULL;
}

/* one language file at a time, for the per-language width checks */
static lookup_t *g_lang_lookup = nullptr;
static const char *lang_locale_text(const char *key)
{
	const char *text = NULL;
	return (g_lang_lookup && text_lookup_getstr(g_lang_lookup, key, &text) && text) ? text : NULL;
}

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QStackedWidget>
#include <QString>
#include <QTabWidget>
#include <QTableWidget>
#include <QAbstractButton>
#include <QGroupBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QRegularExpression>
#include <QWidget>
#include <QKeyEvent>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>

#define REQUIRE(cond)                                                                        \
	do {                                                                                 \
		if (!(cond)) {                                                               \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			std::exit(1);                                                        \
		}                                                                            \
	} while (0)

/* Stands in for the browser: QDesktopServices::setUrlHandler sends every https link the plugin opens here, so the
 * test sees the URL and no browser starts. */
class UrlCatcher : public QObject {
	Q_OBJECT
public:
	QStringList urls;
public Q_SLOTS:
	void open(const QUrl &url) { urls << url.toString(); }
};

namespace {

static int g_mock_tbar_set_writes = 0;
static int g_mock_tbar_completions = 0;
static int g_mock_tbar_aborts = 0;
static int g_mock_tbar_last_pos = 0;
static bool g_mock_tbar_latched = false;

static void mock_tbar_unlatch()
{
	g_mock_tbar_latched = false;
	g_mock_tbar_last_pos = 0;
}

static bool mock_tbar_driver(enum mfd_tbar_state state, float t_norm, bool force_complete, bool force_abort,
			     bool in_target_rail_zone, bool in_origin_rail_zone, bool in_start_deadband,
			     enum mfd_tbar_state *out_next_state, bool *out_completed_throw, bool *out_aborted_throw,
			     char *out_err, size_t err_size)
{
	if (out_err && err_size > 0U) {
		out_err[0] = '\0';
	}
	struct mfd_tbar_release_input in {};
	in.studio_mode_active = true;
	in.slider_tbar_found = true;
	in.state = state;
	in.release_latched = g_mock_tbar_latched;
	in.t_norm = t_norm;
	in.force_complete = force_complete;
	in.force_abort = force_abort;
	in.in_target_rail_zone = in_target_rail_zone;
	in.in_origin_rail_zone = in_origin_rail_zone;
	in.in_start_deadband = in_start_deadband;
	in.last_pos_1024 = g_mock_tbar_last_pos;

	struct mfd_tbar_action act {};
	mfd_tbar_compute_action_full(&in, &act);
	if (out_next_state) {
		*out_next_state = act.next_state;
	}
	if (act.call_set_tbar) {
		++g_mock_tbar_set_writes;
	}
	if (act.call_release_tbar) {
		g_mock_tbar_latched = true;
		g_mock_tbar_last_pos = 0;
		if (act.completed_throw) {
			++g_mock_tbar_completions;
		}
		if (act.aborted_throw) {
			++g_mock_tbar_aborts;
		}
		if (out_completed_throw) {
			*out_completed_throw = act.completed_throw;
		}
		if (out_aborted_throw) {
			*out_aborted_throw = act.aborted_throw;
		}
	} else {
		if (!g_mock_tbar_latched) {
			g_mock_tbar_last_pos = act.target_pos_1024;
		}
		if (out_completed_throw) {
			*out_completed_throw = false;
		}
		if (out_aborted_throw) {
			*out_aborted_throw = false;
		}
	}
	return true;
}

static void push_midi_cc(struct mfd_engine *eng, uint8_t ch, uint8_t cc, uint8_t val)
{
	const uint32_t raw_msg = static_cast<uint32_t>(0xB0U | (ch & 0x0FU)) |
				 (static_cast<uint32_t>(cc & 0x7FU) << 8) | (static_cast<uint32_t>(val & 0x7FU) << 16);
	mfd_midi_queue_push(&eng->midi_queue, raw_msg, 0U);
}

/* what the dock asked OBS to do with a scene (the engine hands each command to this instead of OBS) */
static struct mfd_vj_command g_dock_cmds[8];
static int g_dock_cmd_count = 0;
static void dock_fake_run_command(const struct mfd_vj_command *cmd, void *user_data)
{
	(void)user_data;
	if (g_dock_cmd_count < 8) {
		g_dock_cmds[g_dock_cmd_count++] = *cmd;
	}
}

/* Answers the next confirmation box (the settings dialog's and the Set up sheet's "mfdConfirmBox"): its named button, or
 * Cancel. Queued, so it runs inside the box's own event loop; what the box said is handed back for the test to read. */
static QString g_confirm_text;
static QString g_confirm_title;
static int g_confirm_seen = 0;
static void answer_next_confirm(bool yes, int tries_left = 200)
{
	QMetaObject::invokeMethod(
		qApp,
		[yes, tries_left]() {
			QMessageBox *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
			if (!box || box->objectName() != QStringLiteral("mfdConfirmBox")) {
				box = nullptr;
				for (QWidget *w : QApplication::topLevelWidgets()) {
					if (w->objectName() == QStringLiteral("mfdConfirmBox") && w->isVisible()) {
						box = qobject_cast<QMessageBox *>(w);
					}
				}
			}
			if (!box && tries_left > 0) {
				/* macOS opens the box as a sheet that becomes visible a little after its event loop starts: look
				 * again shortly instead of failing on the first pass */
				QTimer::singleShot(10, qApp,
						   [yes, tries_left]() { answer_next_confirm(yes, tries_left - 1); });
				return;
			}
			REQUIRE(box != nullptr);
			++g_confirm_seen;
			g_confirm_text = box->text();
		/* QMessageBox ignores a window title on macOS (Apple's rule for alerts), so the test reads the title the
			 * box was given there and the one it shows elsewhere */
#ifdef __APPLE__
			g_confirm_title = box->property("mfdTitle").toString();
#else
			g_confirm_title = box->windowTitle();
#endif
			auto *btn = box->findChild<QPushButton *>(yes ? QStringLiteral("mfdConfirmYes")
								      : QStringLiteral("mfdConfirmCancel"));
			REQUIRE(btn != nullptr);
			REQUIRE(box->defaultButton() == box->findChild<QPushButton *>(QStringLiteral(
								"mfdConfirmCancel"))); /* Enter keeps the work */
			btn->click();
		},
		Qt::QueuedConnection);
}

/* The "no browser opened" box (settings window, Fadester Desk guide), or nullptr while none is on screen. */
static QMessageBox *find_help_box()
{
	for (QWidget *w : QApplication::topLevelWidgets()) {
		if (w->objectName() == QStringLiteral("mfdHelpNoBrowserBox") && w->isVisible()) {
			return qobject_cast<QMessageBox *>(w);
		}
	}
	return nullptr;
}

/* The title a "no browser" box was given: QMessageBox ignores a window title on macOS (Apple's rule for alerts), so
 * there the test reads the title the box was given (mfdTitle, as mfdConfirm) and elsewhere the one it shows. */
static QString help_box_title(QMessageBox *box)
{
#ifdef __APPLE__
	return box->property("mfdTitle").toString();
#else
	return box->windowTitle();
#endif
}

/* Fadester Help's language folder for each of Midi Fadester's locale files, written out here rather than worked out by
 * the code under test (mfd_help_lang): "" for a file not listed. */
static QString help_folder_for(const QByteArray &locale_name)
{
	static const char *const k_help_folder[][2] = {
		{"en-US", "en"}, {"de-DE", "de"},    {"es-ES", "es"},    {"fr-FR", "fr"},    {"it-IT", "it"},
		{"ja-JP", "ja"}, {"ko-KR", "ko"},    {"nl-NL", "nl"},    {"pt-BR", "pt-BR"}, {"ru-RU", "ru"},
		{"tr-TR", "tr"}, {"zh-CN", "zh-CN"}, {"zh-TW", "zh-TW"},
	};
	for (const auto &row : k_help_folder) {
		if (locale_name == row[0]) {
			return QString::fromUtf8(row[1]);
		}
	}
	return QString();
}

/* Runs fn on the next "no browser" box once it is on screen (retried as answer_next_confirm, for macOS's late sheet);
 * fails when none shows. */
static void on_next_help_box(std::function<void(QMessageBox *)> fn, int tries_left = 200)
{
	QMetaObject::invokeMethod(
		qApp,
		[fn, tries_left]() {
			QMessageBox *box = find_help_box();
			if (!box && tries_left > 0) {
				QTimer::singleShot(10, qApp,
						   [fn, tries_left]() { on_next_help_box(fn, tries_left - 1); });
				return;
			}
			REQUIRE(box != nullptr);
			fn(box);
		},
		Qt::QueuedConnection);
}

/* The next "no browser" box: what it shows and over which window is kept, then it is closed. */
static QString g_help_box_text;
static QString g_help_box_title;
static QWidget *g_help_box_parent = nullptr;
static bool g_help_box_selectable = false;
static bool g_help_box_plain = false;
static void close_next_help_box()
{
	g_help_box_text.clear();
	g_help_box_title.clear();
	g_help_box_parent = nullptr;
	g_help_box_selectable = false;
	g_help_box_plain = false;
	on_next_help_box([](QMessageBox *box) {
		g_help_box_text = box->text();
		g_help_box_title = help_box_title(box);
		g_help_box_parent = box->parentWidget();
		g_help_box_selectable = (box->textInteractionFlags() & Qt::TextSelectableByMouse) != 0;
		g_help_box_plain = box->textFormat() == Qt::PlainText;
		box->accept();
	});
}

/* Watches for "no browser" boxes over the next tries x 10 ms, polled, so a late one is seen too: each is counted and
 * closed (one that should not show must not block the test). g_help_box_watch_done says when the watch is over. */
static int g_help_boxes_seen = 0;
static bool g_help_box_watch_done = true;
static void watch_help_boxes(int tries_left)
{
	g_help_box_watch_done = false;
	QTimer::singleShot(10, qApp, [tries_left]() {
		if (QMessageBox *box = find_help_box()) {
			++g_help_boxes_seen;
			box->reject();
		}
		if (tries_left > 0) {
			watch_help_boxes(tries_left - 1);
		} else {
			g_help_box_watch_done = true;
		}
	});
}

static void pump_ui()
{
	QCoreApplication::processEvents();
	QCoreApplication::sendPostedEvents(nullptr, 0);
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QCoreApplication::processEvents();
}

constexpr int FAKE_MAX_SOURCES = 20;
constexpr int FAKE_MAX_SCENES = 10;
constexpr int FAKE_MAX_SCENE_ITEMS = 10;
constexpr int FAKE_MAX_FILTERS = 8;

struct fake_sg_filter {
	bool in_use;
	char host_name[64];
	char filter_name[64];
	char type_id[64];
	bool enabled;
	double radius;
	int passes;
	double reactivity_pct;
	int update_writes;
	int enable_writes;
};

struct fake_sg_source {
	bool in_use;
	char name[64];
	bool has_audio;
	float last_opacity;
	float last_volume_mul;
	int opacity_writes;
	int volume_writes;
};

struct fake_sg_scene {
	bool in_use;
	char name[64];
	int item_count;
	char items[FAKE_MAX_SCENE_ITEMS][64];
};

struct fake_scene_graph {
	struct fake_sg_source sources[FAKE_MAX_SOURCES];
	struct fake_sg_scene scenes[FAKE_MAX_SCENES];
	struct fake_sg_filter filters[FAKE_MAX_FILTERS];
	int total_opacity_writes;
	int total_volume_writes;
	int total_filter_writes;
	struct mfd_engine *owner_eng;
};

static struct fake_sg_source *fake_sg_find_source(struct fake_scene_graph *sg, const char *name)
{
	if (!sg || !name || name[0] == '\0') {
		return nullptr;
	}
	for (int i = 0; i < FAKE_MAX_SOURCES; ++i) {
		if (sg->sources[i].in_use && std::strcmp(sg->sources[i].name, name) == 0) {
			return &sg->sources[i];
		}
	}
	return nullptr;
}

static struct fake_sg_scene *fake_sg_find_scene(struct fake_scene_graph *sg, const char *name)
{
	if (!sg || !name || name[0] == '\0') {
		return nullptr;
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (sg->scenes[i].in_use && std::strcmp(sg->scenes[i].name, name) == 0) {
			return &sg->scenes[i];
		}
	}
	return nullptr;
}

static void fake_sg_add_source(struct fake_scene_graph *sg, const char *name, bool has_audio, float vol_mul = 1.0f)
{
	struct fake_sg_source *existing = fake_sg_find_source(sg, name);
	if (existing) {
		existing->has_audio = has_audio;
		existing->last_volume_mul = vol_mul;
		return;
	}
	for (int i = 0; i < FAKE_MAX_SOURCES; ++i) {
		if (!sg->sources[i].in_use) {
			std::memset(&sg->sources[i], 0, sizeof(sg->sources[i]));
			sg->sources[i].in_use = true;
			std::snprintf(sg->sources[i].name, sizeof(sg->sources[i].name), "%s", name);
			sg->sources[i].has_audio = has_audio;
			sg->sources[i].last_opacity = 1.0f;
			sg->sources[i].last_volume_mul = vol_mul;
			return;
		}
	}
}

static void fake_sg_add_scene(struct fake_scene_graph *sg, const char *name)
{
	if (fake_sg_find_scene(sg, name)) {
		return;
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (!sg->scenes[i].in_use) {
			std::memset(&sg->scenes[i], 0, sizeof(sg->scenes[i]));
			sg->scenes[i].in_use = true;
			std::snprintf(sg->scenes[i].name, sizeof(sg->scenes[i].name), "%s", name);
			return;
		}
	}
}

static void fake_sg_scene_add_item(struct fake_scene_graph *sg, const char *scene_name, const char *source_name)
{
	struct fake_sg_scene *sc = fake_sg_find_scene(sg, scene_name);
	if (!sc || sc->item_count >= FAKE_MAX_SCENE_ITEMS) {
		return;
	}
	std::snprintf(sc->items[sc->item_count], sizeof(sc->items[sc->item_count]), "%s", source_name);
	++sc->item_count;
}

static void fake_sg_scene_remove_item(struct fake_scene_graph *sg, const char *scene_name, const char *source_name)
{
	struct fake_sg_scene *sc = fake_sg_find_scene(sg, scene_name);
	if (!sc) {
		return;
	}
	for (int i = 0; i < sc->item_count; ++i) {
		if (std::strcmp(sc->items[i], source_name) == 0) {
			for (int j = i; j + 1 < sc->item_count; ++j) {
				std::snprintf(sc->items[j], sizeof(sc->items[j]), "%s", sc->items[j + 1]);
			}
			sc->items[sc->item_count - 1][0] = '\0';
			--sc->item_count;
			return;
		}
	}
}

static void fake_sg_remove_scene(struct fake_scene_graph *sg, const char *scene_name)
{
	struct fake_sg_scene *sc = fake_sg_find_scene(sg, scene_name);
	if (sc) {
		std::memset(sc, 0, sizeof(*sc));
	}
}

static void fake_sg_remove_source(struct fake_scene_graph *sg, const char *name)
{
	struct fake_sg_source *src = fake_sg_find_source(sg, name);
	if (src) {
		std::memset(src, 0, sizeof(*src));
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (sg->scenes[i].in_use) {
			fake_sg_scene_remove_item(sg, sg->scenes[i].name, name);
		}
	}
}

static bool fake_op_source_exists(const char *source_name, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	return fake_sg_find_source(sg, source_name) != nullptr || fake_sg_find_scene(sg, source_name) != nullptr;
}

static bool fake_op_scene_exists(const char *scene_name, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	return fake_sg_find_scene(sg, scene_name) != nullptr;
}

static bool fake_op_source_has_audio(const char *source_name, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_source *src = fake_sg_find_source(sg, source_name);
	return src ? src->has_audio : false;
}

static int fake_op_scene_item_stack_index(const char *scene_name, const char *source_name, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_scene *sc = fake_sg_find_scene(sg, scene_name);
	if (!sc || !source_name) {
		return -1;
	}
	for (int i = 0; i < sc->item_count; ++i) {
		if (std::strcmp(sc->items[i], source_name) == 0) {
			return i;
		}
	}
	return -1;
}

static bool fake_op_find_scene_with_layer(const char *source_name, const char *exclude_scene, char *out_scene,
					  size_t out_size, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!sg || !source_name) {
		return false;
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (!sg->scenes[i].in_use) {
			continue;
		}
		if (exclude_scene && exclude_scene[0] != '\0' && std::strcmp(sg->scenes[i].name, exclude_scene) == 0) {
			continue;
		}
		if (fake_op_scene_item_stack_index(sg->scenes[i].name, source_name, sg) >= 0) {
			if (out_scene && out_size > 0U) {
				std::snprintf(out_scene, out_size, "%s", sg->scenes[i].name);
			}
			return true;
		}
	}
	return false;
}

static bool fake_op_find_scene_with_pair(const char *source_a, const char *source_b, char *out_scene, size_t out_size,
					 int *out_idx_a, int *out_idx_b, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!sg || !source_a || !source_b) {
		return false;
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (!sg->scenes[i].in_use) {
			continue;
		}
		const int ia = fake_op_scene_item_stack_index(sg->scenes[i].name, source_a, sg);
		const int ib = fake_op_scene_item_stack_index(sg->scenes[i].name, source_b, sg);
		if (ia >= 0 && ib >= 0) {
			if (out_scene && out_size > 0U) {
				std::snprintf(out_scene, out_size, "%s", sg->scenes[i].name);
			}
			if (out_idx_a) {
				*out_idx_a = ia;
			}
			if (out_idx_b) {
				*out_idx_b = ib;
			}
			return true;
		}
	}
	return false;
}

static void fake_op_apply_opacity(const char *source_name, float alpha_01, bool afv, void *user_data)
{
	Q_UNUSED(afv);
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!sg) {
		return;
	}
	++sg->total_opacity_writes;
	struct fake_sg_source *src = fake_sg_find_source(sg, source_name);
	if (src) {
		src->last_opacity = alpha_01;
		++src->opacity_writes;
	}
}

static void fake_op_apply_volume(const char *source_name, float mul, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!sg) {
		return;
	}
	++sg->total_volume_writes;
	struct fake_sg_source *src = fake_sg_find_source(sg, source_name);
	if (src) {
		src->last_volume_mul = mul;
		++src->volume_writes;
	}
}

static void fake_op_fill_catalog(struct mfd_ui_catalog *out, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!out || !sg) {
		return;
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (!sg->scenes[i].in_use) {
			continue;
		}
		if (out->scene_count >= MFD_CATALOG_MAX_SCENES) {
			out->scenes_truncated = true;
			break;
		}
		struct mfd_ui_scene_entry *se = &out->scenes[out->scene_count++];
		std::memset(se, 0, sizeof(*se));
		std::snprintf(se->name, sizeof(se->name), "%s", sg->scenes[i].name);
		for (int j = 0; j < sg->scenes[i].item_count; ++j) {
			const char *lnm = sg->scenes[i].items[j];
			bool dup = false;
			for (size_t k = 0U; k < se->layer_count; ++k) {
				if (std::strcmp(se->layers[k], lnm) == 0) {
					dup = true;
					break;
				}
			}
			if (dup) {
				continue;
			}
			if (se->layer_count >= MFD_CATALOG_MAX_SCENE_LAYERS) {
				se->layers_truncated = true;
				break;
			}
			std::snprintf(se->layers[se->layer_count], sizeof(se->layers[se->layer_count]), "%s", lnm);
			se->layer_has_audio[se->layer_count] = fake_op_source_has_audio(lnm, sg);
			++se->layer_count;
		}
	}
	for (int i = 0; i < FAKE_MAX_SOURCES; ++i) {
		if (!sg->sources[i].in_use || !sg->sources[i].has_audio) {
			continue;
		}
		if (out->audio_count >= MFD_CATALOG_MAX_AUDIO_SOURCES) {
			out->audio_truncated = true;
			break;
		}
		struct mfd_ui_audio_entry *ae = &out->audio_sources[out->audio_count++];
		std::snprintf(ae->name, sizeof(ae->name), "%s", sg->sources[i].name);
		ae->db = mfd_mul_to_db(sg->sources[i].last_volume_mul);
	}
	for (int i = 0; i < FAKE_MAX_FILTERS; ++i) {
		if (!sg->filters[i].in_use) {
			continue;
		}
		const char *hnm = sg->filters[i].host_name;
		struct mfd_ui_filter_host_summary *existing = nullptr;
		for (size_t k = 0U; k < out->filter_host_count; ++k) {
			if (std::strcmp(out->filter_hosts[k].name, hnm) == 0) {
				existing = &out->filter_hosts[k];
				break;
			}
		}
		if (existing) {
			++existing->filter_count;
		} else if (out->filter_host_count < MFD_CATALOG_MAX_FILTER_HOSTS) {
			struct mfd_ui_filter_host_summary *fh = &out->filter_hosts[out->filter_host_count++];
			std::memset(fh, 0, sizeof(*fh));
			std::snprintf(fh->name, sizeof(fh->name), "%s", hnm);
			fh->is_scene = (fake_sg_find_scene(sg, hnm) != nullptr);
			fh->filter_count = 1U;
		}
	}
}

static struct fake_sg_filter *fake_sg_find_filter(struct fake_scene_graph *sg, const char *host_name,
						  const char *filter_name)
{
	if (!sg || !host_name || !filter_name) {
		return nullptr;
	}
	for (int i = 0; i < FAKE_MAX_FILTERS; ++i) {
		if (sg->filters[i].in_use && std::strcmp(sg->filters[i].host_name, host_name) == 0 &&
		    std::strcmp(sg->filters[i].filter_name, filter_name) == 0) {
			return &sg->filters[i];
		}
	}
	return nullptr;
}

static void fake_sg_add_filter(struct fake_scene_graph *sg, const char *host_name, const char *filter_name,
			       const char *type_id, bool enabled = true)
{
	if (fake_sg_find_filter(sg, host_name, filter_name)) {
		return;
	}
	for (int i = 0; i < FAKE_MAX_FILTERS; ++i) {
		if (!sg->filters[i].in_use) {
			std::memset(&sg->filters[i], 0, sizeof(sg->filters[i]));
			sg->filters[i].in_use = true;
			std::snprintf(sg->filters[i].host_name, sizeof(sg->filters[i].host_name), "%s", host_name);
			std::snprintf(sg->filters[i].filter_name, sizeof(sg->filters[i].filter_name), "%s",
				      filter_name);
			std::snprintf(sg->filters[i].type_id, sizeof(sg->filters[i].type_id), "%s", type_id);
			sg->filters[i].enabled = enabled;
			sg->filters[i].radius = 12.5;
			sg->filters[i].passes = 2;
			sg->filters[i].reactivity_pct = 50.0;
			return;
		}
	}
}

static void fake_op_enum_filter_hosts(mfd_filter_host_cb cb, void *cb_param, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!sg || !cb) {
		return;
	}
	for (int i = 0; i < FAKE_MAX_SOURCES; ++i) {
		if (sg->sources[i].in_use) {
			cb(sg->sources[i].name, false, cb_param);
		}
	}
	for (int i = 0; i < FAKE_MAX_SCENES; ++i) {
		if (sg->scenes[i].in_use) {
			cb(sg->scenes[i].name, true, cb_param);
		}
	}
}

static bool fake_op_enum_source_filters(const char *source_name, bool *out_is_scene, mfd_source_filter_cb cb,
					void *cb_param, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (!sg || !source_name || !fake_op_source_exists(source_name, sg)) {
		return false;
	}
	if (out_is_scene) {
		*out_is_scene = (fake_sg_find_scene(sg, source_name) != nullptr);
	}
	if (cb) {
		for (int i = 0; i < FAKE_MAX_FILTERS; ++i) {
			if (sg->filters[i].in_use && std::strcmp(sg->filters[i].host_name, source_name) == 0) {
				cb(sg->filters[i].filter_name, sg->filters[i].type_id, sg->filters[i].enabled,
				   cb_param);
			}
		}
	}
	return true;
}

static obs_properties_t *fake_op_create_filter_properties(const char *source_name, const char *filter_name,
							  void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_filter *flt = fake_sg_find_filter(sg, source_name, filter_name);
	if (!flt) {
		return nullptr;
	}
	obs_properties_t *props = obs_properties_create();
	if (std::strcmp(flt->type_id, "blur_filter") == 0) {
		obs_property_t *pr = obs_properties_add_float_slider(props, "radius", "Blur Radius", 0.0, 50.0, 0.5);
		obs_property_float_set_suffix(pr, " px");
		obs_properties_add_int_slider(props, "passes", "Passes", 1, 8, 1);
	} else if (std::strcmp(flt->type_id, "VisualSidechain.AudioModulator") == 0) {
		obs_properties_t *grp = obs_properties_create();
		obs_property_t *pa =
			obs_properties_add_float_slider(grp, "slot_1_amount_pct", "Slot 1 Amount", 0.0, 100.0, 1.0);
		obs_property_float_set_suffix(pa, "%");
		obs_properties_add_group(props, "slot_1_group", "Modulation Slot 1", OBS_GROUP_NORMAL, grp);
	}
	return props;
}

static obs_data_t *fake_op_get_filter_settings(const char *source_name, const char *filter_name, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_filter *flt = fake_sg_find_filter(sg, source_name, filter_name);
	if (!flt) {
		return nullptr;
	}
	obs_data_t *d = obs_data_create();
	if (std::strcmp(flt->type_id, "blur_filter") == 0) {
		obs_data_set_double(d, "radius", flt->radius);
		obs_data_set_int(d, "passes", flt->passes);
	} else if (std::strcmp(flt->type_id, "VisualSidechain.AudioModulator") == 0) {
		obs_data_set_double(d, "slot_1_amount_pct", flt->reactivity_pct);
	}
	return d;
}

static void fake_op_update_filter_settings(const char *source_name, const char *filter_name, obs_data_t *settings,
					   void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_filter *flt = fake_sg_find_filter(sg, source_name, filter_name);
	if (!flt || !settings) {
		return;
	}
	if (obs_data_has_user_value(settings, "radius")) {
		flt->radius = obs_data_get_double(settings, "radius");
	}
	if (obs_data_has_user_value(settings, "passes")) {
		flt->passes = static_cast<int>(obs_data_get_int(settings, "passes"));
	}
	if (obs_data_has_user_value(settings, "slot_1_amount_pct")) {
		flt->reactivity_pct = obs_data_get_double(settings, "slot_1_amount_pct");
	}
	++flt->update_writes;
	++sg->total_filter_writes;
}

static bool fake_op_get_filter_enabled(const char *source_name, const char *filter_name, bool *out_enabled,
				       void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_filter *flt = fake_sg_find_filter(sg, source_name, filter_name);
	if (!flt) {
		return false;
	}
	if (out_enabled) {
		*out_enabled = flt->enabled;
	}
	return true;
}

static void fake_op_set_filter_enabled(const char *source_name, const char *filter_name, bool enabled, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	struct fake_sg_filter *flt = fake_sg_find_filter(sg, source_name, filter_name);
	if (!flt) {
		return;
	}
	flt->enabled = enabled;
	++flt->enable_writes;
}

static void fake_op_set_studio_mode(bool enabled, void *user_data)
{
	auto *sg = static_cast<struct fake_scene_graph *>(user_data);
	if (sg && sg->owner_eng) {
		sg->owner_eng->studio_mode_override_set = true;
		sg->owner_eng->studio_mode_override = enabled;
	}
}

/* OBS output channel 1 is Desktop Audio; the fake names it as a localized OBS might. */
static bool fake_op_get_output_source_name(uint32_t channel, char *out_name, size_t out_size, void *user_data)
{
	(void)user_data;
	if (channel != 1U || !out_name || out_size == 0U) {
		return false;
	}
	snprintf(out_name, out_size, "%s", "Desktop Audio");
	return true;
}

static const struct mfd_scene_graph_ops k_fake_sg_ops = {
	fake_op_source_exists,
	fake_op_scene_exists,
	fake_op_source_has_audio,
	fake_op_scene_item_stack_index,
	fake_op_find_scene_with_layer,
	fake_op_find_scene_with_pair,
	fake_op_apply_opacity,
	fake_op_apply_volume,
	fake_op_fill_catalog,
	fake_op_set_studio_mode,
	fake_op_enum_filter_hosts,
	fake_op_enum_source_filters,
	fake_op_create_filter_properties,
	fake_op_get_filter_settings,
	fake_op_update_filter_settings,
	fake_op_get_filter_enabled,
	fake_op_set_filter_enabled,
	fake_op_get_output_source_name,
};

/* --- Marked lookup: en-US.ini's texts wrapped in guillemets, so a widget text that bypasses the hook shows up --- */
static std::map<std::string, std::string> g_marked_texts;

static void load_marked_locale(const char *path)
{
	g_marked_texts.clear();
	FILE *f = std::fopen(path, "rb");
	if (!f) {
		return;
	}
	char line[2048];
	while (std::fgets(line, sizeof(line), f)) {
		char *eq = std::strchr(line, '=');
		if (line[0] == '#' || !eq || eq[1] != '"') {
			continue;
		}
		*eq = '\0';
		std::string text = "\xC2\xAB";
		for (const char *c = eq + 2; *c && *c != '\r' && *c != '\n'; ++c) {
			if (c[0] == '\\' && c[1] != '\0') {
				++c;
				text.push_back(*c == 'n' ? '\n' : *c);
				continue;
			}
			if (c[0] == '"') {
				break;
			}
			text.push_back(*c);
		}
		text += "\xC2\xBB";
		g_marked_texts[line] = text;
	}
	std::fclose(f);
}

static const char *marked_locale_text(const char *key)
{
	auto it = g_marked_texts.find(key);
	return (it != g_marked_texts.end()) ? it->second.c_str() : nullptr;
}

/* A text passes when it came through the hook, or when nothing is left once user data, brand and product names
 * (kept in every language, R-I18N-4) are taken out. */
static bool marked_or_data(const QString &raw, const QStringList &allowed)
{
	QString t = raw;
	t.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
	t.remove(QRegularExpression(QStringLiteral("&[a-z]+;")));
	/* what came through the hook is marked; whatever is left beside it must be data */
	static const QRegularExpression marked_span(QStringLiteral("\u00AB[^\u00AB\u00BB]*\u00BB"));
	static const QRegularExpression elided_span(QStringLiteral("\u00AB[^\u00AB\u00BB]*\u2026$"));
	for (qsizetype before = -1; before != t.size();) {
		before = t.size();
		t.remove(marked_span); /* inner texts first, then the texts they were filled into */
		t.remove(elided_span); /* a marked text cut by eliding loses its closing mark */
	}
	for (const QString &a : allowed) {
		t.remove(QRegularExpression(QStringLiteral("(?<![A-Za-z0-9])") + QRegularExpression::escape(a) +
					    QStringLiteral("(?![A-Za-z0-9])")));
	}
	return !t.contains(QRegularExpression(QStringLiteral("[A-Za-z]")));
}

static void scan_widget_texts(QWidget *root, const QStringList &allowed, QStringList &bad)
{
	if (!root) {
		return;
	}
	QList<QWidget *> widgets = root->findChildren<QWidget *>();
	widgets.prepend(root);
	auto check = [&](const QString &where, const QString &text) {
		if (!text.trimmed().isEmpty() && !marked_or_data(text, allowed)) {
			bad.append(where + QStringLiteral(": ") + text);
		}
	};
	for (QWidget *w : widgets) {
		const QString name = w->objectName().isEmpty() ? QString::fromLatin1(w->metaObject()->className())
							       : w->objectName();
		check(name + QStringLiteral(" tooltip"), w->toolTip());
		if (w->isWindow()) {
			check(name + QStringLiteral(" title"), w->windowTitle());
		}
		if (auto *l = qobject_cast<QLabel *>(w)) {
			check(name, l->text());
		}
		if (auto *b = qobject_cast<QAbstractButton *>(w)) {
			check(name, b->text().remove(QLatin1Char('&')));
		}
		if (auto *g = qobject_cast<QGroupBox *>(w)) {
			check(name, g->title());
		}
		if (auto *e = qobject_cast<QLineEdit *>(w)) {
			check(name + QStringLiteral(" placeholder"), e->placeholderText());
		}
		if (auto *pb = qobject_cast<QProgressBar *>(w)) {
			check(name + QStringLiteral(" format"), pb->format());
		}
		if (auto *sb = qobject_cast<QAbstractSpinBox *>(w)) {
			if (auto *ds = qobject_cast<QDoubleSpinBox *>(sb)) {
				check(name + QStringLiteral(" suffix"), ds->suffix());
				check(name + QStringLiteral(" prefix"), ds->prefix());
			}
			if (auto *is = qobject_cast<QSpinBox *>(sb)) {
				check(name + QStringLiteral(" suffix"), is->suffix());
				check(name + QStringLiteral(" prefix"), is->prefix());
			}
		}
		if (auto *c = qobject_cast<QComboBox *>(w)) {
			check(name + QStringLiteral(" placeholder"), c->placeholderText());
			for (int i = 0; i < c->count(); ++i) {
				check(name + QStringLiteral(" item"), c->itemText(i));
			}
		}
		if (auto *tw = qobject_cast<QTabWidget *>(w)) {
			for (int i = 0; i < tw->count(); ++i) {
				check(name + QStringLiteral(" tab"), tw->tabText(i));
				check(name + QStringLiteral(" tab tooltip"), tw->tabToolTip(i));
			}
		}
		if (auto *t = qobject_cast<QTableWidget *>(w)) {
			for (int i = 0; i < t->columnCount(); ++i) {
				if (QTableWidgetItem *h = t->horizontalHeaderItem(i)) {
					check(name + QStringLiteral(" header"), h->text());
					check(name + QStringLiteral(" header tooltip"), h->toolTip());
				}
			}
			for (int r = 0; r < t->rowCount(); ++r) {
				for (int col = 0; col < t->columnCount(); ++col) {
					if (QTableWidgetItem *cell = t->item(r, col)) {
						check(name + QStringLiteral(" cell"), cell->text());
						check(name + QStringLiteral(" cell tooltip"), cell->toolTip());
					}
				}
			}
		}
	}
}

static void scan_svg_texts(const QByteArray &svg, const QString &where, const QStringList &allowed, QStringList &bad)
{
	static const QRegularExpression text_re(QStringLiteral("<text[^>]*>([^<]*)</text>"));
	const QString xml = QString::fromUtf8(svg);
	for (auto it = text_re.globalMatch(xml); it.hasNext();) {
		QString t = it.next().captured(1);
		t.replace(QStringLiteral("&lt;"), QStringLiteral("<"))
			.replace(QStringLiteral("&gt;"), QStringLiteral(">"))
			.replace(QStringLiteral("&quot;"), QStringLiteral("\""))
			.replace(QStringLiteral("&apos;"), QStringLiteral("'"))
			.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
		if (!t.trimmed().isEmpty() && !marked_or_data(t, allowed)) {
			bad.append(where + QStringLiteral(" svg: ") + t);
		}
	}
}

template<typename T> static T *must_find(QObject *root, const QString &name)
{
	T *w = root->findChild<T *>(name);
	if (!w) {
		std::fprintf(stderr, "FAIL: missing widget '%s'\n", name.toUtf8().constData());
		std::exit(1);
	}
	return w;
}

static void capture_and_verify_png(QWidget *w, const QString &out_dir, const QString &filename)
{
	pump_ui();
	QPixmap pm = w->grab();
	REQUIRE(!pm.isNull());
	REQUIRE(pm.width() >= 520);
	REQUIRE(pm.height() >= 420);

	const QImage img = pm.toImage().convertToFormat(QImage::Format_RGBA8888);
	REQUIRE(!img.isNull());

	QSet<uint32_t> distinct_colors;
	const int step_x = std::max(1, img.width() / 64);
	const int step_y = std::max(1, img.height() / 48);
	for (int y = 0; y < img.height(); y += step_y) {
		for (int x = 0; x < img.width(); x += step_x) {
			const QRgb px = img.pixel(x, y);
			distinct_colors.insert(static_cast<uint32_t>(px) & 0x00FFFFFFU);
		}
	}
	REQUIRE(distinct_colors.size() >= 12);

	const QString full_path = QDir(out_dir).filePath(filename);
	REQUIRE(pm.save(full_path, "PNG"));
	const QFileInfo fi(full_path);
	REQUIRE(fi.exists());
	REQUIRE(fi.size() > 4096);
	std::printf("  captured %s (%dx%d, %lld bytes, %d sampled colors)\n", filename.toUtf8().constData(), pm.width(),
		    pm.height(), static_cast<long long>(fi.size()), static_cast<int>(distinct_colors.size()));
}

} // namespace

static long g_ui_updater_calls = 0;

static int64_t ui_updater_clock(void)
{
	return 1800000000;
}

static enum mfd_fetch_result ui_updater_get(const struct mfd_fetch_request *req, char **body, size_t *size,
					    long *http_status)
{
	(void)req;
	++g_ui_updater_calls;
	if (body)
		*body = nullptr;
	if (size)
		*size = 0;
	if (http_status)
		*http_status = 0;
	return MFD_FETCH_NETWORK_ERROR;
}

static const struct mfd_update_fetch_api k_ui_updater_api = {ui_updater_get};

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
#ifdef __APPLE__
	REQUIRE(QGuiApplication::platformName() == QStringLiteral("cocoa"));
#else
	REQUIRE(QGuiApplication::platformName() == QStringLiteral("windows"));
#endif

	const QString upd_store_dir = QString::fromUtf8(MFD_TEST_STORE_DIR);
	const QString upd_store_file = QDir(upd_store_dir).filePath(QString::fromUtf8(MFD_UPDATE_STORE_FILE));
	QFile::remove(upd_store_file);
	QFile::remove(upd_store_file + QStringLiteral(".bak"));
	QFile::remove(upd_store_file + QStringLiteral(".tmp"));
	QDir().rmdir(upd_store_dir);
	REQUIRE(QDir().mkpath(upd_store_dir));
	{
		QFile f(upd_store_file);
		REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
		const QByteArray json = QByteArrayLiteral("{\"enabled\": true, \"last_check\": 1800000000}");
		REQUIRE(f.write(json) == json.size());
		f.close();
	}
	mfd_updater_set_clock_for_test(ui_updater_clock);
	mfd_updater_use_fetch_api(&k_ui_updater_api);
	REQUIRE(mfd_updater_open(upd_store_file.toUtf8().constData(), "1.0.0", nullptr, nullptr));

	obs_module_lookup = text_lookup_create(MFD_TEST_LOCALE_FILE);
	REQUIRE(obs_module_lookup != nullptr);
	mfd_text_set_lookup(test_locale_text);
	REQUIRE(std::strcmp(mfd_text("PluginDisplayName", "missing"), "Midi Fadester") == 0);
	REQUIRE(mfdText("PluginDisplayName", "missing") == QStringLiteral("Midi Fadester"));

	/* mfdFill: one pass, out of order, repeated, missing values left out, other % kept */
	REQUIRE(mfdFill(QStringLiteral("%2 / %1 / %1"), {QStringLiteral("Cam %2"), QStringLiteral("Red")}) ==
		QStringLiteral("Red / Cam %2 / Cam %2"));
	REQUIRE(mfdFill(QStringLiteral("only %1 and %3, 100%"), {QStringLiteral("A")}) ==
		QStringLiteral("only A and , 100%"));
	REQUIRE(mfdFill(QStringLiteral("%10 %"), {QStringLiteral("x")}) == QStringLiteral("x0 %"));

	QString screenshot_dir = QDir::current().filePath(QStringLiteral("ui_screenshots"));
	for (int i = 1; i + 1 < argc; ++i) {
		if (std::strcmp(argv[i], "--export-screenshots") == 0) {
			screenshot_dir = QString::fromUtf8(argv[i + 1]);
			++i;
		}
	}
	REQUIRE(QDir().mkpath(screenshot_dir));

	/* Initialize standalone engine with recursive state_mutex and fake OBS scene graph */
	struct mfd_engine eng {};
	REQUIRE(mfd_engine_init_mutex(&eng));
	mfd_midi_queue_init(&eng.midi_queue);
	mfd_midi_parser_init(&eng.midi_parser);
	eng.learning_slot_index = -1;
	eng.last_moved_slot_index = -1;
	eng.smooth_tau_ms = 0.0f;
	eng.tbar_bidirectional_flip = true;
	eng.tbar_driver = mock_tbar_driver;
	eng.tbar_unlatch = mock_tbar_unlatch;
	std::snprintf(eng.configured_device_name, sizeof(eng.configured_device_name), "APC40 mkII");
	std::snprintf(eng.midi_dev.opened_name, sizeof(eng.midi_dev.opened_name), "APC40 mkII");
	eng.midi_dev.is_open = true;
	eng.midi_dev.error_kind = MFD_WINMM_OK;

	struct fake_scene_graph sg {};
	sg.owner_eng = &eng;
	eng.scene_graph_ops = &k_fake_sg_ops;
	eng.scene_graph_user_data = &sg;

	fake_sg_add_source(&sg, "Color", false);
	fake_sg_add_source(&sg, "Color 2", false);
	fake_sg_add_source(&sg, "Cam", true, 1.0f);
	fake_sg_add_source(&sg, "Desktop Audio", true, 0.501187f); /* ~ -6.0 dB */
	fake_sg_add_source(&sg, "Mic/Aux", true, 1.0f);            /* 0.0 dB */
	fake_sg_add_source(&sg, "Guest Mic", true, 0.75f);
	fake_sg_add_source(&sg, "Title Card", false);

	fake_sg_add_scene(&sg, "Red");
	fake_sg_scene_add_item(&sg, "Red", "Color");
	fake_sg_scene_add_item(&sg, "Red", "Color 2");

	fake_sg_add_scene(&sg, "Blue");
	fake_sg_scene_add_item(&sg, "Blue", "Cam");
	fake_sg_scene_add_item(&sg, "Blue", "Color 2"); /* shared across Red and Blue */

	fake_sg_add_scene(&sg, "SoloScene");
	fake_sg_scene_add_item(&sg, "SoloScene", "Title Card"); /* 1-layer scene */

	fake_sg_add_scene(&sg, "OldScene");
	fake_sg_scene_add_item(&sg, "OldScene", "Cam");

	fake_sg_add_filter(&sg, "Cam", "Blur", "blur_filter", true);
	fake_sg_add_filter(&sg, "Blue", "AudioMod", "VisualSidechain.AudioModulator", true);

	mfd_engine_load_apc40_defaults(&eng);
	eng.first_run_offer_dismissed = false;
	mfd_engine_set_test_frontend_state(&eng, true, true, "Blue", "Red", true);

	std::unique_ptr<QDialog> dlg(mfd_ui_create_settings_dialog(&eng, nullptr));
	REQUIRE(dlg != nullptr);
	dlg->setAttribute(Qt::WA_DontShowOnScreen, true);
	dlg->show();
	pump_ui();

	/* --- 1. First run (U1-02, U1-10): the layout is applied without a question; a notice says what was set up, with OK
	 * and a small Start empty that asks before it clears all 18 strips; one coloured bar at a time --- */
	auto *fr_banner = must_find<QWidget>(dlg.get(), QStringLiteral("mfdFirstRunBanner"));
	auto *fr_text = must_find<QLabel>(dlg.get(), QStringLiteral("mfdFirstRunText"));
	auto *fr_yes = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdFirstRunYesBtn"));
	auto *fr_custom = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdFirstRunCustomBtn"));
	/* the optional "Show me the Fadester Desk": Fadester Help's Fadester Desk page (onboarding design v2) */
	auto *fr_desk = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdFirstRunShowDeskBtn"));
	REQUIRE(fr_desk->text() == QStringLiteral("Show me the Fadester Desk"));
	REQUIRE(fr_desk->property("destinationUrl").toString() ==
		QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/en/fadester-desk.html"));
	{
		static QString desk_opened;
		mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *url) {
			desk_opened = QString::fromUtf8(url);
			return true;
		});
		fr_desk->click();
		pump_ui();
		REQUIRE(desk_opened ==
			QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/en/fadester-desk.html"));
		mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
	}
	/* The filters' Help buttons (mfd-help-open.c): mfd_desk_dock_init registers the Qt opener, which opens the page
	 * through mfd_help_open_page_qt (the browser hook here), and mfd_desk_dock_shutdown takes it away again. Without a
	 * frontend the dock itself is not adopted (obs_frontend_add_dock_by_id fails), but the opener is registered. */
	{
		static QString filter_opened;
		static int filter_opens = 0;
		mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *url) {
			filter_opened = QString::fromUtf8(url);
			++filter_opens;
			return true;
		});
		mfd_help_set_opener(nullptr);
		mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "fade");
		REQUIRE(filter_opens == 0);                       /* no opener: only logged */
		REQUIRE(mfd_engine_init_mutex(mfd_engine_get())); /* the dock built by init reads the module's engine */
		mfd_desk_dock_init();
		mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "tubester");
		REQUIRE(filter_opens == 1);
		REQUIRE(filter_opened ==
			QStringLiteral(
				"https://jbrick2070.github.io/streamdeck-fadester/help/en/obs-filters.html#tubester"));
		mfd_desk_dock_shutdown();
		mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "shader");
		REQUIRE(filter_opens == 1); /* taken away: only logged */
		/* OBS quitting (OBS_FRONTEND_EVENT_EXIT, before modules unload) takes it away too */
		mfd_desk_dock_init();
		mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "modulator");
		REQUIRE(filter_opens == 2);
		mfd_desk_dock_frontend_event_for_test(OBS_FRONTEND_EVENT_EXIT);
		mfd_help_open_page(MFD_HELP_FILTERS_PAGE, "fade");
		REQUIRE(filter_opens == 2);
		mfd_desk_dock_shutdown();

		/* The Fadester Desk's OBS hotkeys (1.7.0): a posted action acts on the module's engine while the gate is
		 * open, does nothing before OBS has loaded, and is turned back once OBS has sent EXIT. */
		mfd_blackout_init();
		mfd_hotkeys_open_for_test();
		mfd_engine_set_test_frontend_state(mfd_engine_get(), false, true, "Blue", "Red", true);
		REQUIRE(mfd_hotkeys_run_for_test(MFD_DESK_HK_BLACKOUT));
		REQUIRE(!mfd_blackout_is_on()); /* OBS still loading: nothing */
		mfd_engine_set_test_frontend_state(mfd_engine_get(), true, true, "Blue", "Red", true);
		REQUIRE(mfd_hotkeys_run_for_test(MFD_DESK_HK_BLACKOUT));
		REQUIRE(mfd_blackout_is_on());
		REQUIRE(mfd_hotkeys_run_for_test(MFD_DESK_HK_BLACKOUT));
		REQUIRE(!mfd_blackout_is_on());
		mfd_hotkeys_frontend_event_for_test(OBS_FRONTEND_EVENT_EXIT);
		REQUIRE(!mfd_hotkeys_run_for_test(MFD_DESK_HK_BLACKOUT)); /* after EXIT: turned back */
		REQUIRE(!mfd_blackout_is_on());
		/* Codex final #2: without the module pin no hotkey is registered and the gate stays closed */
		mfd_pin_force_failure_for_test(true);
		mfd_hotkeys_register();
		REQUIRE(!mfd_hotkeys_registered_for_test());
		REQUIRE(!mfd_hotkeys_run_for_test(MFD_DESK_HK_BLACKOUT));
		REQUIRE(!mfd_blackout_is_on());
		mfd_pin_force_failure_for_test(false);

		mfd_engine_destroy_mutex(mfd_engine_get());
		mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
	}
	auto *sd_card = must_find<QWidget>(dlg.get(), QStringLiteral("mfdStreamDeckCompanionCard"));
	auto *studio_bar = must_find<QWidget>(dlg.get(), QStringLiteral("mfdStudioNote"));
	REQUIRE(!fr_banner->isHidden());
	/* before the engine has applied the layout, Master has no job and the notice does not claim one */
	REQUIRE(fr_text->text() ==
		QStringLiteral("Set up for you: the crossfader switches scenes, and faders 1 to 8 follow "
			       "the scene in Program. Click a strip to change it."));
	REQUIRE(!eng.first_run_layout_applied);
	mfd_engine_apply_first_run_layout(&eng); /* what the UI thread does once OBS has finished loading */
	pump_ui();
	REQUIRE(eng.first_run_layout_applied && !eng.first_run_offer_dismissed);
	REQUIRE(eng.fader_slots[9].target_type == MFD_TARGET_AUDIO_VOLUME);
	REQUIRE(eng.fader_slots[0].target_type == MFD_TARGET_TBAR);
	REQUIRE(fr_text->text() ==
		QStringLiteral(
			"Set up for you: the crossfader switches scenes, faders 1 to 8 follow the scene in Program, and "
			"Master is the volume of Desktop Audio. Click a strip to change it."));
	REQUIRE(!fr_text->text().contains(QLatin1Char('?'))); /* a notice, not a question */
	REQUIRE(fr_yes->text() == QStringLiteral("OK"));
	REQUIRE(fr_custom->text() == QStringLiteral("Start empty"));
	REQUIRE(fr_custom->height() < fr_yes->height() || fr_custom->font().pixelSize() < fr_yes->font().pixelSize() ||
		fr_custom->fontInfo().pixelSize() < fr_yes->fontInfo().pixelSize()); /* the quiet one of the two */
	/* one bar at a time: the Stream Deck line and the Studio Mode bar wait for the notice to go */
	REQUIRE(sd_card->isHidden());
	REQUIRE(studio_bar->isHidden());
	mfd_engine_set_test_frontend_state(&eng, true, false, "", "Red", true);
	pump_ui();
	REQUIRE(!fr_banner->isHidden() && studio_bar->isHidden() && sd_card->isHidden());
	mfd_engine_set_test_frontend_state(&eng, true, true, "Blue", "Red", true);
	pump_ui();
	/* applying it a second time changes nothing (once per installation) */
	eng.fader_slots[9].target_type = MFD_TARGET_UNASSIGNED;
	mfd_engine_apply_first_run_layout(&eng);
	REQUIRE(eng.fader_slots[9].target_type == MFD_TARGET_UNASSIGNED);
	eng.first_run_layout_applied = false;
	mfd_engine_apply_first_run_layout(&eng);
	pump_ui();
	REQUIRE(eng.fader_slots[9].target_type == MFD_TARGET_AUDIO_VOLUME);

	auto *z1_name = must_find<QLabel>(dlg.get(), QStringLiteral("mfdControllerNameLabel"));
	auto *z1_status = must_find<QLabel>(dlg.get(), QStringLiteral("mfdControllerStatusLabel"));
	auto *z1_reconnect = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnReconnect"));
	REQUIRE(z1_name->text() == QStringLiteral("Controller: APC40 mkII"));
	REQUIRE(z1_status->text() == QStringLiteral("Connected"));
	REQUIRE(z1_reconnect->isHidden());

	capture_and_verify_png(dlg.get(), screenshot_dir, QStringLiteral("01-first-run-offer.png"));

	/* Update row in Settings window: outside one-bar chain, Download link, own-version hides, Advanced switch */
	{
		auto *upd_row = must_find<QWidget>(dlg.get(), QStringLiteral("mfdUpdateRow"));
		auto *upd_text = must_find<QLabel>(dlg.get(), QStringLiteral("mfdUpdateText"));
		auto *upd_btn = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdUpdateDownloadBtn"));
		auto *upd_chk = must_find<QCheckBox>(dlg.get(), QStringLiteral("mfdAdvUpdateCheck"));
		auto mark_dirty = [&eng]() {
			mfd_engine_lock(&eng);
			mfd_engine_mark_ui_dirty(&eng, false);
			mfd_engine_unlock(&eng);
			pump_ui();
		};
		mfd_updater_set_latest_for_test("99.0.0");
		mark_dirty();
		REQUIRE(!upd_row->isHidden() && !fr_banner->isHidden());
		REQUIRE(upd_text->text() == QStringLiteral("Midi Fadester 99.0.0 is out."));
		REQUIRE(upd_btn->text() == QStringLiteral("Download"));
		static QStringList upd_urls;
		upd_urls.clear();
		mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *url) {
			upd_urls << QString::fromUtf8(url);
			return true;
		});
		upd_btn->click();
		pump_ui();
		mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
		REQUIRE(upd_urls ==
			QStringList{QStringLiteral("https://github.com/jbrick2070/midi-fadester/releases/latest")});

		mfd_updater_set_latest_for_test("1.0.0");
		mark_dirty();
		REQUIRE(upd_row->isHidden());

		mfd_updater_set_latest_for_test("99.0.0");
		mark_dirty();
		REQUIRE(!upd_row->isHidden());
		REQUIRE(upd_chk->isChecked());
		upd_chk->setChecked(false);
		pump_ui();
		REQUIRE(!mfd_updater_enabled());
		REQUIRE(upd_row->isHidden());
		upd_chk->setChecked(true);
		pump_ui();
		REQUIRE(mfd_updater_enabled());
		REQUIRE(!upd_row->isHidden());

		mfd_updater_set_latest_for_test(nullptr);
		mark_dirty();
		REQUIRE(upd_row->isHidden());
	}

	/* [Start empty] asks first, names 18 strips, and Cancel keeps everything */
	g_confirm_seen = 0;
	answer_next_confirm(false);
	fr_custom->click();
	pump_ui();
	REQUIRE(g_confirm_seen == 1);
	REQUIRE(g_confirm_text.startsWith(QStringLiteral("Clear all 18 strips?")));
	REQUIRE(g_confirm_title == QStringLiteral("Midi Fadester ") + QString::fromUtf8(PLUGIN_VERSION) +
					   QString::fromUtf8(" \xE2\x80\x94 Start empty"));
	REQUIRE(!fr_banner->isHidden());
	REQUIRE(eng.fader_slots[0].target_type == MFD_TARGET_TBAR);
	REQUIRE(eng.fader_slots[9].target_type == MFD_TARGET_AUDIO_VOLUME);
	/* ... and confirmed: all 18 strips become Not used, the APC40 CCs remain bound and live */
	answer_next_confirm(true);
	fr_custom->click();
	pump_ui();
	REQUIRE(g_confirm_seen == 2);
	REQUIRE(fr_banner->isHidden());
	for (int i = 0; i < MFD_MAX_FADER_SLOTS; ++i) {
		auto *assign_lbl = must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_%1").arg(i));
		REQUIRE(assign_lbl->text() == QStringLiteral("Not used"));
		REQUIRE(eng.fader_slots[i].addr.type == MFD_MIDI_CC);
	}
	const int writes_before_unassigned = g_mock_tbar_set_writes + sg.total_opacity_writes + sg.total_volume_writes;
	push_midi_cc(&eng, 0, 15, 64); /* Crossfader CC 15 = 50% */
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	auto *bar0 = must_find<QWidget>(dlg.get(), QStringLiteral("mfdStripBar_0"));
	REQUIRE(bar0->property("barPercent").toInt() == 50);
	REQUIRE((g_mock_tbar_set_writes + sg.total_opacity_writes + sg.total_volume_writes) ==
		writes_before_unassigned);

	/* With the notice gone, the Stream Deck line shows: one quiet line with a link and a cross. It stays separate from
	 * MIDI controller selection. */
	auto *sd_title = must_find<QLabel>(dlg.get(), QStringLiteral("mfdStreamDeckCompanionTitle"));
	auto *sd_text = must_find<QLabel>(dlg.get(), QStringLiteral("mfdStreamDeckCompanionText"));
	auto *sd_learn = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnStreamDeckLearn"));
	auto *sd_dismiss = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnStreamDeckDismiss"));
	REQUIRE(!sd_card->isHidden());
	REQUIRE(sd_title->text() == QStringLiteral("Use a Stream Deck?"));
	REQUIRE(sd_text->text().contains(QStringLiteral("same Midi Fadester strips")));
	REQUIRE(sd_dismiss->text() == QString(QChar(0x00D7)));
	REQUIRE(sd_dismiss->accessibleName() == QStringLiteral("Hide"));
	REQUIRE(!sd_card->styleSheet().contains(QStringLiteral("#172554"))); /* no filled card */
	REQUIRE(sd_card->height() < fr_yes->sizeHint().height() + 24);
	/* Fadester Help's Stream Deck page in OBS's language (no OBS here: English), not the developers' GitHub page */
	REQUIRE(sd_learn->property("destinationUrl").toString() ==
		QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/en/stream-deck.html"));
	/* a Stream Deck (or OpenDeck) with Fadester for OBS connected: no "Use a Stream Deck?"; back when its hello
	 * ends */
	{
		struct mfd_presence_request hello = {};
		hello.app = MFD_PRESENCE_OPENDECK;
		hello.ttl_ms = 30000;
		mfd_engine_note_presence(&eng, &hello);
		pump_ui();
		REQUIRE(sd_card->isHidden());
		mfd_engine_lock(&eng);
		mfd_presence_init(&eng.presence);
		mfd_engine_unlock(&eng);
		mfd_engine_tick(&eng, 0.016f);
		pump_ui();
		REQUIRE(!sd_card->isHidden());
		/* the Stream Deck app hides it the same way */
		hello.app = MFD_PRESENCE_STREAMDECK;
		mfd_engine_note_presence(&eng, &hello);
		pump_ui();
		REQUIRE(sd_card->isHidden());
		mfd_engine_lock(&eng);
		mfd_presence_init(&eng.presence);
		mfd_engine_unlock(&eng);
		mfd_engine_tick(&eng, 0.016f);
		pump_ui();
		REQUIRE(!sd_card->isHidden());
		/* Fadester Companion alone does not hide it: it is not a Stream Deck */
		hello.app = MFD_PRESENCE_COMPANION;
		mfd_engine_note_presence(&eng, &hello);
		pump_ui();
		REQUIRE(!sd_card->isHidden());
		mfd_engine_lock(&eng);
		mfd_presence_init(&eng.presence);
		mfd_engine_unlock(&eng);
		mfd_engine_tick(&eng, 0.016f);
		pump_ui();
	}

	/* Help one click away (owner rule), at the top right on both tabs: Midi Fadester's page of Fadester Help in
	 * OBS's language; when no browser opens, a box gives the address */
	{
		auto *help = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnHelp"));
		auto *tabs_widget = must_find<QTabWidget>(dlg.get(), QStringLiteral("mfdMainTabs"));
		REQUIRE(tabs_widget->cornerWidget(Qt::TopRightCorner) == help && help->isVisible());
		REQUIRE(help->text() == QStringLiteral("Help"));
		REQUIRE(help->property("destinationUrl").toString() ==
			QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/en/midi.html"));
		static QStringList help_opened;
		static bool help_browser_opens = true;
		help_opened.clear();
		mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *url) {
			help_opened.append(QString::fromUtf8(url));
			return help_browser_opens;
		});
		help->click();
		pump_ui();
		REQUIRE(help_opened == QStringList{QStringLiteral(
					       "https://jbrick2070.github.io/streamdeck-fadester/help/en/midi.html")});
		/* the Learn link goes the same way */
		sd_learn->click();
		pump_ui();
		REQUIRE(help_opened.size() == 2 &&
			help_opened.back() ==
				QStringLiteral(
					"https://jbrick2070.github.io/streamdeck-fadester/help/en/stream-deck.html"));
		/* the Strips tab's Fadester for OBS... button opens the same Stream Deck page */
		must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnStreamDeckCompanion"))->click();
		pump_ui();
		REQUIRE(help_opened.size() == 3 &&
			help_opened.back() ==
				QStringLiteral(
					"https://jbrick2070.github.io/streamdeck-fadester/help/en/stream-deck.html"));
		/* no browser: the box names the page, and closes */
		help_browser_opens = false;
		close_next_help_box();
		help->click();
		pump_ui();
		REQUIRE(g_help_box_text ==
			QStringLiteral("No web browser opened. The help is at "
				       "https://jbrick2070.github.io/streamdeck-fadester/help/en/midi.html"));
		/* over the settings window, titled like its windows, the address plain text that can be selected */
		REQUIRE(g_help_box_parent == dlg.get());
		REQUIRE(g_help_box_title == QStringLiteral("Midi Fadester ") + QString::fromUtf8(PLUGIN_VERSION) +
						    QString::fromUtf8(" \xE2\x80\x94 Help"));
		REQUIRE(g_help_box_selectable && g_help_box_plain);
		help_browser_opens = true;
		mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
	}
	sd_dismiss->click();
	pump_ui();
	REQUIRE(sd_card->isHidden());
	REQUIRE(eng.stream_deck_companion_dismissed);

	/* A new first run: the defaults, the layout applied, and [OK] only takes the notice away: no strip changes */
	mfd_engine_lock(&eng);
	mfd_engine_load_apc40_defaults(&eng);
	eng.first_run_offer_dismissed = false;
	eng.first_run_layout_applied = false;
	mfd_engine_mark_ui_dirty(&eng, true);
	mfd_engine_unlock(&eng);
	mfd_engine_apply_first_run_layout(&eng);
	pump_ui();
	REQUIRE(!fr_banner->isHidden());
	REQUIRE(fr_text->text().contains(QStringLiteral("Master is the volume of Desktop Audio")));
	const uint64_t rev9_before_ok = eng.slot_config_rev[9];

	fr_yes->click();
	pump_ui();
	REQUIRE(fr_banner->isHidden());
	REQUIRE(eng.first_run_offer_dismissed);
	REQUIRE(eng.slot_config_rev[9] == rev9_before_ok);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_0"))->text() ==
		QStringLiteral("Switches scenes (T-bar)"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_0"))->text() == QStringLiteral("Ready"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_9"))->text() ==
		QStringLiteral("Volume: Desktop Audio"));

	/* --- 1b. A desk with no ready layout on another desk's layout: a blue bar says how to Learn; OK hides it --- */
	auto *nl_banner = must_find<QWidget>(dlg.get(), QStringLiteral("mfdNoLayoutBanner"));
	auto *nl_text = must_find<QLabel>(dlg.get(), QStringLiteral("mfdNoLayoutText"));
	auto *nl_ok = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdNoLayoutOkBtn"));
	REQUIRE(nl_banner->isHidden()); /* the APC40 mkII has its own layout */
	auto set_opened_desk = [&eng](const char *name) {
		mfd_engine_lock(&eng);
		std::snprintf(eng.midi_dev.opened_name, sizeof(eng.midi_dev.opened_name), "%s", name);
		mfd_engine_mark_ui_dirty(&eng, true);
		mfd_engine_unlock(&eng);
		pump_ui();
	};
	set_opened_desk("USB MIDI Keys");
	REQUIRE(!nl_banner->isHidden());
	REQUIRE(nl_text->text() ==
		QStringLiteral("No ready layout for USB MIDI Keys. Click Set up under a strip and move the control "
			       "you want."));
	nl_ok->click();
	pump_ui();
	REQUIRE(nl_banner->isHidden());
	set_opened_desk("USB MIDI Keys");
	REQUIRE(nl_banner->isHidden()); /* stays hidden for that desk while the window is open */
	set_opened_desk("Another MIDI Desk");
	REQUIRE(!nl_banner->isHidden());
	REQUIRE(nl_text->text().contains(QStringLiteral("Another MIDI Desk")));
	set_opened_desk("APC40 mkII");
	REQUIRE(nl_banner->isHidden());

	/* --- 2. Studio Mode Off & One-Click Recovery --- */
	mfd_engine_set_test_frontend_state(&eng, true, false, "", "Red", true);
	pump_ui();

	auto *studio_banner = must_find<QWidget>(dlg.get(), QStringLiteral("mfdStudioNote"));
	auto *strip0_status = must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_0"));
	auto *strip0_action = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdStripActionBtn_0"));
	auto *z3_label = must_find<QLabel>(dlg.get(), QStringLiteral("mfdZone3StatusLabel"));
	REQUIRE(!studio_banner->isHidden());
	REQUIRE(!strip0_status->isHidden());
	REQUIRE(strip0_status->text() == QStringLiteral("Studio Mode is off."));
	REQUIRE(strip0_action->text() == QStringLiteral("Turn on Studio Mode"));
	REQUIRE(z3_label->text().startsWith(QStringLiteral("Studio Mode off")));

	/* Moving physical crossfader while Studio Mode is off updates bar to 63% with zero T-bar writes */
	const int tbar_writes_before = g_mock_tbar_set_writes;
	push_midi_cc(&eng, 0, 15, 80); /* 80 / 127 = 63% */
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	REQUIRE(bar0->property("barPercent").toInt() == 63);
	REQUIRE(g_mock_tbar_set_writes == tbar_writes_before);

	capture_and_verify_png(dlg.get(), screenshot_dir, QStringLiteral("02-studio-mode-off.png"));

	/* Click Crossfader's [Turn on Studio Mode] button */
	REQUIRE(!eng.studio_mode_override); /* off until the button is pressed */
	strip0_action->click();
	/* H-10: the click itself must have asked OBS for Studio Mode (the stand-in records the request in the engine),
	 * before the test plays OBS's answer below */
	REQUIRE(eng.studio_mode_override_set && eng.studio_mode_override);
	mfd_engine_set_test_frontend_state(&eng, true, true, "Blue", "Red", true);
	pump_ui();
	REQUIRE(studio_banner->isHidden());
	REQUIRE(strip0_status->isHidden());
	REQUIRE(strip0_action->text() == QStringLiteral("Set up"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_0"))->text() == QStringLiteral("Ready"));

	/* --- 3. Active Strips Across All Modes + Throwing & [Finish now] --- */
	{
		/* Strip 1: Mix two layers (Color & Color 2 in Red) */
		struct mfd_slot_config_edit e1 {};
		e1.enabled = true;
		e1.target_type = MFD_TARGET_TWO_SOURCE_MIX;
		e1.preserve_scene = false;
		std::snprintf(e1.scene_name, sizeof(e1.scene_name), "Red");
		std::snprintf(e1.source_a_name, sizeof(e1.source_a_name), "Color");
		std::snprintf(e1.source_b_name, sizeof(e1.source_b_name), "Color 2");
		e1.curve = MFD_CURVE_DIP_FREE;
		mfd_engine_update_slot_config(&eng, 1, &e1);

		/* Strip 2: Show or hide a layer (Cam in Blue) */
		struct mfd_slot_config_edit e2 {};
		e2.enabled = true;
		e2.target_type = MFD_TARGET_SINGLE_LAYER;
		e2.preserve_scene = false;
		std::snprintf(e2.scene_name, sizeof(e2.scene_name), "Blue");
		std::snprintf(e2.source_a_name, sizeof(e2.source_a_name), "Cam");
		mfd_engine_update_slot_config(&eng, 2, &e2);

		/* Strip 3: Volume (Mic/Aux) */
		struct mfd_slot_config_edit e3 {};
		e3.enabled = true;
		e3.target_type = MFD_TARGET_AUDIO_VOLUME;
		std::snprintf(e3.source_a_name, sizeof(e3.source_a_name), "Mic/Aux");
		mfd_engine_update_slot_config(&eng, 3, &e3);
	}

	/* Drive live MIDI into strips 0, 1, 2, 3, and 9 (crossing initial Soft Takeover targets first) */
	/* Color 2 lies above Color, so the mix strip starts at 100 % (B-06). This walk-through starts it from 0 %. */
	REQUIRE(std::fabs(eng.fader_slots[1].last_applied_val - 1.0f) < 1e-6f);
	mfd_smoother_reset(&eng.fader_slots[1].smoother, 0.0f);
	mfd_takeover_init(&eng.fader_slots[1].takeover, 0.0f, MFD_DEFAULT_PICKUP_THRESHOLD, false);
	mfd_takeover_set_two_rail_mode(&eng.fader_slots[1].takeover, true);
	eng.fader_slots[1].last_applied_val = 0.0f;
	push_midi_cc(&eng, 0, 7, 0);    /* Strip 1 pickup at 0% */
	push_midi_cc(&eng, 0, 7, 61);   /* Strip 1 (Ch 1 CC 7): 48% */
	push_midi_cc(&eng, 1, 7, 127);  /* Strip 2 pickup at 100% */
	push_midi_cc(&eng, 1, 7, 95);   /* Strip 2 (Ch 2 CC 7): 75% */
	push_midi_cc(&eng, 2, 7, 127);  /* Strip 3 pickup at 100% */
	push_midi_cc(&eng, 2, 7, 101);  /* Strip 3 (Ch 3 CC 7): 80% -> -6.0 dB */
	push_midi_cc(&eng, 0, 14, 127); /* Master (Ch 1 CC 14): 100% -> 0.0 dB */
	push_midi_cc(&eng, 0, 15, 0);   /* Crossfader origin */
	mfd_engine_tick(&eng, 0.016f);
	push_midi_cc(&eng, 0, 15, 83); /* Crossfader throwing 63% after 6% start-band rescale */
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();

	auto *strip0_finish = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdStripFinishBtn_0"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_0"))->text() ==
		QStringLiteral("Throwing 63%"));
	REQUIRE(!strip0_finish->isHidden());
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_1"))->text() ==
		QStringLiteral("Mixes Color and Color 2 in Red"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_1"))->text() ==
		QStringLiteral("Color 100%, Color 2 48%"));
	/* F-10: a label that carries scene and source names shows them as plain text, and a tooltip built from a name
	 * that looks like a tag is shown letter for letter */
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_1"))->textFormat() == Qt::PlainText);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_1"))->textFormat() == Qt::PlainText);
	REQUIRE(mfdPlainTip(QStringLiteral("Cam 1")) == QStringLiteral("Cam 1"));
	REQUIRE(mfdPlainTip(QStringLiteral("Shows <b>Cam</b>")) ==
		QStringLiteral("<qt>Shows &lt;b&gt;Cam&lt;/b&gt;</qt>"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_2"))->text() ==
		QStringLiteral("Shows or hides Cam in Blue"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_2"))->text() ==
		QStringLiteral("Cam 75% visible"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_3"))->text() ==
		QStringLiteral("Volume: Mic/Aux"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_3"))->text() == QStringLiteral("-6.0 dB"));
	REQUIRE(z3_label->text().contains(QStringLiteral("Preview: Blue \u2192 Program: Red")));
	REQUIRE(z3_label->text().contains(QStringLiteral("Last move: Crossfader")));

	capture_and_verify_png(dlg.get(), screenshot_dir, QStringLiteral("03-strips-throwing-and-active.png"));

	/* Click [Finish now] on Crossfader -> completes throw and parks ("At end.") */
	strip0_finish->click();
	pump_ui();
	REQUIRE(strip0_finish->isHidden());
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_0"))->text() == QStringLiteral("At end."));

	/* --- 4. Pickup Pending Arrows + All Red Precondition Sentences + Controller Busy --- */
	{
		/* Put Strip 1 into pickup waiting towards 12% while physical fader is at 48% */
		char err_tmp[128] = {0};
		REQUIRE(mfd_engine_set_slot_value(&eng, 1, 0.12f, false, "api", err_tmp, sizeof(err_tmp)));

		/* Strip 4: Mix two layers in Red, then remove Color 2 from Red */
		struct mfd_slot_config_edit e4 {};
		e4.enabled = true;
		e4.target_type = MFD_TARGET_TWO_SOURCE_MIX;
		e4.preserve_scene = false;
		std::snprintf(e4.scene_name, sizeof(e4.scene_name), "Red");
		std::snprintf(e4.source_a_name, sizeof(e4.source_a_name), "Color");
		std::snprintf(e4.source_b_name, sizeof(e4.source_b_name), "Color 2");
		mfd_engine_update_slot_config(&eng, 4, &e4);

		/* Strip 5: Show or hide Cam in OldScene, then delete OldScene */
		struct mfd_slot_config_edit e5 {};
		e5.enabled = true;
		e5.target_type = MFD_TARGET_SINGLE_LAYER;
		e5.preserve_scene = false;
		std::snprintf(e5.scene_name, sizeof(e5.scene_name), "OldScene");
		std::snprintf(e5.source_a_name, sizeof(e5.source_a_name), "Cam");
		mfd_engine_update_slot_config(&eng, 5, &e5);

		/* Strip 6: Volume on Guest Mic, then delete Guest Mic */
		struct mfd_slot_config_edit e6 {};
		e6.enabled = true;
		e6.target_type = MFD_TARGET_AUDIO_VOLUME;
		std::snprintf(e6.source_a_name, sizeof(e6.source_a_name), "Guest Mic");
		mfd_engine_update_slot_config(&eng, 6, &e6);

		/* Strip 7: Volume on Title Card (has no audio) */
		struct mfd_slot_config_edit e7 {};
		e7.enabled = true;
		e7.target_type = MFD_TARGET_AUDIO_VOLUME;
		std::snprintf(e7.source_a_name, sizeof(e7.source_a_name), "Title Card");
		mfd_engine_update_slot_config(&eng, 7, &e7);

		fake_sg_scene_remove_item(&sg, "Red", "Color 2");
		fake_sg_remove_scene(&sg, "OldScene");
		fake_sg_remove_source(&sg, "Guest Mic");

		mfd_engine_lock(&eng);
		eng.midi_dev.is_open = false;
		eng.midi_dev.error_kind = MFD_WINMM_ERR_BUSY_ALLOCATED;
		std::snprintf(eng.midi_dev.error_device_name, sizeof(eng.midi_dev.error_device_name), "APC40 mkII");
		std::snprintf(eng.midi_dev.last_error, sizeof(eng.midi_dev.last_error),
			      "MIDI port 'APC40 mkII' is busy (MMSYSERR_ALLOCATED).");
		mfd_engine_reevaluate_slots(&eng, true);
		mfd_engine_unlock(&eng);
		pump_ui();
	}

	REQUIRE(z1_status->text() ==
		QStringLiteral("Another program has the APC40 mkII open. Close it, then press Reconnect."));
	REQUIRE(!z1_reconnect->isHidden());
	/* the Advanced tab says it once, beside the port list, in the same words and with no WinMM code */
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvConnLabel"))->text() == z1_status->text());
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvErrorBanner"))->isHidden());

	{
		/* onboarding v2, decision 6: the Strips tab, the Advanced tab and the controller window follow the dock's
		 * rule for any controller or none, presence included */
		auto *adv_reconnect = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvReconnectBtn"));
		auto *adv_conn = must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvConnLabel"));
		REQUIRE(!adv_reconnect->isHidden()); /* the busy port above */
		char was_cfg[sizeof(eng.configured_device_name)];
		std::memcpy(was_cfg, eng.configured_device_name, sizeof(was_cfg));
		const bool was_chosen = eng.layout_chosen;
		const enum mfd_winmm_error_kind was_kind = eng.midi_dev.error_kind;
		auto apply = [&](void (*change)(struct mfd_engine *)) {
			mfd_engine_lock(&eng);
			change(&eng);
			mfd_engine_reevaluate_slots(&eng, true);
			mfd_engine_unlock(&eng);
			pump_ui();
		};
		auto svg_text = [&]() {
			auto snap = std::make_unique<struct mfd_ui_snapshot>();
			mfd_engine_get_ui_snapshot(&eng, snap.get());
			return QString::fromUtf8(mfd_make_controller_desk_svg(*snap));
		};
		/* nothing chosen, nothing used: neutral everywhere, no Reconnect */
		apply([](struct mfd_engine *e) {
			e->configured_device_name[0] = '\0';
			e->last_device_name[0] = '\0';
			e->layout_chosen = false;
			mfd_presence_init(&e->presence);
			e->midi_dev.error_kind = MFD_WINMM_ERR_NO_DEVICES;
			e->midi_dev.error_device_name[0] = '\0';
			e->midi_dev.last_error[0] = '\0';
		});
		REQUIRE(z1_status->text() == QStringLiteral("No MIDI controller selected"));
		REQUIRE(z1_reconnect->isHidden() && adv_reconnect->isHidden());
		REQUIRE(adv_conn->text() == QStringLiteral("No MIDI controller selected"));
		REQUIRE(!adv_conn->styleSheet().contains(QStringLiteral("#fcd34d")));
		REQUIRE(svg_text().contains(QStringLiteral("No MIDI controller selected")) &&
			svg_text().contains(QStringLiteral("#64748b")));
		/* a port used before while a Stream Deck is connected: grey, its name, Reconnect kept; the presence
		 * arrival alone repaints the window */
		apply([](struct mfd_engine *e) {
			std::snprintf(e->last_device_name, sizeof(e->last_device_name), "nanoKONTROL2");
		});
		REQUIRE(z1_status->text() ==
			QStringLiteral("nanoKONTROL2 not found. Plug it in, then press Reconnect."));
		struct mfd_presence_request hello = {};
		hello.app = MFD_PRESENCE_STREAMDECK;
		hello.ttl_ms = 30000;
		mfd_engine_note_presence(&eng, &hello);
		pump_ui();
		REQUIRE(z1_status->text() == QStringLiteral("nanoKONTROL2 not connected"));
		/* the Strips tab's Reconnect is quiet too, as on the dock: never a red button beside a grey line */
		REQUIRE(!z1_reconnect->styleSheet().contains(QStringLiteral("#b91c1c")));
		REQUIRE(!z1_reconnect->isHidden() && !adv_reconnect->isHidden());
		REQUIRE(adv_conn->text() == QStringLiteral("nanoKONTROL2 not connected"));
		REQUIRE(!adv_conn->styleSheet().contains(QStringLiteral("#fcd34d")));
		REQUIRE(svg_text().contains(QStringLiteral("nanoKONTROL2 not connected")));
		/* ... and when its hello runs out, the warning is back (the video tick notices) */
		mfd_engine_lock(&eng);
		eng.presence.apps[MFD_PRESENCE_STREAMDECK].seen = false;
		mfd_engine_unlock(&eng);
		mfd_engine_tick(&eng, 0.016f);
		pump_ui();
		REQUIRE(z1_status->text() ==
			QStringLiteral("nanoKONTROL2 not found. Plug it in, then press Reconnect."));
		REQUIRE(adv_conn->styleSheet().contains(QStringLiteral("#fcd34d")));
		REQUIRE(z1_reconnect->styleSheet().contains(QStringLiteral("#b91c1c"))); /* red again: a warning */
		/* connected: no Reconnect on either tab */
		apply([](struct mfd_engine *e) {
			e->midi_dev.is_open = true;
			e->midi_dev.error_kind = MFD_WINMM_OK;
		});
		REQUIRE(z1_reconnect->isHidden() && adv_reconnect->isHidden());
		apply([](struct mfd_engine *e) { e->midi_dev.is_open = false; });
		std::memcpy(eng.configured_device_name, was_cfg, sizeof(was_cfg));
		eng.layout_chosen = was_chosen;
		eng.last_device_name[0] = '\0';
		mfd_presence_init(&eng.presence);
		eng.midi_dev.error_kind = was_kind;
		std::snprintf(eng.midi_dev.error_device_name, sizeof(eng.midi_dev.error_device_name), "APC40 mkII");
		std::snprintf(eng.midi_dev.last_error, sizeof(eng.midi_dev.last_error),
			      "MIDI port 'APC40 mkII' is busy (MMSYSERR_ALLOCATED).");
		apply([](struct mfd_engine *) {});
		REQUIRE(z1_status->text() ==
			QStringLiteral("Another program has the APC40 mkII open. Close it, then press Reconnect."));
	}

	auto *bar1 = must_find<QWidget>(dlg.get(), QStringLiteral("mfdStripBar_1"));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_1"))->text() ==
		QStringLiteral("Color 2 is no longer in scene Red."));
	/* Restore Color 2 briefly to verify Strip 1's pickup sentence while Strips 5, 6, 7 stay red */
	fake_sg_scene_add_item(&sg, "Red", "Color 2");
	mfd_engine_reevaluate_slots(&eng, true);
	pump_ui();
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_1"))->text() ==
		QStringLiteral("Move the fader down to 12% to start."));
	REQUIRE(bar1->property("showingPickup").toBool());
	REQUIRE(bar1->property("arrowGlyph").toString() == QStringLiteral("\u2193"));

	/* Remove Color 2 from Red exclusively for Strip 4 by pinning Strip 1 to Blue */
	{
		struct mfd_slot_config_edit e1b {};
		e1b.enabled = true;
		e1b.target_type = MFD_TARGET_TWO_SOURCE_MIX;
		e1b.preserve_scene = false;
		std::snprintf(e1b.scene_name, sizeof(e1b.scene_name), "Blue");
		std::snprintf(e1b.source_a_name, sizeof(e1b.source_a_name), "Cam");
		std::snprintf(e1b.source_b_name, sizeof(e1b.source_b_name), "Color 2");
		mfd_engine_update_slot_config(&eng, 1, &e1b);
		push_midi_cc(&eng, 0, 7, 0);
		push_midi_cc(&eng, 0, 7, 61);
		mfd_engine_tick(&eng, 0.016f);
		char err_tmp[128] = {0};
		REQUIRE(mfd_engine_set_slot_value(&eng, 1, 0.12f, false, "api", err_tmp, sizeof(err_tmp)));
		fake_sg_scene_remove_item(&sg, "Red", "Color 2");
		mfd_engine_reevaluate_slots(&eng, true);
		pump_ui();
	}

	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_1"))->text() ==
		QStringLiteral("Move the fader down to 12% to start."));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_4"))->text() ==
		QStringLiteral("Color 2 is no longer in scene Red."));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_5"))->text() ==
		QStringLiteral("Scene OldScene was deleted."));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_6"))->text() ==
		QStringLiteral("Guest Mic was deleted. Click Set up to choose another."));
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_7"))->text() ==
		QStringLiteral("Title Card has no audio."));

	capture_and_verify_png(dlg.get(), screenshot_dir, QStringLiteral("04-pickup-pending-and-errors.png"));

	/* Restore clean controller state and Red scene items, clear strips 4..7 */
	fake_sg_scene_add_item(&sg, "Red", "Color 2");
	for (int sidx = 4; sidx <= 7; ++sidx) {
		mfd_engine_unassign_slot_preserve_addr(&eng, sidx);
	}
	mfd_engine_lock(&eng);
	eng.midi_dev.is_open = true;
	eng.midi_dev.error_kind = MFD_WINMM_OK;
	eng.midi_dev.error_device_name[0] = '\0';
	eng.midi_dev.last_error[0] = '\0';
	mfd_engine_reevaluate_slots(&eng, true);
	mfd_engine_unlock(&eng);
	pump_ui();

	/* --- 5. Modeless 3-Step Set up Sheet: Cards, Pickers, Warnings, Live Meter, Bounce-Back & Conflict --- */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdStripActionBtn_1"))->click();
	pump_ui();

	auto *sheet = must_find<QDialog>(dlg.get(), QStringLiteral("mfdSetupSheet"));
	REQUIRE(sheet->windowTitle() == QStringLiteral("Midi Fadester ") + QString::fromUtf8(PLUGIN_VERSION) +
						QString::fromUtf8(" \xE2\x80\x94 Set up strip"));
	auto *stack = must_find<QStackedWidget>(sheet, QStringLiteral("mfdSetupStack"));
	REQUIRE(!sheet->isHidden());
	REQUIRE(stack->currentIndex() == 0);

	capture_and_verify_png(sheet, screenshot_dir, QStringLiteral("05-setup-step1-cards.png"));

	/* Click "Mix two layers" card -> Step 2 */
	must_find<QPushButton>(sheet, QStringLiteral("mfdCardMixTwoLayers"))->click();
	pump_ui();
	REQUIRE(stack->currentIndex() == 1);

	auto *combo_scene = must_find<QComboBox>(sheet, QStringLiteral("mfdComboScene"));
	auto *combo_left = must_find<QComboBox>(sheet, QStringLiteral("mfdComboLeft"));
	auto *combo_right = must_find<QComboBox>(sheet, QStringLiteral("mfdComboRight"));
	auto *same_refusal = must_find<QLabel>(sheet, QStringLiteral("mfdSameLayerRefusal"));
	auto *live_note = must_find<QLabel>(sheet, QStringLiteral("mfdLiveSceneNote"));
	auto *shared_note = must_find<QLabel>(sheet, QStringLiteral("mfdSharedLayerNote"));
	auto *btn_next = must_find<QPushButton>(sheet, QStringLiteral("mfdSetupNextBtn"));

	/* 1-layer scene SoloScene MUST be filtered out of Mix two layers */
	REQUIRE(combo_scene->findData(QStringLiteral("SoloScene")) == -1);
	const int red_idx = combo_scene->findData(QStringLiteral("Red"));
	REQUIRE(red_idx >= 0);
	combo_scene->setCurrentIndex(red_idx);
	pump_ui();

	/* Select same layer on Left and Right -> inline refusal + Next disabled */
	combo_left->setCurrentIndex(combo_left->findData(QStringLiteral("Color 2")));
	combo_right->setCurrentIndex(combo_right->findData(QStringLiteral("Color 2")));
	pump_ui();
	REQUIRE(!same_refusal->isHidden());
	REQUIRE(same_refusal->text() == QStringLiteral("Left and Right cannot be the same layer."));
	REQUIRE(!btn_next->isEnabled());

	/* Select Color and Color 2 -> refusal hides, live note & shared-layer note appear, Next enabled */
	combo_left->setCurrentIndex(combo_left->findData(QStringLiteral("Color")));
	combo_right->setCurrentIndex(combo_right->findData(QStringLiteral("Color 2")));
	pump_ui();
	REQUIRE(same_refusal->isHidden());
	REQUIRE(live_note->text() == QStringLiteral("You will see this when scene Red is in Program."));
	REQUIRE(!shared_note->isHidden());
	REQUIRE(shared_note->text() == QStringLiteral("Color 2 is also in scene Blue; it will fade there too."));
	REQUIRE(btn_next->isEnabled());

	capture_and_verify_png(sheet, screenshot_dir, QStringLiteral("06-setup-step2-pickers.png"));

	/* Advance to Step 3 ("Try it.") */
	btn_next->click();
	pump_ui();
	REQUIRE(stack->currentIndex() == 2);

	auto *fin_lbl = must_find<QLabel>(sheet, QStringLiteral("mfdFinishedSentence"));
	auto *cand_meter = must_find<QProgressBar>(sheet, QStringLiteral("mfdCandidateMeter"));
	auto *btn_learn = must_find<QPushButton>(sheet, QStringLiteral("mfdSetupLearnBtn"));
	auto *collision_lbl = must_find<QLabel>(sheet, QStringLiteral("mfdCollisionNotice"));
	auto *err_banner = must_find<QLabel>(sheet, QStringLiteral("mfdSetupErrorBanner"));
	auto *btn_done = must_find<QPushButton>(sheet, QStringLiteral("mfdSetupDoneBtn"));

	REQUIRE(fin_lbl->text() == QStringLiteral("1 mixes Color and Color 2 in scene Red"));

	/* Move physical fader 1 -> candidate meter updates to 75% while live opacity writes stay frozen */
	const int op_writes_during_setup = sg.total_opacity_writes;
	push_midi_cc(&eng, 0, 7, 95); /* 95 / 127 = 75% */
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	REQUIRE(cand_meter->value() == 75);
	REQUIRE(cand_meter->format().contains(QStringLiteral("75%")));
	REQUIRE(sg.total_opacity_writes == op_writes_during_setup);

	/* Learn Strip 2's hardware CC -> shows collision notice naming strip 2 */
	btn_learn->click();
	pump_ui();
	push_midi_cc(&eng, 1, 7, 80); /* Ch 2 CC 7 belongs to strip 2 */
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	REQUIRE(!collision_lbl->isHidden());
	REQUIRE(collision_lbl->text() ==
		QStringLiteral("Currently assigned to strip 2. Pressing Done will move it to this strip."));

	capture_and_verify_png(sheet, screenshot_dir, QStringLiteral("07-setup-step3-try-it.png"));

	/* Learn back Strip 1's own CC (Ch 1 CC 7) so Strip 2 is not displaced */
	btn_learn->click();
	pump_ui();
	push_midi_cc(&eng, 0, 7, 95);
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	REQUIRE(collision_lbl->isHidden());

	/* Mid-dialog invalidation: remove Color 2 from Red and click Done -> bounces back to Step 2 with error */
	fake_sg_scene_remove_item(&sg, "Red", "Color 2");
	btn_done->click();
	pump_ui();
	REQUIRE(!sheet->isHidden());
	REQUIRE(stack->currentIndex() == 1);
	REQUIRE(!err_banner->isHidden());
	REQUIRE(err_banner->text() == QStringLiteral("Color 2 is no longer in scene Red."));

	/* Restore Color 2 into Red, re-pick Red / Color / Color 2, go back to Step 3 */
	fake_sg_scene_add_item(&sg, "Red", "Color 2");
	mfd_engine_reevaluate_slots(&eng, true);
	pump_ui();
	combo_scene->setCurrentIndex(combo_scene->findData(QStringLiteral("Red")));
	combo_left->setCurrentIndex(combo_left->findData(QStringLiteral("Color")));
	combo_right->setCurrentIndex(combo_right->findData(QStringLiteral("Color 2")));
	pump_ui();
	btn_next->click();
	pump_ui();
	REQUIRE(stack->currentIndex() == 2);

	/* Simulate concurrent external edit (bumps slot_config_rev[1]) -> first Done warns, second Done commits */
	mfd_engine_set_slot_label(&eng, 1, "Fader 1");
	pump_ui();
	btn_done->click();
	pump_ui();
	REQUIRE(!sheet->isHidden());
	REQUIRE(!err_banner->isHidden());
	REQUIRE(err_banner->text().contains(QStringLiteral("changed from somewhere else")));

	btn_done->click();
	pump_ui();
	REQUIRE(sheet->isHidden());
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_1"))->text() ==
		QStringLiteral("Mixes Color and Color 2 in Red"));

	/* --- 6. [Show controller] Live SVG Desk Map --- */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnShowController"))->click();
	pump_ui();
	auto *svg_dlg = must_find<QDialog>(dlg.get(), QStringLiteral("mfdControllerSvgDialog"));
	REQUIRE(!svg_dlg->isHidden());
	auto *svg_canvas =
		static_cast<MfdSvgCanvas *>(must_find<QWidget>(svg_dlg, QStringLiteral("mfdControllerSvgCanvas")));
	REQUIRE(svg_canvas != nullptr);
	REQUIRE(svg_canvas->is_valid());
	{
		struct mfd_ui_snapshot svg_snap {};
		mfd_engine_get_ui_snapshot(&eng, &svg_snap);
		const QByteArray desk_xml = mfd_make_apc40_desk_svg(svg_snap);
		REQUIRE(desk_xml.contains("Pads: see the Fadester Desk dock."));
		REQUIRE(!desk_xml.contains("for desk orientation")); /* U1-22: the pads do a great deal */
		REQUIRE(desk_xml.contains("Scene pads"));
	}

	/* U1-23: every window shows the version; the main dialog's title holds no commit or build time */
	{
		const QString version = QString::fromUtf8(PLUGIN_VERSION);
		REQUIRE(dlg->windowTitle() == QStringLiteral("Midi Fadester ") + version);
		REQUIRE(svg_dlg->windowTitle() ==
			QStringLiteral("Midi Fadester ") + version + QString::fromUtf8(" \xE2\x80\x94 Controller"));
		auto *about = must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvAbout"));
		REQUIRE(about->text().contains(version));
		REQUIRE(about->text().contains(QString::fromUtf8(PLUGIN_GIT_COMMIT)));
		/* U1-01: the way to the show screen is on the first tab, beside Show controller, not on Advanced */
		auto *show_desk = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnShowDesk"));
		REQUIRE(show_desk->text() == QStringLiteral("Show Fadester Desk"));
		REQUIRE(show_desk->parentWidget() ==
			must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnShowController"))->parentWidget());
		REQUIRE(dlg->findChild<QPushButton *>(QStringLiteral("mfdAdvShowDesk")) == nullptr);
	}

	capture_and_verify_png(svg_dlg, screenshot_dir, QStringLiteral("08-show-controller-svg.png"));
	svg_dlg->close();
	pump_ui();

	/* --- 7. Advanced Tab Round-Trip Synchronization --- */
	auto *tabs = must_find<QTabWidget>(dlg.get(), QStringLiteral("mfdMainTabs"));
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnOpenAdvanced"))->click();
	pump_ui();
	REQUIRE(tabs->currentIndex() == 1);

	auto *table = must_find<QTableWidget>(dlg.get(), QStringLiteral("mfdAdvancedTable"));
	auto *stream_deck_companion = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnStreamDeckCompanion"));
	REQUIRE(stream_deck_companion->text() == QStringLiteral("Fadester for OBS..."));
	REQUIRE(stream_deck_companion->toolTip() ==
		QStringLiteral("Learn about Fadester for OBS, the optional plugin for Stream Deck and OpenDeck."));
	REQUIRE(stream_deck_companion->property("destinationUrl").toString() ==
		QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/en/stream-deck.html"));
	/* Help on this tab too */
	REQUIRE(must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnHelp"))->isVisible());
	/* U1-17: the table is a map with one way in. Seven columns; the job is the strip's own sentence; no list, no
	 * Finish now, no Refresh Sources and no help box on this tab. */
	REQUIRE(table->columnCount() == 7);
	REQUIRE(table->horizontalHeaderItem(0)->text() == QStringLiteral("On"));
	REQUIRE(table->horizontalHeaderItem(1)->text() == QStringLiteral("Strip"));
	REQUIRE(table->horizontalHeaderItem(2)->text() == QStringLiteral("MIDI Control"));
	REQUIRE(table->horizontalHeaderItem(3)->text() == QStringLiteral("Reverse"));
	REQUIRE(table->horizontalHeaderItem(4)->text() == QStringLiteral("What it does"));
	REQUIRE(table->horizontalHeaderItem(5)->text() == QStringLiteral("Output"));
	REQUIRE(table->horizontalHeaderItem(6)->text().isEmpty());
	REQUIRE(table->findChildren<QComboBox *>().isEmpty());
	REQUIRE(dlg->findChild<QLabel *>(QStringLiteral("mfdAdvHelpLabel")) == nullptr);
	REQUIRE(dlg->findChild<QPushButton *>(QStringLiteral("mfdAdvFinishBtn")) == nullptr);
	REQUIRE(dlg->findChild<QPushButton *>(QStringLiteral("mfdBtnRefreshSources")) == nullptr);
	for (int r = 0; r < MFD_MAX_FADER_SLOTS; ++r) {
		REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_%1").arg(r))->text() ==
			must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_%1").arg(r))->text());
		must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvEdit_%1").arg(r));
		must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvLearn_%1").arg(r));
		must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvClear_%1").arg(r));
	}
	REQUIRE(eng.fader_slots[1].target_type == MFD_TARGET_TWO_SOURCE_MIX);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_1"))
			->text()
			.startsWith(QStringLiteral("Mixes ")));

	/* Reverse stays a switch in the table: it applies at once and keeps the strip's job */
	{
		auto *adv_inv1 = must_find<QCheckBox>(dlg.get(), QStringLiteral("mfdAdvInv_1"));
		const QString job_before = must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_1"))->text();
		REQUIRE(!adv_inv1->isChecked());
		adv_inv1->setChecked(true);
		pump_ui();
		REQUIRE(eng.fader_slots[1].invert);
		REQUIRE(eng.fader_slots[1].target_type == MFD_TARGET_TWO_SOURCE_MIX);
		REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_1"))->text() == job_before);
		adv_inv1 = must_find<QCheckBox>(dlg.get(), QStringLiteral("mfdAdvInv_1"));
		adv_inv1->setChecked(false);
		pump_ui();
		REQUIRE(!eng.fader_slots[1].invert);
	}

	/* QA-S04: Set up keeps "Also fade audio" as it was saved. Fader 1 mixes two layers that have no audio at this
	 * moment (as a source missing from an old collection); Edit..., another Feel, Done: still on, and shown so it
	 * can be unticked. Only unticking it switches it off. */
	{
		REQUIRE(eng.fader_slots[1].target_type == MFD_TARGET_TWO_SOURCE_MIX);
		const bool was_afv = eng.fader_slots[1].audio_follows_video;
		const enum mfd_crossfade_curve was_curve = eng.fader_slots[1].curve;
		const QString job1 = must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_1"))->text();
		mfd_engine_lock(&eng);
		eng.fader_slots[1].audio_follows_video = true;
		mfd_engine_unlock(&eng);
		auto to_step3 = [&]() {
			must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvEdit_1"))->click();
			pump_ui();
			REQUIRE(!sheet->isHidden());
			while (stack->currentIndex() < 2) {
				const int at = stack->currentIndex();
				must_find<QPushButton>(sheet, QStringLiteral("mfdSetupNextBtn"))->click();
				pump_ui();
				REQUIRE(stack->currentIndex() == at + 1);
			}
		};
		to_step3();
		auto *afv_box = must_find<QCheckBox>(sheet, QStringLiteral("mfdChkAlsoFadeAudio"));
		auto *feel = must_find<QComboBox>(sheet, QStringLiteral("mfdComboFeel"));
		REQUIRE(!afv_box->isHidden() && afv_box->isChecked());
		const enum mfd_crossfade_curve other_curve = was_curve == MFD_CURVE_LINEAR ? MFD_CURVE_COSINE
											   : MFD_CURVE_LINEAR;
		feel->setCurrentIndex(feel->findData(static_cast<int>(other_curve)));
		pump_ui();
		must_find<QPushButton>(sheet, QStringLiteral("mfdSetupDoneBtn"))->click();
		pump_ui();
		REQUIRE(sheet->isHidden());
		REQUIRE(eng.fader_slots[1].curve == other_curve);
		REQUIRE(eng.fader_slots[1].audio_follows_video); /* the saved choice survived another change */
		REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_1"))->text() == job1);
		to_step3();
		REQUIRE(!afv_box->isHidden() && afv_box->isChecked());
		afv_box->setChecked(false);
		feel->setCurrentIndex(feel->findData(static_cast<int>(was_curve)));
		pump_ui();
		must_find<QPushButton>(sheet, QStringLiteral("mfdSetupDoneBtn"))->click();
		pump_ui();
		REQUIRE(sheet->isHidden());
		REQUIRE(!eng.fader_slots[1].audio_follows_video && eng.fader_slots[1].curve == was_curve);
		mfd_engine_lock(&eng);
		eng.fader_slots[1].audio_follows_video = was_afv;
		mfd_engine_unlock(&eng);
		pump_ui();
	}

	/* Edit... on Strip 4 opens Set up on that strip; nothing changes in the engine until Done. Volume on Mic/Aux,
	 * capture screenshot, verify the table's sentence and the Strips tab reflect it */
	{
		const enum mfd_target_type job4_before = eng.fader_slots[4].target_type;
		must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvEdit_4"))->click();
		pump_ui();
		REQUIRE(!sheet->isHidden());
		REQUIRE(stack->currentIndex() == 0);
		char strip4_title[64] = {0};
		mfd_ui_strip_title(4, eng.fader_slots[4].label, strip4_title, sizeof(strip4_title));
		REQUIRE(must_find<QLabel>(sheet, QStringLiteral("mfdSetupTitle"))
				->text()
				.contains(QString::fromUtf8(strip4_title)));
		must_find<QPushButton>(sheet, QStringLiteral("mfdCardVolume"))->click();
		pump_ui();
		REQUIRE(stack->currentIndex() == 1);
		auto *combo_audio4 = must_find<QComboBox>(sheet, QStringLiteral("mfdComboAudioSource"));
		const int mic_idx = combo_audio4->findData(QStringLiteral("Mic/Aux"));
		REQUIRE(mic_idx >= 0);
		combo_audio4->setCurrentIndex(mic_idx);
		pump_ui();
		REQUIRE(eng.fader_slots[4].target_type == job4_before); /* Set up's promise holds from this tab too */
		must_find<QPushButton>(sheet, QStringLiteral("mfdSetupNextBtn"))->click();
		pump_ui();
		REQUIRE(stack->currentIndex() == 2);
		must_find<QPushButton>(sheet, QStringLiteral("mfdSetupDoneBtn"))->click();
		pump_ui();
		REQUIRE(sheet->isHidden());
		REQUIRE(eng.fader_slots[4].target_type == MFD_TARGET_AUDIO_VOLUME);
		REQUIRE(tabs->currentIndex() == 1);
		REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_4"))->text() ==
			QStringLiteral("Volume: Mic/Aux"));
	}

	capture_and_verify_png(dlg.get(), screenshot_dir, QStringLiteral("09-advanced-tab.png"));

	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnBackToStrips"))->click();
	pump_ui();
	REQUIRE(tabs->currentIndex() == 0);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_4"))->text() ==
		QStringLiteral("Volume: Mic/Aux"));

	/* --- 8. Multi-Controller Beta Profiles (MIDImix, nanoKONTROL2, APC mini mk2, Launch Control XL) --- */
	auto *beta_badge = must_find<QLabel>(dlg.get(), QStringLiteral("mfdBetaProfileBadge"));
	auto *adv_beta_note = must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvBetaNote"));
	auto *adv_defaults_btn = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvDefaultsBtn"));
	REQUIRE(beta_badge->isHidden());
	for (int i = 0; i < (int)MFD_FADER_STRIP_COUNT; ++i) {
		REQUIRE(!must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
	}

	/* Switch to Beta profile: Akai MIDImix (9 vertical faders: 1..8 + Master, no Crossfader) */
	REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_AKAI_MIDIMIX, false));
	pump_ui();
	REQUIRE(!beta_badge->isHidden());
	REQUIRE(beta_badge->text() == QStringLiteral("BETA: MIDImix"));
	REQUIRE(must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_0"))->isHidden());
	for (int i = 1; i <= 9; ++i) {
		REQUIRE(!must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
	}
	/* Strip 1 preserved its OBS assignment while rebinding to MIDImix Fader 1 (Ch 1 CC 19) */
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_1"))->text() ==
		QStringLiteral("Mixes Color and Color 2 in Red"));
	REQUIRE(eng.fader_slots[1].addr.channel == 0U && eng.fader_slots[1].addr.number == 19U);
	push_midi_cc(&eng, 0, 19, 127);
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	REQUIRE(must_find<QWidget>(dlg.get(), QStringLiteral("mfdStripBar_1"))->property("barPercent").toInt() == 100);

	/* Open [Show controller] on Akai MIDImix -> verify generalized SVG hardware map & export screenshot */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnShowController"))->click();
	pump_ui();
	svg_dlg = must_find<QDialog>(dlg.get(), QStringLiteral("mfdControllerSvgDialog"));
	REQUIRE(!svg_dlg->isHidden());
	svg_canvas = static_cast<MfdSvgCanvas *>(must_find<QWidget>(svg_dlg, QStringLiteral("mfdControllerSvgCanvas")));
	REQUIRE(svg_canvas->is_valid());
	{
		struct mfd_ui_snapshot mm_snap {};
		mfd_engine_get_ui_snapshot(&eng, &mm_snap);
		const QByteArray mm_xml = mfd_make_controller_desk_svg(mm_snap);
		REQUIRE(mm_xml.contains("Akai MIDImix"));
		REQUIRE(mm_xml.contains("BETA"));
		REQUIRE(mm_xml.contains("Channel knobs"));
		REQUIRE(mm_xml.contains("Ch 1 CC 19"));
		REQUIRE(mm_xml.contains("Ch 1 CC 62"));
	}
	capture_and_verify_png(svg_dlg, screenshot_dir, QStringLiteral("10-beta-midimix-svg.png"));
	svg_dlg->close();
	pump_ui();

	/* Switch to Beta profile: Korg nanoKONTROL2 (8 vertical sliders CC 0..7, no Crossfader, no Master) */
	REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_KORG_NANOKONTROL2, false));
	pump_ui();
	REQUIRE(!beta_badge->isHidden());
	REQUIRE(beta_badge->text() == QStringLiteral("BETA: nanoKONTROL2"));
	REQUIRE(must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_0"))->isHidden());
	REQUIRE(must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_9"))->isHidden());
	for (int i = 1; i <= 8; ++i) {
		REQUIRE(!must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
	}

	/* Verify Advanced tab Beta notice & dynamic Load Defaults button */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnOpenAdvanced"))->click();
	pump_ui();
	REQUIRE(!adv_beta_note->isHidden());
	REQUIRE(adv_beta_note->text().contains(QStringLiteral("Beta: mapped from")));
	REQUIRE(adv_defaults_btn->text() == QStringLiteral("Reset all strips to the nanoKONTROL2 layout"));

	/* Verify SVG validity across every registered controller profile (including Generic, APC mini mk2, LCXL) */
	for (size_t pi = 0U; pi < mfd_profile_count(); ++pi) {
		const struct mfd_controller_profile_def *pdef = mfd_profile_get_by_index(pi);
		REQUIRE(pdef != nullptr);
		REQUIRE(mfd_engine_select_profile(&eng, pdef->id, false));
		struct mfd_ui_snapshot psnap {};
		mfd_engine_get_ui_snapshot(&eng, &psnap);
		MfdSvgCanvas tmp_svg;
		tmp_svg.set_svg_utf8(mfd_make_controller_desk_svg(psnap));
		REQUIRE(tmp_svg.is_valid());
	}

	/* Restore verified Akai APC40 mkII profile -> Beta notices hide and all 10 strips return */
	REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_APC40_MK2, false));
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnBackToStrips"))->click();
	pump_ui();
	REQUIRE(beta_badge->isHidden());
	REQUIRE(adv_beta_note->isHidden());
	REQUIRE(dlg->width() <= 1380);
	for (int i = 0; i < (int)MFD_FADER_STRIP_COUNT; ++i) {
		REQUIRE(!must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
	}
	for (int i = (int)MFD_FADER_STRIP_COUNT; i < MFD_MAX_FADER_SLOTS; ++i) {
		REQUIRE(must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
	}

	/* --- 9. 0.4.0 FX & Knobs Bank, Filter or Effect Setting Set up, Clean / All FX Off & Advanced 18-Row --- */
	auto *btn_bank_faders = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnBankFaders"));
	auto *btn_bank_fx = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnBankFx"));
	auto *btn_clean_fx = must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnCleanAllFx"));
	REQUIRE(btn_bank_faders->isChecked());
	REQUIRE(!btn_bank_fx->isChecked());

	/* Switch to [FX & Knobs (8)] bank -> slots 0..9 hide, slots 10..17 (FX 1 .. FX 8) show */
	btn_bank_fx->click();
	pump_ui();
	REQUIRE(!btn_bank_faders->isChecked());
	REQUIRE(btn_bank_fx->isChecked());
	for (int i = 0; i < (int)MFD_FADER_STRIP_COUNT; ++i) {
		REQUIRE(must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
	}
	for (int i = (int)MFD_FADER_STRIP_COUNT; i < MFD_MAX_FADER_SLOTS; ++i) {
		REQUIRE(!must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
		REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripTitle_%1").arg(i))->text() ==
			QStringLiteral("FX %1").arg(i - 9));
	}

	/* Switch to knobless APC mini mk2 -> FX 1..8 remain visible & enabled with zero red "No MIDI control assigned." */
	REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_APC_MINI_MK2, false));
	pump_ui();
	for (int i = (int)MFD_FADER_STRIP_COUNT; i < MFD_MAX_FADER_SLOTS; ++i) {
		REQUIRE(!must_find<QWidget>(dlg.get(), QStringLiteral("mfdStrip_%1").arg(i))->isHidden());
		REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripStatus_%1").arg(i))->isHidden());
	}
	REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_APC40_MK2, false));
	pump_ui();

	/* Open Set up on FX 1 (slot 10) -> defaults to Filter or effect setting card checked */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdStripActionBtn_10"))->click();
	pump_ui();
	sheet = must_find<QDialog>(dlg.get(), QStringLiteral("mfdSetupSheet"));
	stack = must_find<QStackedWidget>(sheet, QStringLiteral("mfdSetupStack"));
	auto *card_filter = must_find<QPushButton>(sheet, QStringLiteral("mfdCardFilterSetting"));
	REQUIRE(!sheet->isHidden());
	REQUIRE(stack->currentIndex() == 0);
	REQUIRE(card_filter->isChecked());

	/* Click Filter or effect setting card -> Step 2 */
	card_filter->click();
	pump_ui();
	REQUIRE(stack->currentIndex() == 1);

	auto *combo_fhost = must_find<QComboBox>(sheet, QStringLiteral("mfdComboFilterHost"));
	auto *combo_fname = must_find<QComboBox>(sheet, QStringLiteral("mfdComboFilterName"));
	auto *combo_fprop = must_find<QComboBox>(sheet, QStringLiteral("mfdComboFilterProp"));
	auto *spin_ffrom = must_find<QDoubleSpinBox>(sheet, QStringLiteral("mfdSpinFilterFrom"));
	auto *spin_fto = must_find<QDoubleSpinBox>(sheet, QStringLiteral("mfdSpinFilterTo"));
	auto *btn_use_cur_from = must_find<QPushButton>(sheet, QStringLiteral("mfdBtnUseCurrentFrom"));
	auto *chk_fbypass = must_find<QCheckBox>(sheet, QStringLiteral("mfdChkFilterBypass"));
	auto *flt_refusal = must_find<QLabel>(sheet, QStringLiteral("mfdFilterValidationRefusal"));
	btn_next = must_find<QPushButton>(sheet, QStringLiteral("mfdSetupNextBtn"));

	REQUIRE(combo_fhost->findData(QStringLiteral("Cam")) >= 0);
	REQUIRE(combo_fhost->findData(QStringLiteral("Blue")) >= 0);
	combo_fhost->setCurrentIndex(combo_fhost->findData(QStringLiteral("Cam")));
	pump_ui();
	REQUIRE(combo_fname->currentData().toString() == QStringLiteral("Blur"));
	combo_fprop->setCurrentIndex(combo_fprop->findData(QStringLiteral("radius")));
	pump_ui();

	/* Click [Use current] on At 0% -> reads live 12.5 px, then test equal endpoints refusal */
	btn_use_cur_from->click();
	pump_ui();
	REQUIRE(std::fabs(spin_ffrom->value() - 12.5) < 1e-6);

	spin_ffrom->setValue(40.0);
	spin_fto->setValue(40.0);
	pump_ui();
	REQUIRE(!flt_refusal->isHidden());
	REQUIRE(flt_refusal->text().contains(QStringLiteral("must differ")));
	REQUIRE(!btn_next->isEnabled());

	/* Configure Clean = 0.0 px, Max = 40.0 px, Turn filter off at 0% = true */
	spin_ffrom->setValue(0.0);
	spin_fto->setValue(40.0);
	chk_fbypass->setChecked(true);
	pump_ui();
	REQUIRE(flt_refusal->isHidden());
	REQUIRE(btn_next->isEnabled());

	capture_and_verify_png(sheet, screenshot_dir, QStringLiteral("12-setup-filter-step2.png"));

	/* Advance to Step 3 -> simulated display_value preview while live filter writes stay paused */
	btn_next->click();
	pump_ui();
	REQUIRE(stack->currentIndex() == 2);
	fin_lbl = must_find<QLabel>(sheet, QStringLiteral("mfdFinishedSentence"));
	cand_meter = must_find<QProgressBar>(sheet, QStringLiteral("mfdCandidateMeter"));
	btn_done = must_find<QPushButton>(sheet, QStringLiteral("mfdSetupDoneBtn"));
	REQUIRE(fin_lbl->text() == QStringLiteral("FX 1 controls Blur (Blur Radius) on Cam"));

	const int flt_writes_before_try = sg.total_filter_writes;
	push_midi_cc(&eng, 0, 16, 64); /* APC40 Device Knob 1 (Ch 1 CC 16) = ~50% -> 20.0 px */
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	REQUIRE(cand_meter->value() == 50);
	REQUIRE(cand_meter->format().contains(QStringLiteral("px")));
	REQUIRE(sg.total_filter_writes == flt_writes_before_try);

	btn_done->click();
	pump_ui();
	REQUIRE(sheet->isHidden());
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_10"))->text() ==
		QStringLiteral("Cam: Blur (Blur Radius)"));

	/* Drive FX 1 via APC40 Device Knob 1 (cross initial takeover target first, then 50% -> 20.0 px) */
	push_midi_cc(&eng, 0, 16, 30);
	push_midi_cc(&eng, 0, 16, 50);
	push_midi_cc(&eng, 0, 16, 64);
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	struct fake_sg_filter *blur_flt = fake_sg_find_filter(&sg, "Cam", "Blur");
	REQUIRE(blur_flt != nullptr);
	REQUIRE(blur_flt->enabled);
	REQUIRE(std::fabs(blur_flt->radius - 20.157) < 0.5);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_10"))->text().contains(QStringLiteral("px")));

	/* Open Set up on FX 2 (slot 11): verify single-writer conflict on Cam/Blur/radius, then bind scene AudioMod */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdStripActionBtn_11"))->click();
	pump_ui();
	must_find<QPushButton>(sheet, QStringLiteral("mfdCardFilterSetting"))->click();
	pump_ui();
	combo_fhost->setCurrentIndex(combo_fhost->findData(QStringLiteral("Cam")));
	pump_ui();
	combo_fprop->setCurrentIndex(combo_fprop->findData(QStringLiteral("radius")));
	pump_ui();
	REQUIRE(!flt_refusal->isHidden());
	REQUIRE(flt_refusal->text() == QStringLiteral("Setting 'radius' on 'Blur' is already controlled by FX 1."));
	REQUIRE(!btn_next->isEnabled());

	/* Switch FX 2 to whole-scene Visual Sidechain AudioMod nested group setting (inverted 100% -> 0%) */
	combo_fhost->setCurrentIndex(combo_fhost->findData(QStringLiteral("Blue")));
	pump_ui();
	REQUIRE(combo_fname->currentData().toString() == QStringLiteral("AudioMod"));
	REQUIRE(combo_fprop->currentData().toString() == QStringLiteral("slot_1_amount_pct"));
	spin_ffrom->setValue(100.0);
	spin_fto->setValue(0.0);
	chk_fbypass->setChecked(false);
	pump_ui();
	REQUIRE(flt_refusal->isHidden());
	REQUIRE(btn_next->isEnabled());
	btn_next->click();
	pump_ui();
	btn_done->click();
	pump_ui();
	REQUIRE(sheet->isHidden());

	/* Drive FX 2 to 75% deflection -> inverted 25% reactivity */
	push_midi_cc(&eng, 0, 17, 50);
	push_midi_cc(&eng, 0, 17, 95);
	mfd_engine_tick(&eng, 0.016f);
	pump_ui();
	struct fake_sg_filter *amod_flt = fake_sg_find_filter(&sg, "Blue", "AudioMod");
	REQUIRE(amod_flt != nullptr);
	REQUIRE(std::fabs(amod_flt->reactivity_pct - 25.2) < 1.5);

	capture_and_verify_png(dlg.get(), screenshot_dir, QStringLiteral("11-fx-bank-strips.png"));

	/* Click [Clean / All FX Off] -> resets FX 1 (0.0 px (Off), Blur disabled) & FX 2 (100% clean) without touching Strip 1 */
	{
		char err_s1[128] = {0};
		REQUIRE(mfd_engine_set_slot_value(&eng, 1, 0.62f, false, "api", err_s1, sizeof(err_s1)));
		mfd_engine_tick(&eng, 0.016f);
	}
	const float strip1_val_before_clean = eng.fader_slots[1].last_applied_val;
	REQUIRE(std::fabs(strip1_val_before_clean - 0.62f) < 1e-5f);
	REQUIRE(btn_clean_fx->styleSheet().contains(QStringLiteral("#b45309")));
	btn_clean_fx->click();
	pump_ui();
	REQUIRE(std::fabs(eng.fader_slots[10].last_applied_val) < 1e-5f);
	REQUIRE(std::fabs(eng.fader_slots[11].last_applied_val) < 1e-5f);
	REQUIRE(std::fabs(blur_flt->radius - 0.0) < 1e-5);
	REQUIRE(!blur_flt->enabled);
	REQUIRE(std::fabs(amod_flt->reactivity_pct - 100.0) < 1e-5);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripState_10"))->text() ==
		QStringLiteral("0.0 px (Off)"));
	REQUIRE(std::fabs(eng.fader_slots[1].last_applied_val - strip1_val_before_clean) < 1e-5f);

	REQUIRE(btn_clean_fx->styleSheet().contains(QStringLiteral("#164e63")));

	/* Active nonfilter assignments in the FX bank do not light up Clean FX or get reset. */
	{
		const enum mfd_target_type protected_modes[] = {MFD_TARGET_AUDIO_VOLUME, MFD_TARGET_TWO_SOURCE_MIX,
								MFD_TARGET_SINGLE_LAYER};
		uint32_t writes_before_clean[3] = {0};
		for (int n = 0; n < 3; ++n) {
			struct mfd_slot_config_edit edit {};
			edit.enabled = true;
			edit.target_type = protected_modes[n];
			std::snprintf(edit.scene_name, sizeof(edit.scene_name), "Blue");
			std::snprintf(edit.source_a_name, sizeof(edit.source_a_name), "%s", n == 0 ? "Mic/Aux" : "Cam");
			if (n == 1) {
				std::snprintf(edit.source_b_name, sizeof(edit.source_b_name), "Color 2");
			}
			edit.curve = MFD_CURVE_DIP_FREE;
			REQUIRE(mfd_engine_update_slot_config(&eng, 12 + n, &edit));
			char err[128] = {0};
			REQUIRE(mfd_engine_set_slot_value(&eng, 12 + n, 0.65f, false, "api", err, sizeof(err)));
			writes_before_clean[n] = eng.fader_slots[12 + n].output_write_count;
		}
		pump_ui();
		REQUIRE(btn_clean_fx->styleSheet().contains(QStringLiteral("#164e63")));
		REQUIRE(!btn_clean_fx->styleSheet().contains(QStringLiteral("#b45309")));
		const int opacity_writes_before_clean = sg.total_opacity_writes;
		const int volume_writes_before_clean = sg.total_volume_writes;
		btn_clean_fx->click();
		pump_ui();
		for (int n = 0; n < 3; ++n) {
			REQUIRE(std::fabs(eng.fader_slots[12 + n].last_applied_val - 0.65f) < 1e-5f);
			REQUIRE(eng.fader_slots[12 + n].output_write_count == writes_before_clean[n]);
			REQUIRE(!eng.fader_slots[12 + n].pending_clean_apply_on_avail);
		}
		REQUIRE(sg.total_opacity_writes == opacity_writes_before_clean);
		REQUIRE(sg.total_volume_writes == volume_writes_before_clean);
		REQUIRE(btn_clean_fx->styleSheet().contains(QStringLiteral("#164e63")));
	}

	/* Switch to Advanced tab -> verify 18 rows, <= 1380 px width, filter summary, Off at 0% toggle & conflict banner */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdBtnOpenAdvanced"))->click();
	pump_ui();
	REQUIRE(tabs->currentIndex() == 1);
	REQUIRE(table->rowCount() == 18);
	REQUIRE(dlg->width() <= 1380);
	REQUIRE(eng.fader_slots[10].target_type == MFD_TARGET_FILTER_PARAM);
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_10"))->text() ==
		must_find<QLabel>(dlg.get(), QStringLiteral("mfdStripAssignLabel_10"))->text());
	REQUIRE(must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvJob_10"))->text().contains(QStringLiteral("Blur")));

	/* Click [Edit...] on row 10 -> opens Set up for FX 1 on its filter page, where "Turn filter off at 0%" now lives.
	 * Unticking it does nothing until Done; after Done the lease detaches and Blur is enabled again */
	must_find<QPushButton>(dlg.get(), QStringLiteral("mfdAdvEdit_10"))->click();
	pump_ui();
	REQUIRE(!sheet->isHidden());
	{
		if (stack->currentIndex() == 0) {
			must_find<QPushButton>(sheet, QStringLiteral("mfdSetupNextBtn"))->click();
			pump_ui();
		}
		REQUIRE(stack->currentIndex() == 1);
		auto *sheet_byp = must_find<QCheckBox>(sheet, QStringLiteral("mfdChkFilterBypass"));
		REQUIRE(sheet_byp->isChecked());
		sheet_byp->setChecked(false);
		pump_ui();
		REQUIRE(eng.fader_slots[10].filter_bypass_at_zero);
		must_find<QPushButton>(sheet, QStringLiteral("mfdSetupNextBtn"))->click();
		pump_ui();
		REQUIRE(stack->currentIndex() == 2);
		must_find<QPushButton>(sheet, QStringLiteral("mfdSetupDoneBtn"))->click();
		pump_ui();
		REQUIRE(sheet->isHidden());
		REQUIRE(!eng.fader_slots[10].filter_bypass_at_zero);
		REQUIRE(blur_flt->enabled);
	}

	/* Configure disabled duplicate on FX 3 (row 12), then toggle On in Advanced -> banner surfaces single-writer error */
	{
		struct mfd_slot_config_edit dup_edit {};
		dup_edit.enabled = false;
		dup_edit.target_type = MFD_TARGET_FILTER_PARAM;
		std::snprintf(dup_edit.source_a_name, sizeof(dup_edit.source_a_name), "Cam");
		std::snprintf(dup_edit.filter_name, sizeof(dup_edit.filter_name), "Blur");
		std::snprintf(dup_edit.filter_prop, sizeof(dup_edit.filter_prop), "radius");
		dup_edit.has_filter_range = true;
		dup_edit.filter_from_val = 0.0;
		dup_edit.filter_to_val = 25.0;
		REQUIRE(mfd_engine_update_slot_config(&eng, 12, &dup_edit));
		pump_ui();
	}
	auto *adv_on_12 = must_find<QCheckBox>(dlg.get(), QStringLiteral("mfdAdvOn_12"));
	REQUIRE(!adv_on_12->isChecked());
	adv_on_12->setChecked(true);
	pump_ui();
	auto *adv_err_banner = must_find<QLabel>(dlg.get(), QStringLiteral("mfdAdvErrorBanner"));
	REQUIRE(!adv_err_banner->isHidden());
	REQUIRE(adv_err_banner->text() == QStringLiteral("Setting 'radius' on 'Blur' is already controlled by FX 1."));
	REQUIRE(!eng.fader_slots[12].enabled);

	dlg->close();
	dlg.reset();

	/* the settings window deleted while its "no browser" box is open (OBS quitting): the box goes with it, and Help
	 * returns without touching either (here, after the dialog above is gone: each dialog takes the engine's UI notice) */
	mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *) { return false; });
	{
		static QPointer<QDialog> doomed_dlg;
		doomed_dlg = mfd_ui_create_settings_dialog(&eng, nullptr);
		REQUIRE(doomed_dlg);
		doomed_dlg->setAttribute(Qt::WA_DontShowOnScreen, true);
		doomed_dlg->show();
		pump_ui();
		static QPointer<QMessageBox> doomed_box;
		on_next_help_box([](QMessageBox *box) {
			doomed_box = box;
			REQUIRE(box->parentWidget() == doomed_dlg.data());
			delete doomed_dlg.data();
		});
		must_find<QPushButton>(doomed_dlg.data(), QStringLiteral("mfdBtnHelp"))->click();
		pump_ui();
		REQUIRE(doomed_dlg.isNull() && doomed_box.isNull() && find_help_box() == nullptr);
	}
	mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);

	/* --- Marked lookup: no hardcoded English left in the dialog, the setup sheet or the controller map --- */
	{
		load_marked_locale(MFD_TEST_LOCALE_FILE);
		REQUIRE(g_marked_texts.size() > 100U);
		mfd_text_set_lookup(marked_locale_text);

		/* user data of this test's fake scene graph and device, product and brand names, OBS's own window title */
		QStringList allowed = {
			QStringLiteral("Desktop Audio"),
			QStringLiteral("Color 2"),
			QStringLiteral("Color"),
			QStringLiteral("Guest Mic"),
			QStringLiteral("Mic/Aux"),
			QStringLiteral("Title Card"),
			QStringLiteral("SoloScene"),
			QStringLiteral("OldScene"),
			QStringLiteral("Cam"),
			QStringLiteral("Red"),
			QStringLiteral("Blue"),
			QStringLiteral("AudioMod"),
			QStringLiteral("Blur Radius"),
			QStringLiteral("Blur"),
			QStringLiteral("Passes"),
			QStringLiteral("Slot 1 Amount"),
			QStringLiteral("Modulation Slot 1"),
			QStringLiteral("APC40 mkII"),
			QStringLiteral("Midi Fadester"),
			QStringLiteral("px"), /* a filter setting's unit, given by OBS */
		};
		/* the MIDI ports this machine has, as WinMM names them */
		{
			struct mfd_midi_device_info ports[MFD_MAX_MIDI_DEVICES];
			const size_t port_count = mfd_winmm_enumerate(ports, MFD_MAX_MIDI_DEVICES);
			for (size_t pi = 0U; pi < port_count; ++pi) {
				allowed.append(QString::fromUtf8(ports[pi].name));
			}
		}
		for (size_t pi = 0U; pi < mfd_profile_count(); ++pi) {
			const struct mfd_controller_profile_def *pdef = mfd_profile_get_by_index(pi);
			if (pdef && pdef->id != MFD_PROFILE_GENERIC) {
				allowed.append(QString::fromUtf8(pdef->display_name));
				allowed.append(QString::fromUtf8(pdef->short_name));
			}
		}
		/* longest first, so "Color 2" goes before "Color" */
		std::sort(allowed.begin(), allowed.end(),
			  [](const QString &a, const QString &b) { return a.size() > b.size(); });

		QStringList bad;
		std::unique_ptr<QDialog> mdlg(mfd_ui_create_settings_dialog(&eng, nullptr));
		REQUIRE(mdlg != nullptr);
		mdlg->setAttribute(Qt::WA_DontShowOnScreen, true);
		mdlg->show();
		pump_ui();
		auto *mtabs = must_find<QTabWidget>(mdlg.get(), QStringLiteral("mfdMainTabs"));
		for (int ti = 0; ti < mtabs->count(); ++ti) {
			mtabs->setCurrentIndex(ti);
			pump_ui();
			scan_widget_texts(mdlg.get(), allowed, bad);
		}
		mtabs->setCurrentIndex(0);
		pump_ui();

		must_find<QPushButton>(mdlg.get(), QStringLiteral("mfdStripActionBtn_1"))->click();
		pump_ui();
		auto *msheet = must_find<QDialog>(mdlg.get(), QStringLiteral("mfdSetupSheet"));
		scan_widget_texts(msheet, allowed, bad);
		must_find<QPushButton>(msheet, QStringLiteral("mfdCardMixTwoLayers"))->click();
		pump_ui();
		scan_widget_texts(msheet, allowed, bad);
		msheet->close();
		pump_ui();

		must_find<QPushButton>(mdlg.get(), QStringLiteral("mfdBtnShowController"))->click();
		pump_ui();
		scan_widget_texts(must_find<QDialog>(mdlg.get(), QStringLiteral("mfdControllerSvgDialog")), allowed,
				  bad);

		/* the Fadester Desk dock's guide and the "no browser" box its link shows (the address is data) */
		{
			QWidget *mdock = mfd_desk_dock_create(&eng);
			mdock->setAttribute(Qt::WA_DontShowOnScreen, true);
			mdock->show();
			pump_ui();
			must_find<QPushButton>(mdock, QStringLiteral("mfdDeskHelpBtn"))->click();
			pump_ui();
			auto *mguide = must_find<QDialog>(mdock, QStringLiteral("mfdDeskHelpDialog"));
			scan_widget_texts(mguide, allowed, bad);
			mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *) { return false; });
			static QStringList box_allowed;
			static QStringList *box_bad = nullptr;
			box_allowed = allowed;
			box_allowed.prepend(QStringLiteral(
				"https://jbrick2070.github.io/streamdeck-fadester/help/en/fadester-desk.html"));
			box_bad = &bad;
			on_next_help_box([](QMessageBox *box) {
				if (!marked_or_data(box->text(), box_allowed))
					box_bad->append(QStringLiteral("mfdHelpNoBrowserBox: ") + box->text());
				if (help_box_title(box).isEmpty() || !marked_or_data(help_box_title(box), box_allowed))
					box_bad->append(QStringLiteral("mfdHelpNoBrowserBox title: ") +
							help_box_title(box));
				box->accept();
			});
			must_find<QPushButton>(mguide, QStringLiteral("mfdDeskHelpWeb"))->click();
			pump_ui();
			mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
			box_bad = nullptr;
			delete mdock;
			pump_ui();
		}

		for (size_t pi = 0U; pi < mfd_profile_count(); ++pi) {
			const struct mfd_controller_profile_def *pdef = mfd_profile_get_by_index(pi);
			REQUIRE(mfd_engine_select_profile(&eng, pdef->id, false));
			struct mfd_ui_snapshot msnap {};
			mfd_engine_get_ui_snapshot(&eng, &msnap);
			scan_svg_texts(mfd_make_controller_desk_svg(msnap), QString::fromUtf8(pdef->slug), allowed,
				       bad);
		}
		REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_APC40_MK2, false));
		const enum mfd_target_type card_modes[] = {MFD_TARGET_TBAR, MFD_TARGET_TWO_SOURCE_MIX,
							   MFD_TARGET_SINGLE_LAYER, MFD_TARGET_AUDIO_VOLUME,
							   MFD_TARGET_FILTER_PARAM};
		for (enum mfd_target_type mode : card_modes) {
			scan_svg_texts(mfd_make_mode_card_svg(mode), QStringLiteral("mode card"), allowed, bad);
		}

		bad.removeDuplicates();
		for (const QString &b : bad) {
			std::fprintf(stderr, "untranslated: %s\n", b.toUtf8().constData());
		}
		mdlg->close();
		mdlg.reset();
		pump_ui();
		mfd_text_set_lookup(test_locale_text);
		REQUIRE(bad.isEmpty());
	}

	/* --- Every language, every strip-mode card: no label is cut off (Preview/Program 54 px, Left 48, Right 72, Layer 128,
	 * Filter 100; Segoe UI 10 bold) --- */
	{
		const QDir locale_dir = QFileInfo(QString::fromUtf8(MFD_TEST_LOCALE_FILE)).dir();
		const QStringList files = locale_dir.entryList({QStringLiteral("*.ini")}, QDir::Files, QDir::Name);
		REQUIRE(files.size() >= 11);
		QStringList cut;
		for (const QString &file : files) {
			g_lang_lookup = text_lookup_create(locale_dir.filePath(file).toUtf8().constData());
			REQUIRE(g_lang_lookup != nullptr);
			mfd_text_set_lookup(lang_locale_text);
			for (const enum mfd_target_type mode :
			     {MFD_TARGET_TBAR, MFD_TARGET_TWO_SOURCE_MIX, MFD_TARGET_SINGLE_LAYER,
			      MFD_TARGET_AUDIO_VOLUME, MFD_TARGET_FILTER_PARAM}) {
				const QString card = QString::fromUtf8(mfd_make_mode_card_svg(mode));
				if (card.contains(QChar(0x2026)))
					cut << QStringLiteral("%1 (mode %2)").arg(file).arg(static_cast<int>(mode));
			}
			mfd_text_set_lookup(test_locale_text);
			text_lookup_destroy(g_lang_lookup);
			g_lang_lookup = nullptr;
		}
		for (const QString &f : cut) {
			std::fprintf(stderr, "mode card text cut off: %s\n", f.toUtf8().constData());
		}
		REQUIRE(cut.isEmpty());
	}

	/* --- Every language: the settings window's Help button names its page in that language (de-DE: .../de/...)
	 * and shows its whole word on the tab bar; the first-run notice (text, three buttons) fits too --- */
	{
		/* the first-run notice shows: an APC40 mkII seen, OBS loaded, the notice not yet dismissed */
		const bool was_dismissed = eng.first_run_offer_dismissed;
		const bool was_loaded = eng.frontend_finished_loading;
		const bool was_apc40 = eng.apc40_controller_detected;
		const enum mfd_controller_profile was_profile = mfd_engine_get_active_profile(&eng);
		eng.first_run_offer_dismissed = false;
		eng.frontend_finished_loading = true;
		eng.apc40_controller_detected = true;
		REQUIRE(mfd_engine_select_profile(&eng, MFD_PROFILE_APC40_MK2, false));
		const QDir locale_dir = QFileInfo(QString::fromUtf8(MFD_TEST_LOCALE_FILE)).dir();
		const QStringList files = locale_dir.entryList({QStringLiteral("*.ini")}, QDir::Files, QDir::Name);
		REQUIRE(files.size() == 13);
		static QByteArray help_tag;
		QStringList bad_help;
		for (const QString &file : files) {
			g_lang_lookup = text_lookup_create(locale_dir.filePath(file).toUtf8().constData());
			REQUIRE(g_lang_lookup != nullptr);
			mfd_text_set_lookup(lang_locale_text);
			help_tag = QFileInfo(file).completeBaseName().toUtf8();
			mfd_desk_dock_set_help_hooks_for_test([]() { return help_tag.constData(); }, nullptr);
			std::unique_ptr<QDialog> hdlg(mfd_ui_create_settings_dialog(&eng, nullptr));
			REQUIRE(hdlg != nullptr);
			hdlg->setAttribute(Qt::WA_DontShowOnScreen, true);
			hdlg->show();
			pump_ui();
			auto *help = must_find<QPushButton>(hdlg.get(), QStringLiteral("mfdBtnHelp"));
			const QString folder = help_folder_for(help_tag);
			if (folder.isEmpty())
				bad_help << QStringLiteral("%1: no help folder written out").arg(file);
			const QString want =
				QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/%1/midi.html")
					.arg(folder);
			if (help->property("destinationUrl").toString() != want)
				bad_help << QStringLiteral("%1: %2").arg(file,
									 help->property("destinationUrl").toString());
			const int text_px = help->fontMetrics().horizontalAdvance(help->text());
			if (!help->isVisible() || help->width() < text_px + 20 ||
			    help->text() != QString::fromUtf8(mfd_text("Dialog.Help", "Help")))
				bad_help << QStringLiteral("%1: Help is %2 px for %3 px of text")
						    .arg(file)
						    .arg(help->width())
						    .arg(text_px);
			auto *banner = must_find<QWidget>(hdlg.get(), QStringLiteral("mfdFirstRunBanner"));
			if (!banner->isVisible())
				bad_help << QStringLiteral("%1: the first-run notice is not shown").arg(file);
			for (const char *name :
			     {"mfdFirstRunShowDeskBtn", "mfdFirstRunYesBtn", "mfdFirstRunCustomBtn"}) {
				auto *btn = must_find<QPushButton>(hdlg.get(), QString::fromLatin1(name));
				const int need = btn->fontMetrics().horizontalAdvance(btn->text());
				if (!btn->isVisible() || btn->width() < need ||
				    btn->width() < btn->minimumSizeHint().width())
					bad_help << QStringLiteral("%1: %2 is %3 px for %4 px of text")
							    .arg(file, QString::fromLatin1(name))
							    .arg(btn->width())
							    .arg(need);
			}
			auto *fr_text = must_find<QLabel>(hdlg.get(), QStringLiteral("mfdFirstRunText"));
			if (fr_text->text().isEmpty() || fr_text->height() < fr_text->heightForWidth(fr_text->width()))
				bad_help << QStringLiteral("%1: the first-run text is cut (%2 px of %3)")
						    .arg(file)
						    .arg(fr_text->height())
						    .arg(fr_text->heightForWidth(fr_text->width()));
			hdlg->close();
			hdlg.reset();
			pump_ui();
			mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
			mfd_text_set_lookup(test_locale_text);
			text_lookup_destroy(g_lang_lookup);
			g_lang_lookup = nullptr;
		}
		eng.first_run_offer_dismissed = was_dismissed;
		eng.frontend_finished_loading = was_loaded;
		eng.apc40_controller_detected = was_apc40;
		REQUIRE(mfd_engine_select_profile(&eng, was_profile, false));
		for (const QString &b : bad_help) {
			std::fprintf(stderr, "help button / first-run notice: %s\n", b.toUtf8().constData());
		}
		REQUIRE(bad_help.isEmpty());
	}

	{
		/* 0.8.0: the Fadester Desk dock on the same engine */
		const bool was_setup = eng.setup_session.active;
		const int was_learning = eng.learning_slot_index;
		eng.setup_session.active = false; /* the pads lit, as on stage */
		eng.learning_slot_index = -1;
		/* the picture shows three scenes on the scene buttons; the count goes back right after it */
		const int shot_scene_count = eng.cached_scene_count;
		std::snprintf(eng.cached_scenes[0], sizeof(eng.cached_scenes[0]), "Red");
		std::snprintf(eng.cached_scenes[1], sizeof(eng.cached_scenes[1]), "Blue");
		std::snprintf(eng.cached_scenes[2], sizeof(eng.cached_scenes[2]), "Green");
		eng.cached_scene_count = 3;
		QWidget *desk = mfd_desk_dock_create(&eng);
		desk->resize(560, 520);
		desk->show();
		pump_ui();
		capture_and_verify_png(desk, screenshot_dir, QStringLiteral("13-desk-dock.png"));
		eng.cached_scene_count = shot_scene_count;
		/* what it shows: the version, and a live pad on a column with a source (column 1, Show / hide) */
		auto *desk_title = desk->findChild<QLabel *>(QStringLiteral("mfdDeskTitle"));
		/* the dock's own title bar says Fadester Desk; this line starts with what matters and holds the version */
		REQUIRE(desk_title && desk_title->text().startsWith(QStringLiteral("APC40 mkII connected")) &&
			desk_title->text().contains(QStringLiteral("Midi Fadester ") +
						    QString::fromUtf8(PLUGIN_VERSION)));
		{
			/* U1-05, U1-12: the dock says what a button does, not what is printed on the APC40; the hardware's
			 * name is in the tooltip, with a lead-in */
			QStringList texts;
			for (QLabel *l : desk->findChildren<QLabel *>()) {
				texts << l->text();
			}
			for (QPushButton *b : desk->findChildren<QPushButton *>()) {
				texts << b->text();
			}
			for (const char *old_word :
			     {"Clip Stop", "Stop All", "Blend punch", "Lock", "Downbeat", "Scene fade"}) {
				REQUIRE(!texts.contains(QString::fromUtf8(old_word)));
			}
			for (const char *new_word :
			     {"Reset", "Reset all", "Blend", "Hold BPM", "Beat 1", "Fade out", "Fade"}) {
				REQUIRE(texts.contains(QString::fromUtf8(new_word)));
			}
			REQUIRE(texts.count(QStringLiteral("Fade")) == 1);     /* one Fade: Preview to Program */
			REQUIRE(texts.count(QStringLiteral("Blackout")) == 1); /* one Blackout: Program to black */
			REQUIRE(desk->findChild<QPushButton *>(QStringLiteral("mfdDeskBlackoutBtn"))
					->toolTip()
					.endsWith(QStringLiteral("On the APC40: Session.")));
			REQUIRE(desk->findChild<QPushButton *>(QStringLiteral("mfdDeskPanicBtn"))
					->toolTip()
					.endsWith(QStringLiteral("On the APC40: Record.")));
		}
		auto *show_pad = desk->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_1_0"));
		REQUIRE(show_pad && show_pad->isEnabled());
		auto *empty_pad = desk->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_1_7"));
		REQUIRE(empty_pad && !empty_pad->isEnabled()); /* no source on column 8 */
		desk->hide();
		delete desk;
		desk = nullptr;
		/* U1-08: the two emergency states. The Panic bar names the button as it now reads (Restore); the Blackout
		 * bar is as solid as the Panic bar, and its button says what a press does (End blackout). */
		{
			mfd_blackout_init();
			REQUIRE(!mfd_blackout_is_on());
			mfd_engine_vs_result(&eng, true, MFD_VJ_CMD_VS_PANIC, true, true);
			mfd_blackout_toggle(300);
			REQUIRE(mfd_blackout_is_on());
			QWidget *ed = mfd_desk_dock_create(&eng);
			ed->resize(560, 520);
			ed->show();
			pump_ui();
			auto *panic_bar = ed->findChild<QLabel *>(QStringLiteral("mfdDeskPanicBar"));
			auto *panic_btn = ed->findChild<QPushButton *>(QStringLiteral("mfdDeskPanicBtn"));
			auto *black_bar = ed->findChild<QLabel *>(QStringLiteral("mfdDeskBlackoutBar"));
			auto *black_btn = ed->findChild<QPushButton *>(QStringLiteral("mfdDeskBlackoutBtn"));
			REQUIRE(panic_bar && panic_btn && black_bar && black_btn);
			REQUIRE(panic_bar->isVisible() && black_bar->isVisible());
			REQUIRE(panic_btn->text() == QStringLiteral("Restore"));
			REQUIRE(panic_bar->text().contains(QStringLiteral("Press Restore")));
			REQUIRE(!panic_bar->text().contains(QStringLiteral("Panic again")));
			REQUIRE(black_btn->text() == QStringLiteral("End blackout"));
			REQUIRE(black_bar->text().contains(QStringLiteral("Press End blackout")));
			REQUIRE(black_bar->styleSheet().contains(QStringLiteral("background-color: #b91c1c")));
			REQUIRE(panic_bar->styleSheet().contains(QStringLiteral("background-color: #b91c1c")));
			REQUIRE(black_btn->isEnabled()); /* a blackout can always be ended */
			/* both bars stand above the scene row: seen however short the dock is */
			auto *first_pad = ed->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_0"));
			REQUIRE(first_pad &&
				panic_bar->mapTo(ed, QPoint(0, 0)).y() < first_pad->mapTo(ed, QPoint(0, 0)).y());
			REQUIRE(black_bar->mapTo(ed, QPoint(0, 0)).y() < first_pad->mapTo(ed, QPoint(0, 0)).y());
			ed->hide();
			delete ed;
			mfd_blackout_toggle(300);
			mfd_engine_vs_result(&eng, true, MFD_VJ_CMD_VS_PANIC, true, false);
			REQUIRE(!mfd_blackout_is_on());
		}
		/* U1-06, U1-07: the reason on top, Studio Mode off said in words with its button, Fade keeps its place, and the
		 * grid goes only for a lasting reason */
		{
			char was_preview[MFD_SOURCE_NAME_MAX];
			char was_program[MFD_SOURCE_NAME_MAX];
			std::snprintf(was_preview, sizeof(was_preview), "%s", eng.cached_preview_scene);
			std::snprintf(was_program, sizeof(was_program), "%s", eng.cached_program_scene);
			const bool was_studio = mfd_engine_is_studio_mode_active(&eng);
			mfd_engine_set_test_frontend_state(&eng, true, true, "Blue", "Red", true);
			const int was_scene_count = eng.cached_scene_count;
			std::snprintf(eng.cached_scenes[0], sizeof(eng.cached_scenes[0]), "Red");
			std::snprintf(eng.cached_scenes[1], sizeof(eng.cached_scenes[1]), "Blue");
			std::snprintf(eng.cached_scenes[2], sizeof(eng.cached_scenes[2]), "Q&A");
			eng.cached_scene_count = 3;
			QWidget *sd = mfd_desk_dock_create(&eng);
			sd->resize(560, 760);
			sd->show();
			pump_ui();
			auto again = [&]() { /* the dock repaints when it is shown */
					     sd->hide();
					     sd->show();
					     pump_ui();
			};
			auto *grid = sd->findChild<QWidget *>(QStringLiteral("mfdDeskGrid"));
			auto *fade = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskFadeBtn"));
			auto *note = sd->findChild<QLabel *>(QStringLiteral("mfdDeskStudioNote"));
			auto *studio_btn = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskStudioBtn"));
			auto *status = sd->findChild<QLabel *>(QStringLiteral("mfdDeskStatus"));
			auto *turn_on = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskTurnOn"));
			auto *cut_pad = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_0"));
			REQUIRE(grid && fade && note && studio_btn && status && turn_on && cut_pad);
			REQUIRE(grid->isVisible() && fade->isVisible() && fade->isEnabled() && cut_pad->isEnabled());
			REQUIRE(!note->isVisible() && !studio_btn->isVisible() && !turn_on->isVisible());
			REQUIRE(status->isVisible() &&
				status->height() > 0); /* its line is always there: nothing jumps */
			REQUIRE(status->mapTo(sd, QPoint(0, 0)).y() < cut_pad->mapTo(sd, QPoint(0, 0)).y());
			/* U1-11: the dock's text is OBS's own size (nothing fixes 10 or 11 px), and no button is lower than
			 * 28 px */
			REQUIRE(fade->fontInfo().pixelSize() == sd->fontInfo().pixelSize());
			REQUIRE(status->fontInfo().pixelSize() == sd->fontInfo().pixelSize());
			for (QPushButton *b : sd->findChildren<QPushButton *>()) {
				if (b->isVisible()) {
					REQUIRE(b->height() >= 28);
				}
			}
			const QPoint fade_at = fade->mapTo(sd, QPoint(0, 0));

			/* U1-03: PROGRAM and PREVIEW are two lines, each with its word, and the largest text on the dock */
			auto *on_air = sd->findChild<QLabel *>(QStringLiteral("mfdDeskOnAir"));
			auto *preview = sd->findChild<QLabel *>(QStringLiteral("mfdDeskPreview"));
			REQUIRE(on_air && preview && on_air->isVisible() && preview->isVisible());
			REQUIRE(on_air->text() == QStringLiteral("PROGRAM  Red"));
			REQUIRE(preview->text() == QStringLiteral("PREVIEW  Blue"));
			REQUIRE(preview->mapTo(sd, QPoint(0, 0)).y() > on_air->mapTo(sd, QPoint(0, 0)).y());
			for (QLabel *l : sd->findChildren<QLabel *>()) {
				if (l != on_air && l != preview && l->isVisible()) {
					REQUIRE(l->fontInfo().pixelSize() < on_air->fontInfo().pixelSize());
				}
			}
			{
				/* U1-04: the framed pads say what they do: a cut mark, then the fade's length in beats */
				const QStringList want = {QString(QChar(0x2702)), QStringLiteral("32"),
							  QStringLiteral("16"),   QStringLiteral("8"),
							  QStringLiteral("4"),    QStringLiteral("2"),
							  QStringLiteral("1"),    QString(QChar(0x00BD))};
				for (int i = 0; i < 8; ++i) {
					auto *p =
						sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_%1").arg(i));
					REQUIRE(p && p->text() == want.at(i));
					REQUIRE(p->fontMetrics().horizontalAdvance(p->text()) <=
						30 - 4); /* the pad's least width */
				}
				REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_0"))
						->toolTip()
						.startsWith(QStringLiteral("Cut Preview to Program")));
				REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_1"))
						->toolTip()
						.contains(QStringLiteral("Below 96 BPM, OBS caps this fade at 20 s")));
				REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_3"))->toolTip() ==
					QStringLiteral("Fade Preview to Program over 8 beats"));
				/* 1 and 1/2 beat: their own texts, no "1 beats" */
				REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_6"))->toolTip() ==
					QStringLiteral("Fade Preview to Program over 1 beat"));
				REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_0_7"))->toolTip() ==
					QString::fromUtf8("Fade Preview to Program over \xC2\xBD beat"));
				/* the other rows carry no text: their row name says what they do */
				REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskPad_1_0"))
						->text()
						.isEmpty());
			}
			{
				/* the scene buttons mark the two scenes with a dot and a ring, not by colour alone */
				int dots = 0, rings = 0;
				for (QPushButton *b : sd->findChildren<QPushButton *>()) {
					dots += b->text().startsWith(QChar(0x25CF)) ? 1 : 0;
					rings += b->text().startsWith(QChar(0x25CB)) ? 1 : 0;
				}
				REQUIRE(dots == 1 && rings == 1);
			}

			/* Preview and Program the same scene: the grey pads and the status line say so */
			mfd_engine_set_test_frontend_state(&eng, true, true, "Red", "Red", true);
			again();
			REQUIRE(fade->isVisible() && !fade->isEnabled() && !cut_pad->isEnabled());
			REQUIRE(cut_pad->toolTip().startsWith(
				QStringLiteral("Preview and Program are the same scene.")));
			REQUIRE(status->text().startsWith(QStringLiteral("Preview and Program are the same scene.")));

			/* Studio Mode off */
			mfd_engine_set_test_frontend_state(&eng, true, false, "", "Red", true);
			again();
			REQUIRE(fade->isVisible() && !fade->isEnabled());
			REQUIRE(fade->mapTo(sd, QPoint(0, 0)).x() == fade_at.x()); /* it does not slide */
			REQUIRE(fade->toolTip() == QStringLiteral("Studio Mode is off."));
			REQUIRE(on_air->isVisible() && !preview->isVisible()); /* no Preview without Studio Mode */
			REQUIRE(cut_pad->toolTip() == QStringLiteral("Studio Mode is off."));
			REQUIRE(note->isVisible() && note->text() == QStringLiteral("Studio Mode is off."));
			REQUIRE(studio_btn->isVisible() && studio_btn->text() == QStringLiteral("Turn on Studio Mode"));
			studio_btn->click();
			pump_ui();
			REQUIRE(mfd_engine_is_studio_mode_active(&eng));
			REQUIRE(!note->isVisible() && !studio_btn->isVisible());
			mfd_engine_set_test_frontend_state(&eng, true, true, "Blue", "Red", true);

			/* Learn or Set up running: the pads wait, the grid stays (no flashing, no resize) */
			eng.learning_slot_index = 0;
			again();
			REQUIRE(grid->isVisible() && !cut_pad->isEnabled());
			REQUIRE(status->text() ==
				QStringLiteral("The pads wait while MIDI Learn or Set up is running."));
			eng.learning_slot_index = -1;
			/* loading: the same */
			eng.frontend_finished_loading = false;
			again();
			REQUIRE(grid->isVisible());
			eng.frontend_finished_loading = true;

			/* the pads switched off: the grid goes, Fade and Blackout stay, and one click turns them on */
			eng.vj_disabled = true;
			again();
			REQUIRE(!grid->isVisible() && fade->isVisible());
			REQUIRE(sd->findChild<QPushButton *>(QStringLiteral("mfdDeskBlackoutBtn"))->isVisible());
			REQUIRE(status->text() == QStringLiteral("The APC40 pads are turned off."));
			REQUIRE(turn_on->isVisible() && turn_on->text() == QStringLiteral("Turn on"));
			turn_on->click();
			pump_ui();
			REQUIRE(!eng.vj_disabled && grid->isVisible() && !turn_on->isVisible());

			/* U1-09: the guide to the pads is on the dock (its "?" button), not three paragraphs on the Advanced
			 * tab; it uses the dock's own words and shows the version in its title */
			{
				auto *help_btn = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpBtn"));
				REQUIRE(help_btn && help_btn->isVisible() && help_btn->text() == QStringLiteral("?"));
				REQUIRE(help_btn->mapTo(sd, QPoint(0, 0)).y() < on_air->mapTo(sd, QPoint(0, 0)).y());
				/* owner decision 2026-11-29: "?" works offline. It opens the dock's own guide every time, never
				 * the browser; the guide's first line is a "More help on the web" link to the help home's
				 * Fadester Desk page (MFD_HELP_WEB_LIVE 1 in src/core/help-url.h) in the language OBS runs in */
				REQUIRE(mfd_help_desk_web_live());
				REQUIRE(help_btn->toolTip() == QStringLiteral("What the pads do"));
				const QString help_base =
					QStringLiteral("https://jbrick2070.github.io/streamdeck-fadester/help/");
				/* no guide anywhere: not under the dock's window, and not as a window of its own */
				auto no_guide = [&]() {
					if (sd->window()->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog"))) {
						return false;
					}
					const QWidgetList tops = QApplication::topLevelWidgets();
					return std::none_of(tops.begin(), tops.end(), [](QWidget *w) {
						return w->objectName() == QStringLiteral("mfdDeskHelpDialog");
					});
				};
				REQUIRE(no_guide());
				/* German OBS, through the dock's real browser call: QDesktopServices::openUrl, which
				 * setUrlHandler sends to UrlCatcher::open (it records the URL; no browser starts). "?" opens
				 * the guide and no browser */
				static const char *help_locale = "de-DE";
				mfd_desk_dock_set_help_hooks_for_test([]() { return help_locale; }, nullptr);
				UrlCatcher browser;
				QDesktopServices::setUrlHandler(QStringLiteral("https"), &browser, "open");
				help_btn->click();
				pump_ui();
				REQUIRE(browser.urls.isEmpty());
				auto *help = sd->window()->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog"));
				REQUIRE(help && help->isVisible());
				REQUIRE(help->windowTitle() ==
					QStringLiteral("Midi Fadester ") + QString::fromUtf8(PLUGIN_VERSION) +
						QString::fromUtf8(" \xE2\x80\x94 What the pads do"));
				auto *pads_label = help->findChild<QLabel *>(QStringLiteral("mfdDeskHelpPads"));
				const QString pads_text = pads_label->text();
				REQUIRE(pads_text.contains(QStringLiteral("Reset (Clip Stop on the APC40)")));
				REQUIRE(pads_text.contains(QString::fromUtf8("32, 16, 8, 4, 2, 1 or \xC2\xBD beats")));
				REQUIRE(!pads_text.contains(QStringLiteral("punch")) &&
					!pads_text.contains(QStringLiteral("bars")));
				REQUIRE(help->findChild<QLabel *>(QStringLiteral("mfdDeskHelpScenes"))
						->text()
						.contains(QStringLiteral("Blackout (Session)")));
				REQUIRE(help->findChild<QLabel *>(QStringLiteral("mfdDeskHelpSpeed")) != nullptr);
				REQUIRE(help->findChild<QLabel *>(QStringLiteral("mfdDeskHelpSpeed"))
						->text()
						.contains(QStringLiteral("Shift + Play")));
				/* the web link: at the top of the guide, above the pads text, its whole text shown */
				auto *web = help->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpWeb"));
				REQUIRE(web && web->isVisible());
				REQUIRE(web->text() == QStringLiteral("More help on the web"));
				REQUIRE(web->toolTip() ==
					QStringLiteral(
						"Open the Fadester Desk page of Fadester Help in your web browser"));
				REQUIRE(web->mapTo(help, QPoint(0, 0)).y() < pads_label->mapTo(help, QPoint(0, 0)).y());
				REQUIRE(web->width() >= web->fontMetrics().horizontalAdvance(web->text()));
				REQUIRE(web->geometry().right() < help->width() && help->width() <= 560);
				/* the link never takes Enter or Return, nor the first focus: Close is the default button
				 * and has the focus; the link shows a ring when it is tabbed to */
				auto *close_btn = help->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpClose"));
				REQUIRE(close_btn && close_btn->isDefault());
				REQUIRE(!web->autoDefault() && !web->isDefault());
				REQUIRE(help->focusWidget() == close_btn);
				REQUIRE(web->focusPolicy() & Qt::TabFocus);
				REQUIRE(web->styleSheet().contains(QStringLiteral(":focus")));
				/* the link opens the German page through the real browser call; the guide stays open */
				web->click();
				pump_ui();
				QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
				REQUIRE(browser.urls ==
					QStringList{help_base + QStringLiteral("de/fadester-desk.html")});
				REQUIRE(help->isVisible());
				/* from here the browser is a test function that records the URL and says whether it opened
				 * (the second hook), so a failed open can be forced without depending on how Qt fails */
				static QStringList opened_urls;
				static bool browser_opens = true;
				auto record_url = [](const char *url) {
					opened_urls << QString::fromUtf8(url);
					return browser_opens;
				};
				help_locale = "zh-TW"; /* Traditional Chinese OBS: the zh-TW page */
				mfd_desk_dock_set_help_hooks_for_test([]() { return help_locale; }, record_url);
				web->click();
				pump_ui();
				REQUIRE(opened_urls ==
					QStringList{help_base + QStringLiteral("zh-TW/fadester-desk.html")});
				/* OBS's own locale (no OBS core runs in this test program: English) */
				mfd_desk_dock_set_help_hooks_for_test(nullptr, record_url);
				web->click();
				pump_ui();
				REQUIRE(opened_urls.size() == 2 &&
					opened_urls.back() == help_base + QStringLiteral("en/fadester-desk.html"));
				/* "?" again never tries the browser */
				help_btn->click();
				pump_ui();
				REQUIRE(opened_urls.size() == 2);
				/* when no browser opens, a box says so and gives the address; the guide stays open */
				browser_opens = false;
				help_locale = "de-DE";
				mfd_desk_dock_set_help_hooks_for_test([]() { return help_locale; }, record_url);
				g_help_box_text.clear();
				close_next_help_box();
				web->click();
				pump_ui();
				REQUIRE(opened_urls.size() == 3 &&
					opened_urls.back() == help_base + QStringLiteral("de/fadester-desk.html"));
				REQUIRE(g_help_box_text == QStringLiteral("No web browser opened. The help is at ") +
								   help_base + QStringLiteral("de/fadester-desk.html"));
				REQUIRE(g_help_box_parent == help && g_help_box_selectable && g_help_box_plain);
				REQUIRE(g_help_box_title == QStringLiteral("Midi Fadester ") +
								    QString::fromUtf8(PLUGIN_VERSION) +
								    QString::fromUtf8(" \xE2\x80\x94 Help"));
				REQUIRE(help->isVisible());
				/* Enter on the link (tabbed to) closes the guide through its default button, Close, and
				 * opens no browser */
				{
					QPointer<QDialog> enter_guide(help);
					web->setFocus();
					QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
					QApplication::sendEvent(web, &enter);
					pump_ui();
					REQUIRE(enter_guide.isNull() && no_guide() && opened_urls.size() == 3);
					help_btn->click();
					pump_ui();
					help = sd->window()->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog"));
					REQUIRE(help && help->isVisible() && opened_urls.size() == 3);
					web = help->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpWeb"));
					REQUIRE(web);
				}
				/* a second "?" brings back the same window, also from minimized, without the browser */
				QPointer<QDialog> help_ptr(help);
				help->showMinimized();
				pump_ui();
				/* the window state says minimized (the offscreen platform keeps the flag as a desktop does) */
				REQUIRE(help_ptr->isMinimized() && (help_ptr->windowState() & Qt::WindowMinimized));
				help_btn->click();
				pump_ui();
				REQUIRE(help_ptr == help && help_ptr->isVisible() && !help_ptr->isMinimized() &&
					!(help_ptr->windowState() & Qt::WindowMinimized));
				REQUIRE(sd->window()
						->findChildren<QDialog *>(QStringLiteral("mfdDeskHelpDialog"))
						.size() == 1);
				REQUIRE(opened_urls.size() == 3);
				/* its Close button closes and deletes it (WA_DeleteOnClose), and the next click opens a new
				 * one cleanly */
				help->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpClose"))->click();
				pump_ui();
				REQUIRE(help_ptr.isNull() && no_guide());
				help_btn->click();
				pump_ui();
				REQUIRE(opened_urls.size() == 3);
				QPointer<QDialog> help_again(
					sd->window()->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog")));
				REQUIRE(help_again && help_again->isVisible() &&
					help_again->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpWeb")) !=
						nullptr);
				help_again->close();
				pump_ui();
				REQUIRE(help_again.isNull() && no_guide());

				/* a dock inside a window (as OBS docks it): the guide's parent is that window, and it goes
				 * when the dock is deleted while it is open */
				{
					auto *host = new QWidget();
					host->resize(600, 560);
					QWidget *hd = mfd_desk_dock_create(&eng, host);
					host->show();
					pump_ui();
					auto *hbtn = hd->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpBtn"));
					REQUIRE(hbtn);
					hbtn->click();
					pump_ui();
					REQUIRE(opened_urls.size() == 3);
					QPointer<QDialog> hguide(
						host->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog")));
					REQUIRE(hguide && hguide->isVisible() && hguide->parentWidget() == host);
					delete hd;
					pump_ui();
					REQUIRE(hguide.isNull() && no_guide());
					/* the dock (and so its guide) deleted while the browser is being opened (window messages
					 * can run then): the link stops there, no box and no use of the deleted guide */
					static QPointer<QWidget> doomed;
					doomed = mfd_desk_dock_create(&eng, host);
					doomed->show();
					pump_ui();
					doomed->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpBtn"))->click();
					pump_ui();
					QPointer<QDialog> dguide(
						host->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog")));
					REQUIRE(dguide && dguide->isVisible());
					auto delete_dock = [](const char *url) {
						opened_urls << QString::fromUtf8(url);
						delete doomed.data();
						return false;
					};
					mfd_desk_dock_set_help_hooks_for_test([]() { return help_locale; },
									      delete_dock);
					/* a box would block here: one that shows (even late) is closed and counted */
					g_help_boxes_seen = 0;
					watch_help_boxes(30);
					dguide->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpWeb"))->click();
					pump_ui();
					REQUIRE(doomed.isNull() && dguide.isNull() && opened_urls.size() == 4 &&
						no_guide());
					while (!g_help_box_watch_done) {
						QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
					}
					REQUIRE(g_help_boxes_seen == 0);
					/* the dock (and so the guide, the box's parent) deleted while the "no browser" box is
					 * open: the box goes with them, and the link returns without touching any of them */
					doomed = mfd_desk_dock_create(&eng, host);
					doomed->show();
					pump_ui();
					doomed->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpBtn"))->click();
					pump_ui();
					QPointer<QDialog> bguide(
						host->findChild<QDialog *>(QStringLiteral("mfdDeskHelpDialog")));
					REQUIRE(bguide && bguide->isVisible());
					mfd_desk_dock_set_help_hooks_for_test([]() { return help_locale; }, record_url);
					static QPointer<QMessageBox> open_box;
					on_next_help_box([](QMessageBox *box) {
						open_box = box;
						delete doomed.data();
					});
					bguide->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpWeb"))->click();
					pump_ui();
					REQUIRE(opened_urls.size() == 5);
					REQUIRE(doomed.isNull() && bguide.isNull() && open_box.isNull() &&
						find_help_box() == nullptr && no_guide());
					delete host;
					pump_ui();
					/* the deleted docks told the engine the desk is hidden: sd is still on screen */
					mfd_engine_set_desk_visible(&eng, sd->isVisible());
				}

				/* every language: "?" names the guide, the guide's title, the link and its tip are translated
				 * (not left in English) and fit the guide, and the link opens the Fadester Desk page in that
				 * language: each locale file's help folder is written out here, not worked out by the code
				 * under test */
				{
					const QDir locale_dir =
						QFileInfo(QString::fromUtf8(MFD_TEST_LOCALE_FILE)).dir();
					const QStringList files = locale_dir.entryList({QStringLiteral("*.ini")},
										       QDir::Files, QDir::Name);
					REQUIRE(files.size() == 13);
					static QByteArray guide_tag;
					browser_opens = true;
					QStringList bad_guide;
					const QString en_title = QStringLiteral("What the pads do");
					const QString en_web = QStringLiteral("More help on the web");
					const QString en_tip = QStringLiteral(
						"Open the Fadester Desk page of Fadester Help in your web browser");
					for (const QString &file : files) {
						guide_tag = QFileInfo(file).completeBaseName().toUtf8();
						const QString folder = help_folder_for(guide_tag);
						if (folder.isEmpty()) {
							bad_guide << QStringLiteral("%1: no help folder written out")
									     .arg(file);
							continue;
						}
						const bool english = file == QStringLiteral("en-US.ini");
						g_lang_lookup = text_lookup_create(
							locale_dir.filePath(file).toUtf8().constData());
						REQUIRE(g_lang_lookup != nullptr);
						mfd_text_set_lookup(lang_locale_text);
						mfd_desk_dock_set_help_hooks_for_test(
							[]() { return guide_tag.constData(); }, record_url);
						const QString want_title = QString::fromUtf8(
							mfd_text("Desk.Help.Title", "What the pads do"));
						const QString want_web = QString::fromUtf8(
							mfd_text("Desk.Help.Web", "More help on the web"));
						const QString want_tip = QString::fromUtf8(mfd_text(
							"Desk.Help.WebTip", "Open the Fadester Desk page of Fadester "
									    "Help in your web browser"));
						if (!english && (want_title == en_title || want_web == en_web ||
								 want_tip == en_tip))
							bad_guide << QStringLiteral("%1: left in English").arg(file);
						auto *lhost = new QWidget();
						lhost->resize(600, 560);
						QWidget *ld = mfd_desk_dock_create(&eng, lhost);
						lhost->show();
						pump_ui();
						auto *lbtn =
							ld->findChild<QPushButton *>(QStringLiteral("mfdDeskHelpBtn"));
						if (lbtn->toolTip() != want_title)
							bad_guide << QStringLiteral("%1: ? tip is %2")
									     .arg(file, lbtn->toolTip());
						const qsizetype before = opened_urls.size();
						lbtn->click();
						pump_ui();
						auto *lguide = lhost->findChild<QDialog *>(
							QStringLiteral("mfdDeskHelpDialog"));
						auto *lweb = lguide ? lguide->findChild<QPushButton *>(
									      QStringLiteral("mfdDeskHelpWeb"))
								    : nullptr;
						if (opened_urls.size() != before || !lguide || !lguide->isVisible() ||
						    !lweb) {
							bad_guide
								<< QStringLiteral("%1: ? did not open the guide alone")
									   .arg(file);
						} else {
							if (!lguide->windowTitle().endsWith(want_title))
								bad_guide << QStringLiteral("%1: guide title %2")
										     .arg(file, lguide->windowTitle());
							if (lweb->text() != want_web || lweb->toolTip() != want_tip)
								bad_guide << QStringLiteral("%1: link %2 / %3")
										     .arg(file, lweb->text(),
											  lweb->toolTip());
							if (!lweb->isVisible() ||
							    lweb->width() < lweb->fontMetrics().horizontalAdvance(
										    lweb->text()) ||
							    lweb->geometry().right() >= lguide->width() ||
							    lguide->width() > 560)
								bad_guide
									<< QStringLiteral(
										   "%1: link is %2 px (right edge %3) in a "
										   "%4 px guide")
										   .arg(file)
										   .arg(lweb->width())
										   .arg(lweb->geometry().right())
										   .arg(lguide->width());
							/* opened from the keyboard: tabbed to, then Space */
							lweb->setFocus();
							QKeyEvent space_down(QEvent::KeyPress, Qt::Key_Space,
									     Qt::NoModifier, QStringLiteral(" "));
							QApplication::sendEvent(lweb, &space_down);
							QKeyEvent space_up(QEvent::KeyRelease, Qt::Key_Space,
									   Qt::NoModifier, QStringLiteral(" "));
							QApplication::sendEvent(lweb, &space_up);
							pump_ui();
							const QString want = help_base + folder +
									     QStringLiteral("/fadester-desk.html");
							if (opened_urls.size() != before + 1 ||
							    opened_urls.back() != want)
								bad_guide << QStringLiteral("%1: link opened %2")
										     .arg(file,
											  opened_urls.value(
												  opened_urls.size() -
												  1));
						}
						delete lhost;
						pump_ui();
						mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
						mfd_text_set_lookup(test_locale_text);
						text_lookup_destroy(g_lang_lookup);
						g_lang_lookup = nullptr;
					}
					mfd_engine_set_desk_visible(&eng, sd->isVisible());
					for (const QString &b : bad_guide) {
						std::fprintf(stderr, "desk guide: %s\n", b.toUtf8().constData());
					}
					REQUIRE(bad_guide.isEmpty());
				}
				mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
				std::unique_ptr<QDialog> adlg(mfd_ui_create_settings_dialog(&eng, nullptr));
				REQUIRE(adlg->findChild<QLabel *>(QStringLiteral("mfdAdvVjLegend")) == nullptr);
				REQUIRE(adlg->findChild<QLabel *>(QStringLiteral("mfdAdvVjScenesLegend")) == nullptr);
			}

			/* U1-01: a gear on the dock's first line opens the settings (whatever opener is registered) */
			{
				static int opened = 0;
				auto *gear = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskGearBtn"));
				REQUIRE(gear && gear->isVisible() &&
					gear->toolTip() == QStringLiteral("Midi Fadester settings"));
				REQUIRE(!gear->isEnabled()); /* no settings dialog registered yet */
				mfd_desk_dock_set_settings_opener([]() { ++opened; });
				again();
				REQUIRE(gear->isEnabled());
				gear->click();
				REQUIRE(opened == 1);
				mfd_desk_dock_set_settings_opener(nullptr);
				again();
			}

			/* U1-14: a fader that waits to pick up shows it on its bar: amber, with the marker where it starts to
			 * act, and the sentence in its tooltip */
			{
				struct mfd_fader_slot &s1 = eng.fader_slots[1];
				const struct mfd_takeover was_takeover = s1.takeover;
				auto *f0 = sd->findChild<QWidget *>(QStringLiteral("mfdDeskFader_0"));
				auto *f1 = sd->findChild<QWidget *>(QStringLiteral("mfdDeskFader_1"));
				REQUIRE(f0 && f1 && s1.enabled && s1.target_type != MFD_TARGET_UNASSIGNED);
				s1.takeover.has_last_fader = true;
				s1.takeover.state = MFD_TAKEOVER_WAITING;
				s1.takeover.hint = MFD_HINT_MOVE_UP;
				s1.takeover.polarity_reversed = false;
				s1.takeover.target_obs = 1.0f;
				again();
				REQUIRE(f0->property("showingPickup").toBool());
				REQUIRE(f0->property("pickupPermille").toInt() == 1000);
				REQUIRE(f0->toolTip().endsWith(QStringLiteral("Move the fader up to 100% to start.")));
				s1.takeover.has_last_fader = false; /* its position not seen yet: nothing to say */
				again();
				REQUIRE(!f0->property("showingPickup").toBool());
				s1.takeover = was_takeover;
				again();
				REQUIRE(f0->property("showingPickup").toBool() ==
					(was_takeover.has_last_fader && was_takeover.state == MFD_TAKEOVER_WAITING &&
					 was_takeover.hint != MFD_HINT_NONE));
			}

			/* U1-13: the video speed rows show only when switched on, on the Advanced tab */
			{
				auto *video = sd->findChild<QWidget *>(QStringLiteral("mfdDeskVideoBox"));
				std::unique_ptr<QDialog> vdlg(mfd_ui_create_settings_dialog(&eng, nullptr));
				auto *check = must_find<QCheckBox>(vdlg.get(), QStringLiteral("mfdAdvDeskVideoCheck"));
				REQUIRE(video);
				const bool was_video = eng.desk_video_controls;
				mfd_engine_set_desk_video_controls(&eng, false);
				again();
				REQUIRE(!video->isVisible());
				REQUIRE(sd->findChild<QWidget *>(QStringLiteral("mfdDeskSpeedDial"))->isHidden() ||
					!sd->findChild<QWidget *>(QStringLiteral("mfdDeskSpeedDial"))->isVisible());
				check->setChecked(false);
				check->setChecked(true); /* the user ticks it */
				REQUIRE(eng.desk_video_controls);
				again();
				REQUIRE(video->isVisible());
				REQUIRE(sd->findChild<QWidget *>(QStringLiteral("mfdDeskSpeedDial"))->isVisible());
				auto *loop_btn = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskVjsterLoop"));
				REQUIRE(loop_btn && loop_btn->isVisible());
				REQUIRE(loop_btn->text() == QStringLiteral("Loop"));
				REQUIRE(loop_btn->toolTip() ==
					QStringLiteral("Loop or unloop the video. On the APC40: Shift + Play."));
				eng.desk_video_controls = was_video;
			}

			/* the chosen APC40 is missing: the reason and Reconnect on top, in yellow, the grid gone */
			eng.midi_dev.is_open = false;
			again();
			auto *reconnect = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskReconnect"));
			auto *presence = sd->findChild<QLabel *>(QStringLiteral("mfdDeskPresence"));
			auto *title = sd->findChild<QLabel *>(QStringLiteral("mfdDeskTitle"));
			REQUIRE(reconnect && presence && title);
			REQUIRE(reconnect->isVisible() && !grid->isVisible() && !presence->isVisible());
			REQUIRE(title->text().startsWith(QStringLiteral("APC40 mkII not connected")));
			REQUIRE(status->text() ==
				QStringLiteral("Plug in APC40 mkII, then click Reconnect on the right."));
			REQUIRE(status->styleSheet().contains(QStringLiteral("#fde68a")));
			REQUIRE(reconnect->mapTo(sd, QPoint(0, 0)).y() < fade->mapTo(sd, QPoint(0, 0)).y());

			/* onboarding v2, decision 6: any controller, or none */
			{
				char was_cfg[sizeof(eng.configured_device_name)];
				char was_last[sizeof(eng.last_device_name)];
				std::memcpy(was_cfg, eng.configured_device_name, sizeof(was_cfg));
				std::memcpy(was_last, eng.last_device_name, sizeof(was_last));
				const bool was_chosen = eng.layout_chosen;
				const struct mfd_presence was_presence = eng.presence;
				eng.configured_device_name[0] = '\0';
				eng.last_device_name[0] = '\0';
				eng.layout_chosen = false;
				mfd_presence_init(&eng.presence);
				/* nothing chosen and nothing used before: neutral, no yellow, no Reconnect, no APC40 words */
				again();
				REQUIRE(title->text().startsWith(QStringLiteral("No MIDI controller selected")));
				REQUIRE(!title->text().contains(QStringLiteral("APC40")));
				REQUIRE(!reconnect->isVisible() && status->text().isEmpty() && !presence->isVisible());
				/* a Stream Deck and Fadester Companion say hello: one quiet line under the status */
				struct mfd_presence_request hello = {};
				hello.app = MFD_PRESENCE_STREAMDECK;
				hello.ttl_ms = 10000;
				mfd_engine_note_presence(&eng, &hello);
				hello.app = MFD_PRESENCE_COMPANION;
				mfd_engine_note_presence(&eng, &hello);
				again();
				REQUIRE(presence->isVisible() &&
					presence->text() == QString::fromUtf8("Stream Deck connected \xC2\xB7 Fadester "
									      "Companion connected"));
				REQUIRE(presence->mapTo(sd, QPoint(0, 0)).y() > status->mapTo(sd, QPoint(0, 0)).y());
				/* a port used before, with a controller app present: said in grey, Reconnect without yellow */
				std::snprintf(eng.last_device_name, sizeof(eng.last_device_name), "nanoKONTROL2");
				again();
				REQUIRE(title->text().startsWith(QStringLiteral("nanoKONTROL2 not connected")));
				REQUIRE(reconnect->isVisible() && status->text().isEmpty());
				REQUIRE(!status->styleSheet().contains(QStringLiteral("#fde68a")));
				/* ... and without one: the yellow warning, as the device is expected */
				mfd_presence_init(&eng.presence);
				again();
				REQUIRE(!presence->isVisible() && reconnect->isVisible());
				REQUIRE(status->text() ==
					QStringLiteral("Plug in nanoKONTROL2, then click Reconnect on the right."));
				/* a layout picked on purpose warns even with a controller app present */
				eng.last_device_name[0] = '\0';
				eng.layout_chosen = true;
				mfd_engine_note_presence(&eng, &hello);
				again();
				REQUIRE(title->text().startsWith(QStringLiteral("APC40 mkII not connected")));
				REQUIRE(status->styleSheet().contains(QStringLiteral("#fde68a")) &&
					reconnect->isVisible());
				/* another controller open: its own name, and the pads said to be the APC40's, in grey */
				eng.midi_dev.is_open = true;
				char was_open_name[sizeof(eng.midi_dev.opened_name)];
				std::memcpy(was_open_name, eng.midi_dev.opened_name, sizeof(was_open_name));
				std::snprintf(eng.midi_dev.opened_name, sizeof(eng.midi_dev.opened_name),
					      "Launch Control XL");
				again();
				REQUIRE(title->text().startsWith(QStringLiteral("Launch Control XL connected")));
				REQUIRE(!reconnect->isVisible() && !grid->isVisible());
				REQUIRE(status->text().startsWith(
					QStringLiteral("The pad grid is for the APC40 mkII.")));
				REQUIRE(!status->styleSheet().contains(QStringLiteral("#fde68a")));
				/* the APC40's pads switched off say so only with an APC40 there */
				eng.vj_disabled = true;
				again();
				REQUIRE(status->text().startsWith(
					QStringLiteral("The pad grid is for the APC40 mkII.")));
				eng.vj_disabled = false;
				std::memcpy(eng.midi_dev.opened_name, was_open_name, sizeof(was_open_name));
				eng.midi_dev.is_open = false;
				std::memcpy(eng.configured_device_name, was_cfg, sizeof(was_cfg));
				std::memcpy(eng.last_device_name, was_last, sizeof(was_last));
				eng.layout_chosen = was_chosen;
				eng.presence = was_presence;
				again();
			}

			/* U1-06 (c): without the APC40 the scene buttons still work from the mouse: a click puts the scene in
			 * Preview. They stay lit while Learn runs too (pads_on is false then, and the grid must not flash) */
			{
				const struct mfd_scene_graph_ops *was_ops = eng.scene_graph_ops;
				struct mfd_scene_graph_ops ops_with_cmds = *was_ops;
				ops_with_cmds.run_vj_command = dock_fake_run_command;
				eng.scene_graph_ops = &ops_with_cmds;
				auto *scene_c = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskScene_2"));
				auto *scene_air = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskScene_0"));
				auto *scene_none = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskScene_3"));
				REQUIRE(scene_c && scene_air && scene_none);
				REQUIRE(scene_c->isEnabled() && scene_air->isEnabled() && !scene_none->isEnabled());
				REQUIRE(scene_c->toolTip().startsWith(QStringLiteral("Q&A")));
				g_dock_cmd_count = 0;
				scene_c->click();
				pump_ui();
				mfd_engine_flush_pending_ui_work(&eng);
				REQUIRE(g_dock_cmd_count == 1 && g_dock_cmds[0].kind == MFD_VJ_CMD_PREVIEW &&
					std::strcmp(g_dock_cmds[0].scene, "Q&A") == 0);
				REQUIRE(status->text() ==
					QStringLiteral("Plug in APC40 mkII, then click Reconnect on the right."));
				/* the scene on air: nothing is asked of OBS, and the status line says why */
				g_dock_cmd_count = 0;
				scene_air->click();
				pump_ui();
				mfd_engine_flush_pending_ui_work(&eng);
				REQUIRE(g_dock_cmd_count == 0);
				REQUIRE(status->text() == QStringLiteral("That scene is in Program already."));
				/* with the APC40 back and Learn running, the grid stays and so do the scene buttons */
				eng.midi_dev.is_open = true;
				const int was_learning = eng.learning_slot_index;
				eng.learning_slot_index = 6;
				again();
				REQUIRE(grid->isVisible() && !cut_pad->isEnabled());
				REQUIRE(scene_c->isEnabled());
				g_dock_cmd_count = 0;
				scene_c->click();
				pump_ui();
				mfd_engine_flush_pending_ui_work(&eng);
				REQUIRE(g_dock_cmd_count == 1);
				eng.learning_slot_index = was_learning;
				eng.vj_preview_asked[0] = '\0';
				eng.scene_graph_ops = was_ops;
				eng.midi_dev.is_open = false;
				again();
			}
			eng.midi_dev.is_open = true;

			/* 1.8.0: the dock's Loop button emits vjster.loop.video and shows unconfirmed status feedback */
			{
				const bool was_video = eng.desk_video_controls;
				mfd_engine_set_desk_video_controls(&eng, true);
				again();
				auto *loop_btn = sd->findChild<QPushButton *>(QStringLiteral("mfdDeskVjsterLoop"));
				REQUIRE(loop_btn && loop_btn->isVisible() && loop_btn->isEnabled());
				struct LoopCapture {
					int count = 0;
					QString last_action;
				} cap;
				mfd_vendor_set_event_sink(
					[](const char *event_name, obs_data_t *event_data, void *ud) {
						auto *c = static_cast<LoopCapture *>(ud);
						if (event_name && std::strcmp(event_name, "vjster_action") == 0) {
							++c->count;
							c->last_action = QString::fromUtf8(
								obs_data_get_string(event_data, "action"));
						}
					},
					&cap);
				loop_btn->click();
				pump_ui();
				mfd_vendor_set_event_sink(nullptr, nullptr);
				REQUIRE(cap.count == 1 && cap.last_action == QStringLiteral("vjster.loop.video"));
				REQUIRE(status->text() ==
					QStringLiteral("Last request from this dock: Loop (unconfirmed)"));
				eng.desk_video_controls = was_video;
			}

			sd->hide();
			delete sd;
			eng.cached_scene_count = was_scene_count;
			mfd_engine_set_test_frontend_state(&eng, true, was_studio, was_preview, was_program, true);
		}
		/* every language: no button or row name is cut off at a normal dock size (scene and column names elide on
		 * purpose); German and Russian are saved for a look */
		const QDir desk_locale_dir = QFileInfo(QString::fromUtf8(MFD_TEST_LOCALE_FILE)).dir();
		QStringList desk_cut;
		mfd_updater_set_latest_for_test("99.0.0");
		bool dock_upd_clicked = false;
		for (const QString &file :
		     desk_locale_dir.entryList({QStringLiteral("*.ini")}, QDir::Files, QDir::Name)) {
			g_lang_lookup = text_lookup_create(desk_locale_dir.filePath(file).toUtf8().constData());
			REQUIRE(g_lang_lookup != nullptr);
			mfd_text_set_lookup(lang_locale_text);
			/* five looks: the show; both emergency bars on; the same at the dock's narrowest (its 380 px body, U1-11);
			 * at its narrowest with Shift held, when the row names change; and at its narrowest with the MIDI
			 * controller gone, Reconnect showing and every controller app connected (onboarding v2) */
			for (int look = 0; look < 5; ++look) {
				const bool emergency = look == 1 || look == 2;
				const bool gone = look == 4;
				const bool was_open = eng.midi_dev.is_open;
				char was_cfg[sizeof(eng.configured_device_name)];
				std::memcpy(was_cfg, eng.configured_device_name, sizeof(was_cfg));
				if (gone) {
					eng.midi_dev.is_open = false;
					std::snprintf(eng.configured_device_name, sizeof(eng.configured_device_name),
						      "MIDIIN2 (APC40 mkII)");
					struct mfd_presence_request hello = {};
					hello.ttl_ms = 30000;
					for (int a = 0; a < (int)MFD_PRESENCE_APP_COUNT; ++a) {
						hello.app = (enum mfd_presence_app)a;
						mfd_engine_note_presence(&eng, &hello);
					}
				}
				eng.vj.shift = look == 3;
				eng.desk_video_controls = look != 1; /* the video speed rows too, wide and narrow */
				if (emergency) {
					mfd_engine_vs_result(&eng, true, MFD_VJ_CMD_VS_PANIC, true, true);
					mfd_blackout_toggle(300);
				}
				QWidget *ld = mfd_desk_dock_create(&eng);
				ld->resize(look >= 2 ? 380 : 560, 760); /* look 4 is narrow too */
				ld->show();
				pump_ui();
				for (QPushButton *b : ld->findChildren<QPushButton *>()) {
					if (!b->isVisible() || (b->objectName().isEmpty() && b->text().isEmpty())) {
						continue;
					}
					if (b->fontMetrics().horizontalAdvance(b->text()) > b->width() - 4) {
						desk_cut << QStringLiteral("%1: button \"%2\" (%3 px)")
								    .arg(file, b->text())
								    .arg(b->width());
					}
				}
				for (QLabel *l : ld->findChildren<QLabel *>()) {
					if (!l->isVisible() || l->wordWrap() ||
					    l->sizePolicy().horizontalPolicy() == QSizePolicy::Ignored ||
					    l->text().isEmpty()) {
						continue;
					}
					if (l->fontMetrics().horizontalAdvance(l->text()) > l->width()) {
						desk_cut << QStringLiteral("%1: label \"%2\" (%3 px)")
								    .arg(file, l->text())
								    .arg(l->width());
					}
				}
				if (file == QStringLiteral("de-DE.ini") || file == QStringLiteral("ru-RU.ini")) {
					QPixmap pm = ld->grab();
					REQUIRE(pm.save(
						QDir(screenshot_dir)
							.filePath(QStringLiteral("desk-") + file.left(5) +
								  (look == 0 ? QString()
									     : QStringLiteral("-look%1").arg(look)) +
								  QStringLiteral(".png")),
						"PNG"));
				}
				auto *upd_lbl = ld->findChild<QLabel *>(QStringLiteral("mfdDeskUpdate"));
				auto *upd_dl = ld->findChild<QPushButton *>(QStringLiteral("mfdDeskUpdateBtn"));
				REQUIRE(upd_lbl && upd_lbl->isVisible() && !upd_lbl->text().isEmpty());
				REQUIRE(upd_dl && upd_dl->isVisible() && upd_dl->height() >= 28);
				if (upd_lbl->heightForWidth(upd_lbl->width()) > upd_lbl->height()) {
					desk_cut << QStringLiteral("%1: wrapped label \"%2\" (%3 px)")
							    .arg(file, upd_lbl->text())
							    .arg(upd_lbl->width());
				}
				if (!dock_upd_clicked && file == QStringLiteral("en-US.ini") && look == 0) {
					static QStringList dock_upd_urls;
					dock_upd_urls.clear();
					mfd_desk_dock_set_help_hooks_for_test(nullptr, [](const char *url) {
						dock_upd_urls << QString::fromUtf8(url);
						return true;
					});
					upd_dl->click();
					pump_ui();
					mfd_desk_dock_set_help_hooks_for_test(nullptr, nullptr);
					REQUIRE(dock_upd_urls ==
						QStringList{QStringLiteral(
							"https://github.com/jbrick2070/midi-fadester/releases/latest")});
					dock_upd_clicked = true;
				}
				if (gone) {
					auto *gone_reconnect =
						ld->findChild<QPushButton *>(QStringLiteral("mfdDeskReconnect"));
					auto *gone_presence =
						ld->findChild<QLabel *>(QStringLiteral("mfdDeskPresence"));
					REQUIRE(gone_reconnect && gone_reconnect->isVisible());
					REQUIRE(gone_presence && gone_presence->isVisible() &&
						!gone_presence->text().isEmpty());
					/* the wrapped lines must fit in height: nothing is drawn past its label */
					for (QLabel *l : {ld->findChild<QLabel *>(QStringLiteral("mfdDeskStatus")),
							  gone_presence}) {
						if (l && l->heightForWidth(l->width()) > l->height()) {
							desk_cut << QStringLiteral("%1: wrapped label \"%2\" (%3 px)")
									    .arg(file, l->text())
									    .arg(l->width());
						}
					}
				}
				ld->hide();
				delete ld;
				if (gone) {
					eng.midi_dev.is_open = was_open;
					std::memcpy(eng.configured_device_name, was_cfg, sizeof(was_cfg));
					mfd_presence_init(&eng.presence);
				}
				if (emergency) {
					mfd_blackout_toggle(300);
					mfd_engine_vs_result(&eng, true, MFD_VJ_CMD_VS_PANIC, true, false);
				}
				eng.vj.shift = false;
				eng.desk_video_controls = false;
			}
			mfd_text_set_lookup(test_locale_text);
			text_lookup_destroy(g_lang_lookup);
			g_lang_lookup = nullptr;
		}
		REQUIRE(dock_upd_clicked);
		mfd_updater_set_latest_for_test(nullptr);
		for (const QString &c : desk_cut) {
			std::fprintf(stderr, "desk text cut off: %s\n", c.toUtf8().constData());
		}
		REQUIRE(desk_cut.isEmpty());
		REQUIRE(!eng.desk_visible);
		eng.setup_session.active = was_setup;
		eng.learning_slot_index = was_learning;
	}

	{
		/* U1-18: the three actions that clear work ask first, and Cancel (the default) keeps everything */
		mfd_engine_cancel_setup_session(&eng);
		std::unique_ptr<QDialog> cdlg(mfd_ui_create_settings_dialog(&eng, nullptr));
		cdlg->setAttribute(Qt::WA_DontShowOnScreen, true);
		cdlg->show();
		pump_ui();
		int with_job = -1;
		for (int i = 1; i <= 9 && with_job < 0; ++i) {
			if (eng.fader_slots[i].enabled && eng.fader_slots[i].target_type != MFD_TARGET_UNASSIGNED) {
				with_job = i;
			}
		}
		REQUIRE(with_job > 0);
		const enum mfd_target_type job = eng.fader_slots[with_job].target_type;

		/* Not used, in the Set up sheet: the one button there that acts without Done */
		must_find<QPushButton>(cdlg.get(), QStringLiteral("mfdStripActionBtn_%1").arg(with_job))->click();
		pump_ui();
		auto *csheet = must_find<QDialog>(cdlg.get(), QStringLiteral("mfdSetupSheet"));
		auto *not_used = must_find<QPushButton>(csheet, QStringLiteral("mfdBtnNotUsed"));
		REQUIRE(not_used->text() == QStringLiteral("Not used"));
		g_confirm_seen = 0;
		answer_next_confirm(false);
		not_used->click();
		pump_ui();
		REQUIRE(g_confirm_seen == 1);
		REQUIRE(g_confirm_text.startsWith(QStringLiteral("Remove the job of ")));
		REQUIRE(g_confirm_title.startsWith(QStringLiteral("Midi Fadester ") +
						   QString::fromUtf8(PLUGIN_VERSION)));
		REQUIRE(!csheet->isHidden());
		REQUIRE(eng.fader_slots[with_job].target_type == job);
		csheet->reject();
		pump_ui();

		/* Reset all strips, on the Advanced tab */
		auto *reset = must_find<QPushButton>(cdlg.get(), QStringLiteral("mfdAdvDefaultsBtn"));
		answer_next_confirm(false);
		reset->click();
		pump_ui();
		REQUIRE(g_confirm_seen == 2);
		REQUIRE(g_confirm_text.startsWith(QStringLiteral("Reset all 18 strips to the ")) ||
			g_confirm_text.startsWith(QStringLiteral("Clear all 18 strips?")));
		REQUIRE(g_confirm_text.endsWith(QStringLiteral("The jobs you gave them are removed.")));
		REQUIRE(eng.fader_slots[with_job].target_type == job); /* Cancel: nothing changed */

		/* ... and confirmed, each does what it did before */
		must_find<QPushButton>(cdlg.get(), QStringLiteral("mfdStripActionBtn_%1").arg(with_job))->click();
		pump_ui();
		csheet = must_find<QDialog>(cdlg.get(), QStringLiteral("mfdSetupSheet"));
		answer_next_confirm(true);
		must_find<QPushButton>(csheet, QStringLiteral("mfdBtnNotUsed"))->click();
		pump_ui();
		REQUIRE(g_confirm_seen == 3);
		REQUIRE(eng.fader_slots[with_job].target_type == MFD_TARGET_UNASSIGNED);
		/* a strip with no job has nothing to lose: no question */
		must_find<QPushButton>(cdlg.get(), QStringLiteral("mfdStripActionBtn_%1").arg(with_job))->click();
		pump_ui();
		csheet = must_find<QDialog>(cdlg.get(), QStringLiteral("mfdSetupSheet"));
		must_find<QPushButton>(csheet, QStringLiteral("mfdBtnNotUsed"))->click();
		pump_ui();
		REQUIRE(g_confirm_seen == 3);

		eng.fader_slots[0].target_type = MFD_TARGET_UNASSIGNED; /* the crossfader's job, to see it come back */
		answer_next_confirm(true);
		reset->click();
		pump_ui();
		REQUIRE(g_confirm_seen == 4);

		/* U1-19: on a strip with no control, step 3 starts Learn by itself and says so; it takes a fader that is
		 * being moved, never a stray message; the Learn button still takes the first message */
		{
			mfd_engine_set_test_frontend_state(&eng, true, true, "Blue", "Red", true);
			const int k = 3;
			mfd_engine_lock(&eng);
			eng.fader_slots[k].addr.type = MFD_MIDI_NONE;
			mfd_engine_mark_ui_dirty(&eng, true);
			mfd_engine_unlock(&eng);
			pump_ui();
			auto to_step3 = [&](int strip) {
				must_find<QPushButton>(cdlg.get(), QStringLiteral("mfdStripActionBtn_%1").arg(strip))
					->click();
				pump_ui();
				auto *sh = must_find<QDialog>(cdlg.get(), QStringLiteral("mfdSetupSheet"));
				must_find<QPushButton>(sh, QStringLiteral("mfdCardSwitchScenes"))->click();
				pump_ui();
				must_find<QPushButton>(sh, QStringLiteral("mfdSetupNextBtn"))->click();
				pump_ui();
				REQUIRE(must_find<QStackedWidget>(sh, QStringLiteral("mfdSetupStack"))->currentIndex() ==
					2);
				return sh;
			};
			auto step = [&]() {
				mfd_engine_tick(&eng, 0.016f);
				pump_ui();
			};
			QDialog *sh = to_step3(k);
			auto *prompt = must_find<QLabel>(sh, QStringLiteral("mfdSetupStep3Prompt"));
			REQUIRE(eng.setup_session.learning && eng.setup_session.learn_auto);
			REQUIRE(prompt->text() == QStringLiteral("Move the fader or knob you want to use."));
			/* a pad pressed */
			mfd_midi_queue_push(&eng.midi_queue, 0x90U | (53U << 8) | (127U << 16), 0U);
			step();
			REQUIRE(eng.setup_session.learning && eng.setup_session.candidate_addr.type == MFD_MIDI_NONE);
			/* one message from a fader that was only brushed */
			push_midi_cc(&eng, 2, 7, 40);
			step();
			REQUIRE(eng.setup_session.learning && eng.setup_session.candidate_addr.type == MFD_MIDI_NONE);
			/* another fader, moved: two values, a repeat, then the third value */
			push_midi_cc(&eng, 5, 7, 10);
			push_midi_cc(&eng, 5, 7, 12);
			push_midi_cc(&eng, 5, 7, 12);
			step();
			REQUIRE(eng.setup_session.learning);
			push_midi_cc(&eng, 5, 7, 15);
			step();
			REQUIRE(!eng.setup_session.learning && !eng.setup_session.learn_auto);
			REQUIRE(eng.setup_session.candidate_addr.type == MFD_MIDI_CC);
			REQUIRE(eng.setup_session.candidate_addr.channel == 5 &&
				eng.setup_session.candidate_addr.number == 7);
			REQUIRE(prompt->text().startsWith(QStringLiteral("Got it: Channel 6, CC 7.")));
			/* the Learn button: the first message, as before */
			must_find<QPushButton>(sh, QStringLiteral("mfdSetupLearnBtn"))->click();
			pump_ui();
			REQUIRE(eng.setup_session.learning && !eng.setup_session.learn_auto);
			push_midi_cc(&eng, 6, 7, 1);
			step();
			REQUIRE(!eng.setup_session.learning && eng.setup_session.candidate_addr.channel == 6);
			sh->reject();
			pump_ui();
			/* a strip that has its control: nothing starts by itself */
			sh = to_step3(2);
			REQUIRE(!eng.setup_session.learning);
			REQUIRE(must_find<QLabel>(sh, QStringLiteral("mfdSetupStep3Prompt"))->text() ==
				QStringLiteral(
					"Move the fader to try it. Nothing changes in OBS until you click Done."));
			sh->reject();
			pump_ui();
		}
		cdlg->close();
		cdlg.reset();
	}
	mfd_engine_destroy_mutex(&eng);
	REQUIRE(g_ui_updater_calls == 0);
	mfd_updater_close();
	QFile::remove(upd_store_file);
	QFile::remove(upd_store_file + QStringLiteral(".bak"));
	QFile::remove(upd_store_file + QStringLiteral(".tmp"));
	QDir().rmdir(upd_store_dir);
	mfd_text_set_lookup(nullptr);
	text_lookup_destroy(obs_module_lookup);
	obs_module_lookup = nullptr;

	std::printf(
		"test-ui-dialog: PASS (all end-to-end flows, FX bank, filter_param, multi-controller profiles & 13 screenshots verified in %s)\n",
		screenshot_dir.toUtf8().constData());
	return 0;
}

#include "test-ui-dialog.moc"
