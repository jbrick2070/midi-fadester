/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

class QWidget;
struct mfd_engine;

/* The Fadester Desk dock (0.8.0): the APC40 mkII on screen — scene buttons, the pad grid in the desk's own colours,
 * Clip Stop, the faders — and Visual Sidechain's tempo, beat, lock and panic. Its buttons act like the desk's. Qt (UI)
 * thread only. */

/* Registers the dock with OBS (module load, before OBS restores the dock layout). */
void mfd_desk_dock_init(void);

/* Repaints the dock when it is on screen: the UI dispatcher calls it after the engine asks (no timers: the engine's
 * frame tick asks about 30 times a second while the dock is visible). */
void mfd_desk_dock_refresh(void);

/* Shows the dock (the settings dialog's button, and once by itself the first time an APC40 mkII is seen): false when it
 * is not registered (no OBS frontend). UI thread. */
bool mfd_desk_dock_show(void);

/* What the dock's gear button opens: the settings dialog registers its opener here (nullptr takes it away). */
void mfd_desk_dock_set_settings_opener(void (*open_settings)(void));

/* The help home, shared by the dock's guide ("More help on the web") and the settings window's Help: the language OBS
 * runs in (NULL without OBS's core, read as English), and opening a page in the browser: when none opens, a box over
 * parent says "No web browser opened. The help is at <url>" (parent may be deleted while it is open). UI thread. */
const char *mfd_help_locale_qt(void);
void mfd_help_open_page_qt(QWidget *parent, const char *url);

#ifdef MFD_ENGINE_TEST_HOOKS /* defined for the test programs only (tests/CMakeLists.txt): never in the plugin */
/* Tests: where the guide's web link (and the settings window's Help) reads OBS's locale and how it opens the help page.
 * locale: NULL for OBS's own (obs_get_locale while OBS's core runs); open_url: NULL for QDesktopServices::openUrl, else
 * it is given the URL and returns whether a browser opened it (false: the "no browser" box gives the address). */
void mfd_desk_dock_set_help_hooks_for_test(const char *(*locale)(void), bool (*open_url)(const char *url));
/* Tests: what the dock does on an OBS frontend event (OBS_FRONTEND_EVENT_EXIT: the dock and the filters' Help opener
 * go away), without a running frontend. */
void mfd_desk_dock_frontend_event_for_test(int event); /* an enum obs_frontend_event */
#endif

/* Takes the dock out again (idempotent; OBS_FRONTEND_EVENT_EXIT does it first when OBS quits). */
void mfd_desk_dock_shutdown(void);

/* A dock widget on this engine, not registered with OBS (the UI test renders it). */
QWidget *mfd_desk_dock_create(struct mfd_engine *eng, QWidget *parent = nullptr);
