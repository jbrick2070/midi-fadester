The diff has no blocking bugs. It covers Sprint 5 and the three claimed rows, with one low-severity edge case in the Blackout wake. I only read the code. I did not build or run `ctest`, so the red-then-green runs the RUN-LOG describes are unconfirmed.

**Finding (low severity)**
- **`src/obs/mfd-blackout.c:152` (with `src/obs/mfd-engine.c:424`): a lost wake can leave the black source held.**
  - **Setup:** `mfd_blackout_tick` sets `release_asked = true` under the lock the first time a release is due. `mfd_blackout_ui` clears it only where it actually lets the source go (`:266`).
  - **Failure:** `mfd_engine_flush_pending_ui_work` calls `mfd_blackout_ui` only when `live_ui` is true, meaning `!eng->scene_graph_ops && obs_initialized()`. If the single wake's flush runs while a scene-graph operation is in progress, the UI skips the release but the flag stays true. The tick never asks again, so the source stays on its output channel at level 0.
  - **Recovery:** The next toggle or `mfd_blackout_reset` clears the flag. With the dock hidden there is no other recovery, since the 30 Hz dock wake is what normally causes later flushes.
  - **Impact:** It is invisible at level 0 and only holds a channel. Before this change a later flush would still have released it, so this is a small regression at the edge of the "lets go at once" goal. `mfd_blackout_ui` has no other early-exit path except the colour-source and channel failures, which clear `target`.

**Checked and correct**
- **Wake path:** The tick calls `mfd_blackout_tick` with no engine lock held. It locks the engine only afterwards, so `g_bo.lock` and the engine lock are never nested. `lock_depth == 0` at that unlock, so `wake_ui` fires. `on_drain` clears `g_ui_refresh_queued` before it flushes, so a wake that arrives mid-drain queues another drain instead of being lost.
- **`release_asked` resets:** It is reset in `toggle`, `reset` and the `mfd_blackout_ui` release block, and `mfd_blackout_release_due` matches the Sprint 5 text. The case where there is no free channel (target false, level 0, source still held) is covered because the check uses `source != NULL`, not the channel.
- **Audio tap:** `vs_audio_tap_init` zeroes the struct, so `analysis_ready` is false after a failed init. The flag is set before `tap_live_add`, and the guards sit in `configure`, `tap_tick` and `upload_if_stale`, which are the three entry points the spec names. Modulator-filter fails its create on a failed init, so it is unaffected.
- **Zero-sleep audit:**
  - **Allow-list:** It matches the sources exactly: `modulator-filter.c` has one `os_sleep_ms(` at line 1043, `listener.c` has one at 191, and `mfd-tbar-jobs.cpp` has two `wait_until(` at 164 and 173.
  - **Coverage:** `wait_for(` appears nowhere in `src`, and none of the three files uses `MFD_ENABLE_SELF_TEST`, so the blanking doesn't change the counts.
  - **Path match:** `path_has_suffix` requires a `/` boundary and the audit converts `\` to `/`, so a path like `xsrc/…` can't match.
  - **Memory:** `norm_path` and `buf` are freed on every return.
  - **New fixture test:** It is above the 32-byte minimum length, so the guard reaches the new check and prints the expected message.
- **`mfd_clamp01` dedup:** The eight bodies were identical. No `clamp01` calls are left outside `src/vs`, which the plan says to keep separate. The header is listed in `CMakeLists.txt`, is pure C and uses only `<math.h>`, so R-TST-1 still holds for `src/core`.
- **Tests and docs:** The test count goes from 115 to 118, matching the three new tests: `guard-sleep-outside`, `blackout-wake` and `tap-ready`. The `;` problem in the CMake `foreach` item is handled and logged in `update-kit/RUN-LOG.md`.
- **R-THR-1:** There is no new work on the WinMM callback thread, no new blocking under the engine lock, and the release still happens on the UI thread.
- **R-STD-1:** The diff shows no banned word and no profanity. I did not check BOMs or the format of the staged files.

VERDICT: PASS with one low-severity note. The `release_asked` flag can stay set if the single wake lands during `scene_graph_ops`, leaving an invisible black source held until the next toggle. This does not block the step.
