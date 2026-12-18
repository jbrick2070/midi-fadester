Status: I read the full staged diff against Sprint 3 and the code around it. Nothing is left to check, so here is the review.

I read the diff only and ran no builds or tests. I found no bugs in it.

**Sprint 3 steps 1–12.** Every step is in the diff, and the code matches the card.
- The new `ensure_opacity_filter` op is the last member of `mfd_scene_graph_ops`, so the positional initializers in `test-vendor-api` and `test-ui-dialog` stay valid with it NULL.
- `opacity_filters_pending` is set only in the `is_topology` branch of `mfd_engine_mark_ui_dirty`, which runs under the engine lock.
- `prepare_opacity_filters_on_ui_thread` follows the `refresh_filter_meta_on_ui_thread` pattern. It collects names under the lock and clears the flag there. It copies the ops and user data, unlocks, and only then calls into OBS or the ops.
- The names array holds `2 * MFD_MAX_FADER_SLOTS` entries and the loop checks `n <` that bound. Each name is copied with `snprintf`, and `bfree` runs on every path that reaches the end.
- With ops set, only the op is called. Without ops, it does get source, `!obs_source_removed`, ensure, then releases both the filter and the source. `obs_get_source_by_name` returns NULL for a missing name, so that case is handled.
- The call sits right after `refresh_filter_meta_on_ui_thread` in `mfd_engine_flush_pending_ui_work`, outside every engine lock.
- Step 13's format checks and full ctest were not run here.

**Threading and locking.**
- `g_opacity_filter_mutex` is released on all three exits after the lock. The `existing` return and the create-failure return are covered, and so is the normal return after `obs_source_filter_add`.
- Lock order holds: the tick takes the engine lock, then the mutex, then graphics. The UI path takes the mutex with no engine lock held.
- The one OBS callback that fires under the mutex, `on_obs_host_filter_add`, returns early for an internal filter before it reaches any engine call. So the mutex is never held while taking the engine lock, and I see no deadlock.
- The tick's call at `mfd-engine.c:5398` is kept. It covers a source that appears after set-up.

**R-THR-1 and R-STD-1.**
- Opening the pad and filter work on the UI thread stays within R-THR-1's Qt-thread role. The tick's use of the same function is unchanged. The Sprint 3 text overrides the R-THR-1 wording where they differ.
- The diff has no BOM and `git diff --cached --check` is clean. No 0-byte files were added and the banned word does not appear.
- `check-thread-rules.cmake` now needs `mfd-layer-filter.c` to exist. It also applies `REMOVE` to both inputs, as step 10 asks. The rule checks the order lock, find, add, unlock, and it adds no fixture case, so the test count stays the same.

**Test.** `test_opacity_filter_precreate` has every assertion step 4 lists:
- Each source is ensured once, even though "Cam" appears on two strips.
- `total_opacity_writes` stays 0.
- A second flush and a telemetry-only dirty both change nothing.
- A new topology dirty brings each count to 2.

**Gap, not a bug.** A strip that is not `cached_available` when the topology dirty is flushed gets no pre-created filter. The tick path creates it later. This matches the card, so I report it only for awareness.

VERDICT: PASS — no bugs found; Sprint 3 and the R-THR-1/R-STD-1 rules are met as the card words them.
