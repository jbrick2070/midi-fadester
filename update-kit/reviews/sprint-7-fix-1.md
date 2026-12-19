No real bugs found in the staged diff.

The diff changes one thing, in `src/obs/mfd-update-check.c`, line 117. It replaces `bstrdup_n(body, size)` with `bmalloc(size + 1)`, `memcpy`, then `text[size] = '\0'`.

- **Fixes the macOS ASan failure.** `bstrdup_n` reads up to `size + 1` bytes, so it overran a non-NUL-terminated reply body. The new code copies exactly `size` bytes and terminates the string itself. This matches the "CI red 1" line in the unstaged `RUN-LOG.md`.
- **No size overflow.** `size` is already limited to `MFD_UPDATE_MAX_REPLY` and `size == 0` is rejected, so `size + 1` can't wrap.
- **No NUL truncation.** The earlier `memchr(body, '\0', size)` check rejects embedded NULs before the copy.
- **No leak or double free.** `text` is freed right after `obs_data_create_from_json`, and `data` is released on every path. `bmalloc` aborts on out-of-memory instead of returning NULL, so the `memcpy` can't dereference a null pointer.
- **No other `bstrdup_n` calls.** None are left in the tree.
- **Threading, locking and ownership:** this change doesn't affect them. The function is pure and holds no shared state.
- **R-STD-1:** the new lines are formatted consistently, with no banned word and no BOM concern. The diff adds only one hunk and no files.
- **R-ID-5, R-PLAT-4, R-TST-1:** no new dependencies, no MIDI code touched, and the code is still in `src/obs/`, not `src/core/`. I didn't find a staged ASan regression test, and R-TST-1 doesn't require one for a one-line fix.

Two things to check, neither a bug in the diff:

- The `RUN-LOG.md` "CI red 1" line is unstaged. Stage it before committing if you want the log entry in the same commit.
- R-STD-1 says to run `ctest` after every code change. I haven't run it, since this review is read-only.

VERDICT: PASS
