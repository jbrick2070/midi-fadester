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
