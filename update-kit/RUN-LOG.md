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
