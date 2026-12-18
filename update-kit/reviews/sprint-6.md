I found no real bugs in the staged diff. I read the diff and the code around it but did not build it or run ctest.

**What I checked against Sprint 6**
- **Header (step 6):** `mix_send_due` and `state_event_from_tick` are added next to `mix_send_wait`, as specified.
- **Tick (steps 7 and 8, `mfd_engine_tick`):**
  - The mix collection and its arrays are gone, and the `mfd_vendor_send_mix_set` loop after the unlock is deleted. No OBS or obs-websocket call is left in the tick.
  - When the pacing timer reaches zero and a slot has `mix_pending`, the tick sets `mix_send_due` and `pending_ui_notify`. Both are set under the engine lock before the final `mfd_engine_unlock`.
  - The tick moves `pending_state_event` to `state_event_from_tick` just before that unlock. Because `mfd_engine_unlock` clears `pending_state_event` at depth 0 and emits it, this moved flag is what keeps the event from going out on the video thread.
  - `pending_ui_notify` is also set. Since `mfd_engine_unlock` consumes that flag, the UI is woken after the state flags are written.
- **Flush (step 9, `mfd_engine_flush_pending_ui_work`):**
  - In the last lock section, `state_event_from_tick` turns back into `pending_state_event`, so the unlock at the end of that section emits `state_changed` on the UI thread with no lock held.
  - The mix slots are collected under the lock. `mix_pending` is cleared and `mix_send_wait` is reset to 0.05 only if something was taken.
  - `mfd_vendor_send_mix_set` is called after the unlock. It takes the engine lock itself, so there is no re-entry and no lock held across the obs-websocket call.
  - `mfd_vendor_send_mix_set` re-checks the slot's enabled state, target type and config revision. A slot removed or reconfigured between the tick and the flush therefore sends nothing.
  - A stale `mix_send_due` with no pending slots is cleared harmlessly. A slot that becomes pending after the tick's scan waits for the next tick.
- **Threading and ownership:** the flush takes no lock inside another lock, the arrays are locals, and nothing leaks.
- **Wake-up path:** in production the UI notify callback is registered once at load, and its drain calls the flush. The flush has no early return before this section, so the new work always runs.
- **R-THR-1 and R-STD-1:** no new MIDI or OBS call sits under the engine lock. The new `check-thread-rules` checks match steps 4 and 5 of the card, in the same form as the existing ones.
- **Tests (steps 1 to 3):** the first Mix Master check asserts `mix_requests == 0` before the flush. The seven flush calls are in the places the card lists. The `NO_REPLY` tick has none, as specified. The `state_changed` check gets its own tick and flush.
- **Docs (steps 10 and 11):** `TESTING.md` and `docs/RELEASES.md` carry the specified wording.

**Not a bug, but behaviour to know about**
- The tick takes any `pending_state_event` that another thread set just before it. That event is then emitted on the UI thread up to a frame later. This is the intended one-frame delay.
- If the UI is never drained, for example after shutdown clears `ui_notify_fn`, a tick-originated `state_changed` stays parked. No `state_changed` listener exists at that point.

VERDICT: PASS — no correctness, threading, locking or ownership bugs found. The diff matches Sprint 6 and R-THR-1/R-STD-1.
