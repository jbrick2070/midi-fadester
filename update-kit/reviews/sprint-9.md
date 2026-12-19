I found no real bugs in the staged diff. I read it and the Sprint 9 card; I didn't build it or run `ctest`.

**What I checked**
- **R-ID-5:** The diff adds no network code of its own. The dock and the settings window only call `mfd_updater_moment`, `mfd_updater_enabled`, `mfd_updater_set_enabled` and `mfd_updater_newer`. The Download buttons open `MFD_UPDATE_PAGE_URL` in the browser. The test's fetch stand-in only counts calls and always returns a network error, and the test requires the count to be 0 at the end.
- **R-I18N-1:** All three user-visible strings (`Update.CheckDaily`, `Update.Available`, `Update.Download`) go through `mfdText`, with English defaults identical to `en-US.ini`. All 13 locale files get the three keys after `Dialog.DeskVideo`, and their texts match the card character for character.
- **R-I18N-2:** The product name comes from `MFD_UPDATE_PRODUCT` and is passed as `%1` to `mfdFill`. No English text is stored or compared. The only comparison is `update_text_->text() != txt`, which is a redraw guard.
- **R-STD-1:**
  - No BOM was found in the staged files.
  - `git diff --cached --check` reports nothing.
  - The banned word is not in the added lines.
  - The test still carries the new `Update.*` coverage, and the `TESTING.md` row 11 text matches the card.
  - The test sets up and removes its store folder, including the `.bak` and `.tmp` files.
- **Threading and locking:**
  - Every new call runs on the Qt UI thread, outside the engine lock. Before this diff, `refresh_from_engine` and the dock's `refresh()` already ran there without the engine lock held.
  - Only the updater's own state lock is taken in `mfd_updater_newer`. Per the card, the on_change callback runs outside both updater locks, so no new lock-order cycle arises.
  - `mfd_updater_moment` is documented as non-blocking.
- **Ownership:** The new widgets are all Qt children, and the `char v[MFD_VERSION_TEXT_SIZE]` buffers are sized as `mfd_updater_newer` requires.
- **Switch handling:**
  - The checkbox is synced in `refresh_advanced_tab` and in the `vj_check_` block, both with signals blocked.
  - The toggle handler is guarded by `rebuilding_adv_table_` and saves on the calling thread.
- **Card steps 1 to 16:** I found no omissions.

**Not bugs**
- The dock's `refresh()` returns early at the "not the APC40 layout" check, before the update block. The dock isn't drawn in that case, and the card puts the block after the presence update. The settings window still shows the line.
- The test stand-in functions sit outside the anonymous namespace. That is harmless.

VERDICT: PASS — no correctness, requirement-coverage, threading or ownership bugs found, and the R-ID-5, R-I18N-1, R-I18N-2 and R-STD-1 checks I could do by reading are met.
