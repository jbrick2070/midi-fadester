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
