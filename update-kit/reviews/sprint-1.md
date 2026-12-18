I found no bugs in the staged diff. I read it against REQUIREMENTS.md, update-kit/SPRINTS.md Sprint 1 and DESIGN.md, and the surrounding code in `src/obs/mfd-tbar.cpp`. I did not build the project or run `ctest`.

**R-THR-1 and threading**
- The tick-thread path in `mfd_tbar_driver_apply` no longer reads `g_main_win`, a `QPointer` that OBS destroys while closing. It uses `QCoreApplication::instance()` and `app->thread()` instead, and the queued lambda targets `app`, which outlives the main window.
- The queued lambda checks `g_tbar_receiver` and `g_tbar_after_exit` again when it runs on the UI thread. The `g_tbar_receiver` read is UI-thread only, so it needs no lock.
- `g_tbar_after_exit` is set with release ordering in the `EXIT` branch, before `g_tbar_desk.close()`, and read with acquire everywhere. `mfd_tbar_init` resets it, so a reload is safe.
- `request_slider_reresolve` and `post_refusal_hand_off` check the flag before posting and again inside the posted lambda, so no work is left queued after exit.
- The remaining `invokeMethod(main_win, …)` calls are in functions that run only on the UI thread. They read `g_main_win` there, which is within the contract in the file's own comment (line 105), and a queued call to a destroyed object is dropped.
- With a null `g_main_win`, `driver_apply` now proceeds where it used to return early. `execute_tbar_on_ui_thread` and its helpers all null-check `g_main_win`, so this is safe.

**Tests (R-STD-1)**
- The wiring check requires `after_exit`'s store and the `app`/guard/`QueuedConnection` order in `driver_apply`, `on_tbar_frontend_event`, `post_refusal_hand_off` and `request_slider_reresolve`. It also fails if `g_main_win` appears in `driver_apply` or `mfd_tbar_is_studio_mode_active`.
- The new SWAP mutation test replaces the `app->thread()` text in both functions. Either replacement trips a fault whose message contains the expected text, so the test passes for the right reason.
- The `after-exit` fixture case and the `SWAP_FROM`/`SWAP_TO` options in `tests/check-tbar-wiring.cmake` fit the existing pattern. Test counts in TESTING.md add up: 39 → 41 wiring cases, and 102 → 111 tests assuming the earlier `check-manifest` additions.
- RUN-LOG.md and RELEASES.md ("Unreleased") are consistent with the change. The diff touches no version number and uses no banned word.

**Minor, not a bug:** `mfd_tbar_is_studio_mode_active` now calls `obs_frontend_preview_program_mode_active()` on the UI thread even when `g_main_win` is unset or cleared. That is safe in practice, because the exit flag stops it after OBS's `EXIT` event and the init reset covers reloads.

VERDICT: PASS — no real bugs found; threading, ownership, and R-THR-1/R-STD-1 requirements hold.
