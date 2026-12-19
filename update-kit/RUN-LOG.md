# Run log: Midi Fadester fixes and update check
RUNNING 2026-12-18T22:53Z
Baseline Round 1: all pass
INFO Round 1 start commit bb9ade50914275c7fefcb796c169172cb5719296
RUNNING 2026-12-18T22:56Z
INFO Sprint 1 fail-first check-tbar-wiring failed as expected: mfd_tbar_driver_apply reads g_main_win off OBS's thread
RUNNING 2026-12-18T23:00Z
INFO Sprint 2 fail-first check-thread-rules failed as expected: vj_collect_leds_locked and g_midi_out_mutex missing
WARN Sprint 2: midi_detach_handles_locked also bumps vj_led_gen and resets vj_led_sent so an in-flight batch for an old device is dropped on reopen and pads re-light cleanly
RUNNING 2026-12-18T23:06Z
INFO Sprint 3 fail-first test-vendor-api failed as expected: cam->ensure_calls == 1
INFO Sprint 3 check-thread-rules negative check: the fade filter lock: 'pthread_mutex_lock(&g_opacity_filter_mutex)' is missing (or out of order)
RUNNING 2026-12-18T23:10Z
INFO Sprint 4 fail-first check-thread-rules failed as expected: audio tap live list rules missing
RUNNING 2026-12-18T23:14Z
INFO Sprint 5 fail-first red: test-vendor-api (mfd_blackout_release_due), check-thread-rules (Blackout wake and audio tap ready guard), test-shader-syntax-guard-sleep-outside
WARN Sprint 5: omitted trailing ';' from tap-ready foreach item in tests/CMakeLists.txt because string(REPLACE '|' ';') splits on ';' inside the item; removal still triggers the ready-guard rule
INFO Sprint 5 review note left as-is: eng->scene_graph_ops is only a headless-test override (always NULL in live OBS), so live_ui is always true whenever obs_initialized() is true
RUNNING 2026-12-18T23:20Z
INFO Sprint 6 fail-first red: test-vendor-api (ws_log.mix_requests == 0), check-thread-rules (mfd_engine_tick sends a mix request and mix_send_due missing)
RUNNING 2026-12-18T23:24Z
Round 1: 2026-12-18T23:26Z
INFO Round 1 summary: Sprints 1 to 6 committed on fix/fable-review (BUG-1 T-bar exit guard, OPT-9 unlocked LED sends under g_midi_out_mutex, OPT-3 UI-thread fade filter pre-create under g_opacity_filter_mutex, BUG-5 Visual Sidechain audio-tap live list, BUG-4 Blackout release wake + zero-sleep allow-list + SLOP-4 audio-tap ready guard + SLOP-5 shared mfd_clamp01, OPT-1/OPT-2 deferred tick state_changed and mix requests). Clean build and 168/168 ctest green on Windows; formatters, CRLF, and byte checks clean.
INFO Round 1 reviews: Claude Sonnet 5.5 passed all 6 staged diffs with zero real bugs (Sprint 5 noted scene_graph_ops in live_ui; verified test-only override, left as-is).
INFO Round 1 deviations: Sprint 1 added !g_tbar_after_exit guard to mfd_tbar_is_studio_mode_active; Sprint 2 also bumped vj_led_gen and reset vj_led_sent in midi_detach_handles_locked for stale-batch safety; Sprint 5 omitted trailing ';' in tap-ready foreach item in tests/CMakeLists.txt so string(REPLACE '|' ';') does not split the item.
INFO Round 1 blocked: none.
INFO PR #48 (fix/fable-review) merged into main at ed75206; Playlister 1.10.0 released and src/obs/updater.c is on obs-playlister main.
INFO Owner override: working directly on main (no branches/PRs).
RUNNING 2026-12-19T01:35Z
Baseline Round 2: all pass (168/168 ctest, 0 CRLF).
INFO Round 2 start commit ed752060687988731adb98f88c33155c6644e50b
RUNNING 2026-12-19T01:35Z
INFO Sprint 7: 171/171 ctest pass (121 non-vs), test-shader-syntax pass, review PASS (no real bugs).
RUNNING 2026-12-19T01:41Z
Sprint 8 fail-first: check-update-wiring failed before src/plugin-main.c wiring ("update wiring: src/plugin-main.c has no OBS_FRONTEND_EVENT_FINISHED_LOADING").
Sprint 8: PASS (fbefc7c; test-updater 10/10 + check-update-wiring + 173/173 ctest; 123 non-vs; Sonnet 5.5 PASS; fixed Windows os_sleep_ms(1) zero-sleep spin in test-updater hang loop).
Round 2: 2026-12-19T01:52:47Z — Sprints 7-8 complete (74c1df9, fbefc7c); clean build + 173/173 ctest (123 non-vs) + clang-format 17.0.3 + gersemi 0.21.0 + CRLF=0 + BAD_BYTES=0; Sonnet 5.5 PASS on Sprints 7 and 8; pushing directly to main per owner rule.
CI red 1: 50428066939 macOS AddressSanitizer stack-buffer-overflow in mfd_update_parse_reply via bstrdup_n(body, size) reading size+1 bytes on non-NUL buffer.
Round 2 CI green: run 50428778881 (Windows, macOS, macOS ASan 174/174 incl. libcurl test-fetch & test-updater, clang-format, gersemi).
INFO Round 3 start commit cb6d8bceb1c3f04c7dd13a64e78806caddbd9737
RUNNING 2026-12-19T02:05:06Z
Sprint 9: PASS (9ed3ef3; all 13 locales + Settings update row + Advanced switch + Dock update row; 173/173 ctest; de-DE & ru-RU screenshots inspected; Sonnet 5.5 PASS).
Sprint 10: PASS (5a88103; REQUIREMENTS.md R-ID-5/R-PLAT-4/R-THR-1/R-MIDI-2/R-I18N-3, README.md, docs/RELEASES.md updated; 173/173 ctest; 123 non-vs; Sonnet 5.5 PASS).
Sprint 11: PASS (8a665b6; buildspec.json/README.md/docs/RELEASES.md raised to 1.9.0 + update-kit/release-1.9.0/notes.md; check-manifest 10/10 at 1.9.0 + 173/173 ctest; Sonnet 5.5 PASS).
Round 3: 2026-12-19T02:19:53Z — Sprints 9-11 complete (9ed3ef3, 5a88103, 8a665b6); clean build at 1.9.0 + 173/173 ctest (123 non-vs, check-manifest 10/10 at 1.9.0, check-locale-keys & check-locale-files across 13 languages) + exact formatters + CRLF=0 + BAD_BYTES=0; Sonnet 5.5 PASS on Sprints 9, 10, 11; pushing directly to main per owner rule.
