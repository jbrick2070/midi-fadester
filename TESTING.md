# Midi Fadester — Tests and UI State Gallery

Midi Fadester verifies every engine invariant, T-bar state transition, pick-up rail rule, filter parameter modulation & shared-filter `bypass_at_zero` lease contract, concurrency contract, plain-English UI sentence, and rendered Qt6 dialog state across two complementary suites:

1. **Automated `ctest` Suite (headless, about 25 s: Midi Fadester's and Visual Sidechain's, which is part of Midi Fadester since 0.9.0)** — runs on every local build and every GitHub Actions `windows-2022` CI push without requiring OBS Studio or physical MIDI hardware.
2. **Live Portable OBS 33 + `loopMIDI` Hardware-Loopback Suite (`MFD_SELF_TEST=1`)** — boots real `obs64.exe` in Studio Mode, renders HLSL `mfd_layer_mixer.effect` composites and live `color_filter_v2` `filter_param` sweeps on the GPU, checks `GetSourceScreenshot` pixel samples, verifies live scene-item reorder stack-order inversion, live filter/host rename + remove/re-add + external OBS `"update"` Pick-up + `reset_fx`, drives 8 physical-timing `loopMIDI` cases through WinMM `midiInOpen`, and asserts `Number of memory leaks: 0` on clean exit. It is run by hand; the runs recorded here are from 2026-11-01 (0.6.0, see [Translations](#translations-060-2026-11-01)), and none is recorded for 1.5.1 or 1.7.0.

---

## 1. Automated `ctest` Suite

Run locally from a configured preset:

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64 --config RelWithDebInfo
ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure
```

| # | Target | Scope & Verified Invariants |
|---|---|---|
| 1 | `test-midi-queue` | Lock-free SPSC ring buffer (`os_atomic_load_long` / `os_atomic_store_long` acquire/release ordering), wrap-around, overflow drop accounting, and 2-thread producer/consumer sequential order + payload integrity stress. |
| 2 | `test-midi-parser` | Running-status MIDI byte parser, 7-bit CC (`0..127`), 14-bit Pitch Bend (`0..16383`), Note On/Off, SysEx skip, and real-time status interleaving. 14-bit CC pairing guards: a CC `32..63` bound as its own control never pairs, a first pair needs the LSB within `3 ms` of its MSB, Learn captures an LSB-numbered control as itself, and a new device or layout forgets the pairing. |
| 3 | `test-smoother` | First-order exponential smoother (`tau_ms`), instant snap at `tau_ms = 0`, frame-rate independence, and rail convergence. |
| 4 | `test-takeover` | Pick-up state machine (`UNINITIALIZED`, `PICKUP_WAITING`, `CAPTURED`), calibrated `[raw_min, raw_max]` auto-widening, directional pickup hints (`ABOVE` / `BELOW`), polarity reversal, and mode-switch reset to `Idle`. |
| 5 | `test-mixer-math` | Crossfade laws (`Dip-free`, `Full-center`, `Equal power`, `Linear`, `Cut`), `[-60 dB, 0 dB]` audio deflection taper, and top/bottom layer alpha inversion when OBS scene stack order flips. |
| 6 | `test-apc40-profile` | Declarative 6-controller profile registry (`apc40mk2` tier `verified`; `apcminimk2`, `midimix`, `nanokontrol2`, `launchcontrolxl` Beta, written from the manufacturers' MIDI specs; `generic` Custom), 18-slot factory MIDI CC maps (`0..9` faders + `10..17` `fx_1..fx_8` knobs), physical strip presence flags, and WinMM USB port name auto-detection. |
| 7 | `test-tbar-logic` | Pure-C T-bar state machine (`R-TBAR-SM`): `6%` start deadband (`x > 0.06` starts throw with `t` rescaled `[0.06, 1.0] -> [0.0, 1.0]`), linear tracking to `100%`, `3%` target rail completion (`x >= 0.97` normal / `x <= 0.03` reversed), `3%` origin rail abort (`Throwing -> Idle` with `pos = 0`, single `release`, zero polarity flip), and bidirectional park/unpark. |
| 8 | `test-filter-mod` | Pure-C filter parameter math (`src/core/filter-math.c`, `R-FADE-4`): `[from_val, to_val]` forward/inverted sub-range mapping, `OBS_PROPERTY_INT` nearest-int rounding, step quantization (`1e-12` midpoint tie handling), endpoint snap, quantized write gating (`mfd_filter_should_write_mapped`), `bypass_at_zero` deadzone (`u <= 0.005` off / `u >= 0.010` on), inverse normalized position for external OBS `"update"` sync, and `display_value` unit formatting (`px`, `%`, `dB`, `°`, raw float/int). |
| 9 | `test-ui-sentences` | Pure-C table-driven test of every plain-English UI sentence in `src/core/ui-sentences.c`: controller status bar (`Connected`, unplugged, WinMM busy/error, generic/none), strip & FX bank assignment/state/action precedence (`Not used`, `Studio Mode is off`, missing scene/layer/audio/filter/property recovery sentences, `Throwing N%` + `Finish now`, `At end.`, Pick-up pickup arrows/sentences, live `%` / `dB` / `display_value` readouts), 3-step `Set up` sheet copy & multi-scene warning, Zone 3 live status line, and `Advanced` tab Output cell text. |
| 10 | `test-vendor-api` | Full 18-slot engine & eleven `obs-websocket` vendor requests (`get_state`, `get_catalog`, `set_slot`, `set_fader_value`, `nudge_fader`, `auto_fade`, `reset_fx`, `load_profile`, `mix_reply`, `fill_from_scene`, `presence`), Fadester mix master requests (one coalesced `mix.set` per tick and no direct OBS volume writes; only the reply matching the pending request UUID is accepted, once; a decline never counts as a write), nested `OBS_PROPERTY_GROUP` recursion, universal single-writer `(source, filter, prop)` uniqueness across enabled & disabled slots, shared-filter `bypass_at_zero` lease aggregation + crash-recovery `pre_mfd_enabled` restoration, enabled/disabled lifecycle and live-value resync, filter-only Clean FX, external OBS `"update"` Pick-up sync (`origin: "obs"`), weak-ref signal lifecycle, the fade filter asked for on the UI thread when a Layer or Two-Source strip is set up (not on the tick), `state_changed` from the video tick and the mix requests are sent by the UI flush (checked by flushing after the tick), and 4-thread concurrent stress (`tick` + `snapshot` + `setup_session` + `shutdown`). |
| 11 | `test-ui-dialog` | Real Qt6 `qwindows` (`Qt::WA_DontShowOnScreen`) end-to-end dialog test instantiating `mfd_ui_create_settings_dialog`: drives First-Run notice, Studio Mode amber banner & one-click recovery, live MIDI CC throws/fades, Pick-up pickup arrows, red precondition recovery flows, `[Faders]` / `[FX & Knobs (8)]` bank pills + `[Clean / All FX Off]`, 3-step `Set up` modal sheet including `Filter or effect setting` & single-writer conflict guard, `[Show controller]` live SVG desk view across all 6 controller profiles, 18-row `Advanced` tab (`<= 1380 px`), the update line and its Download button in the settings window (outside the one-bar chain) and on the dock (all 13 languages at 380 and 560 px), the Advanced tab's switch, and non-blank `QDialog::grab()` PNG verification of all 13 states below. |
| 12 | `test-midi-send` | CLI argument validation and WinMM loopback message framing for `midi-send.exe`. |
| 13 | `test-shader-syntax` | HLSL `data/effects/mfd_layer_mixer.effect` uniform/pass validation, UTF-8 no-BOM guard over every source file under `src/` (found by pattern, so a new file is covered without being listed), and zero-timer / zero-sleep static audit of the same files (`QTimer`, `QBasicTimer`, `startTimer`, `SetTimer`, `sleep_for`, `Sleep(`, `150 ms`, and `os_sleep_ms(`, `wait_until(` and `wait_for(` outside an exact per-file allow-list (`src/vs/obs/modulator-filter.c` and `src/vs/tubester/listener.c` one `os_sleep_ms(` each, `src/obs/mfd-tbar-jobs.cpp` two `wait_until(`)); the live self-test block (`#ifdef MFD_ENABLE_SELF_TEST`) is the one exception. Four more tests prove the guard on fixtures: `test-shader-syntax-guard-inside` (a timer inside the self-test block passes), `test-shader-syntax-guard-timer-outside` (one outside it fails), `test-shader-syntax-guard-comment-trap` (the directive's words in a comment open no block) and `test-shader-syntax-guard-sleep-outside` (a wait outside the allow-list fails). |
| 14 | `check-locale-keys` | Verifies every `obs_module_text(...)` key in `src/` exists in `data/locale/en-US.ini` with non-empty text and no `"OBS"` prefix violation. |
| 15 | `check-locale-keys-fails-on-missing-key` | Negative mutation check proving `check-locale-keys` fails immediately when a locale key is missing. |

The table lists 15 of Midi Fadester's 123 tests (as counted on Windows; Visual Sidechain's are apart); the rest are `test-mfd-text`, `test-vj-pads`, `test-presence` (the `presence` request's checks and expiry), `test-call-gate` (no vendor callback runs after shutdown), `test-version`, `test-update-check`, `test-fetch` (the update check's version rules, its reply, its file and its https rule, and its request against a server inside the test on 127.0.0.1), `test-updater` (the update check against a stand-in fetch on libobs's task queue: on, off, the 24 h rule, the hour after no answer, the answer kept, a restart, the stop within 1 s), `check-update-wiring` (the update check is opened, asked after OBS loads and closed at exit and before the engine stops), `test-desk-hotkeys` (the Fadester Desk's OBS hotkeys), the T-bar's six (`test-tbar-client`: parameters, the fence and the answer codes; `test-tbar-work`: the work on OBS's thread and the throw record against a stand-in for OBS, and `test-tbar-work-small-list`, the same built with a list of 128 used names, filled through the work itself and started over; `test-tbar-midi`: the MIDI T-bar path's decisions on OBS's thread, played as whole throws; `test-tbar-jobs`: the door, its time limits, close, races and nested jobs; `test-tbar-slider`: recognising OBS's T-bar slider and the MIDI path's cache of it), `check-tbar-wiring` with its 41 fixture cases (the hooks in `obs/mfd-tbar.cpp` that feed the T-bar work and the MIDI path from OBS), `check-thread-rules` with its five fixture cases (which code may send MIDI, and under which lock, in `src/obs/mfd-engine.c`, the audio tap's live list in `src/vs/obs/audio-tap.c`, the Blackout release wake, and the audio tap's ready guard), `test-help-url` with `check-help-vectors` and its fixture case (the Help links and the suite's shared language list), the four `test-shader-syntax-guard-*` fixture tests of row 13, four more cases of `check-locale-keys` (a call wrapped over lines, changed English twice, a key built at run time), `check-locale-files` with its eleven fixture cases, `check-obs-labels` with its nine fixture cases (OBS's own words in all 13 languages), `check-installer-zh` (the installer's language files) and `check-manifest` with its nine fixture cases (the Plugin Manager manifest). **Visual Sidechain's 44 tests** (`tests/vs`, all named `vs-*`) came with it in 0.9.0, and several have gained cases since: audio analysis (FFT, onsets, spectrum, envelope, tempo), the modulator and its baseline protection, the fader bridge, the shader parser and the photosensitivity flash limit, the Tape Deck (core, HTTP, listener, link, deck) and its page (`vs-test-deck-page`, only where Node.js is installed), its vendor API, its own locale and product-naming checks and, on macOS only, one more, `vs-test-shader-gpu`, which compiles every built-in shader with OBS's GLSL and Metal translators. Their history is in [Visual Sidechain's TESTING.md](https://github.com/jbrick2070/visual-sidechain/blob/main/TESTING.md).

---

## 2. Dialog State Screenshot Gallery (1.7.0)

All 13 screenshots below are rendered deterministically by `test-ui-dialog` on the real Windows `qwindows` Qt6 platform plugin (`1380x660` main dialog, `Qt::WA_DontShowOnScreen`). The PNG files in `docs/screenshots/` were regenerated for 1.7.0 (2026-12-01); the commit shown on the Advanced tab is the build they were made from. The descriptions below were written for 1.5.0 and do not name everything 1.7.0 added (the **Help** button, OBS's words Preview and Program). To regenerate them into `docs/screenshots/`:

```powershell
ctest --preset windows-x64 -C RelWithDebInfo -R test-ui-dialog --output-on-failure
Copy-Item -Force .\build_x64\tests\ui_screenshots\*.png .\docs\screenshots\
```

### State 1 — First-Run Notice (`APC40 mkII` Detected on Fresh Config)

When an Akai APC40 mkII is connected on a new installation, Midi Fadester applies the usual layout by itself (Crossfader switches scenes via T-bar; Master becomes the volume of Desktop Audio when OBS has that source; Faders 1–8 fill themselves from the scene on air) and the dialog shows a notice, not a question: `Set up for you: …` with `[OK]` (no strip changes) and a small `[Start empty]`, which asks `Clear all 18 strips? …` before it clears them. An installation that already has settings is not changed. While the notice shows, the Studio Mode bar and the Stream Deck line wait: one bar at a time.

![State 1: First-Run Offer](docs/screenshots/01-first-run-offer.png)

### State 2 — Studio Mode Off (Amber Banner + In-Place `[Turn on Studio Mode]` Action)

When Crossfader is assigned to `Switch scenes (T-bar)` while OBS Studio Mode is off, both the top amber banner and the Crossfader strip surface `"Studio Mode is off."` with a one-click `[Turn on Studio Mode]` button.

![State 2: Studio Mode Off](docs/screenshots/02-studio-mode-off.png)

### State 3 — Live T-Bar Throw in Progress (`Throwing 63%` + `[Finish now]`) & Active Strips

Moving physical Crossfader past the `6%` bottom-rail deadband transitions into `Throwing 63%` with an inline `[Finish now]` escape button, while Fader 1 mixes `Color` and `Color 2` in `Red`, Strip 2 fades `Cam` opacity in `Blue` (`75% visible`), Strip 3 fades `Mic/Aux` (`-6.0 dB`), and Master sits at `0.0 dB`. Zone 3 tracks `"Studio Mode on • Preview: Blue -> Program: Red • Last move: Crossfader"`.

![State 3: Live Throw and Active Strips](docs/screenshots/03-strips-throwing-and-active.png)

### State 4 — Pick-up Arrow, Red Precondition Sentences & Controller Busy

Each strip reports the highest-priority actionable sentence without abbreviations:
- **Crossfader:** Completed throw parked at target rail (`"At end."`, emerald bar).
- **Fader 1:** Pick-up waiting for physical fader (`48%`) to move down to OBS's target (`12%`) — amber bar, hollow target marker, downward arrow glyph, and `"Move the fader down to 12% to start."`.
- **Strip 4:** Missing layer in scene (`"Color 2 is no longer in scene Red."`).
- **Strip 5:** Deleted scene (`"Scene OldScene was deleted."`).
- **Strip 6:** Deleted audio source (`"Guest Mic was deleted. Click Set up to choose another."`).
- **Strip 7:** Video-only source assigned to Volume (`"Title Card has no audio."`).
- **Zone 1 (Controller Bar):** Red dot + `"Another program has the APC40 mkII open. Close it, then press Reconnect."` + `[Reconnect]`.

A strip in red keeps its `[Set up]` button, which is where it is put right.

![State 4: Pickup Pending and Precondition Errors](docs/screenshots/04-pickup-pending-and-errors.png)

### State 5 — 3-Step `Set up` Sheet: Step 1 of 3 (`What should this strip do?`)

Clicking `[Set up]` opens a non-destructive transactional sheet over `Strips`. Step 1 presents the six plain-English role cards (`Switch scenes`, `Mix two layers`, `Show or hide a layer`, `Volume`, `Filter or effect setting`, `Whole mix`) plus `Not used` on any strip, so controllers without a physical horizontal crossfader can assign any vertical fader to `Switch scenes`. Clicking `Cancel` or `Esc` at any step rolls back without touching live bindings.

![State 5: Set up Step 1 Role Cards](docs/screenshots/05-setup-step1-cards.png)

### State 6 — 3-Step `Set up` Sheet: Step 2 of 3 (`Which?` + Shared-Source Warning)

Step 2 filters pickers to valid OBS scenes/sources for the chosen role, explains `"You will see this when scene Red is on air."`, and warns in amber whenever a chosen layer also appears in another scene (`"Color 2 is also in scene Blue; it will fade there too."`) because Midi Fadester attaches its GPU opacity filter at the source level.

![State 6: Set up Step 2 Pickers and Multi-Scene Warning](docs/screenshots/06-setup-step2-pickers.png)

### State 7 — 3-Step `Set up` Sheet: Step 3 of 3 (`Move the control` Hardware Test)

Step 3 asks the operator to move the physical control (`"Move the fader to try it. Nothing changes in OBS until you click Done."`; straight after a Learn it names the control first, which is the state the test renders: `"Got it: Channel 2, CC 7. Move it to try it. Nothing changes in OBS until you click Done."`) and shows the live `Hardware test` bar and the plain-English confirmation (`"1 mixes Color and Color 2 in scene Red"`) before `[Done]`. The strip leaves OBS alone until `[Done]`. `[Which hardware control? ▾]` shows the strip's MIDI control with a `[Learn]` button, and warns when that control is already assigned to another strip.

![State 7: Set up Step 3, Move the Control](docs/screenshots/07-setup-step3-try-it.png)

### State 8 — `[Show controller]` Live APC40 mkII SVG Desk Map

Clicking `[Show controller]` opens a vector (`Qt6::Svg`) hardware map of the Akai APC40 mkII desk showing labeled orientation zones above the faders (`"Pads: see the Fadester Desk dock."` and `"Scene pads"`), all 8 track faders (`Ch 1–8 CC 7`), Master fader (`Ch 1 CC 14`), horizontal Crossfader (`Ch 1 CC 15`), live `%` positions, short assignment labels, and color-coded state accents (`Active / Ready`, `At end (parked)`, `Needs pick-up or Studio Mode`, `Needs attention`) updating event-driven on every MIDI/OBS change.

![State 8: Live APC40 mkII SVG Desk View](docs/screenshots/08-show-controller-svg.png)

### State 9 — `Advanced` Tab (Multi-Controller Profile Picker, 18-Row Strip Map)

Switching to `Advanced` provides the multi-controller `Layout:` picker (Verified & Beta controller layouts), `Reset all strips to the <layout> layout` (`Clear all strips` on the Generic layout), the line saying that changes on the page apply at once and are saved, the 18-row map of the strips (`On`, `Strip`, `MIDI Control` + `Learn` / clear, `Reverse`, `What it does` as the strip's own sentence, the `Output` readout bar, and `Edit...`, which opens Set up on that strip), `Smoothing:`, `T-bar works in both directions`, `Use the APC40 pads`, `Source fade time:`, `Show video speed controls on the dock (needs Fadester Companion and VJster)`, `Fill empty faders from the scene on air`, `Import...` / `Export...` and `Back to Strips`. `On` and `Reverse` are the only switches in the table; a strip's job, source, range and feel change in Set up only. `Advanced` and `Strips` share the exact same `mfd_engine` snapshot.

![State 9: Advanced Tab](docs/screenshots/09-advanced-tab.png)

### State 10 — `[Show controller]` Beta Controller Hardware Map (`Akai MIDImix`, from the Manufacturer's MIDI Spec)

Selecting one of the four **Beta** profiles (`Akai APC mini mk2`, `Akai MIDImix`, `Korg nanoKONTROL2`, `Novation Launch Control XL`) filters `Strips` to the controller's physical fader count (`9` or `8`), displays an amber `BETA` badge, renders the matching upper desk silhouette (`3×8` channel EQ/aux knobs + `Send All` on `MIDImix`, clip pads on `APC mini mk2`, left-hand Transport & Markers + `1×8` pan knobs on `nanoKONTROL2`), shows each strip's exact factory MIDI CC binding (`Ch 1 CC 19..62`), and explains how to assign any vertical fader to `Switch scenes (T-bar)` or re-learn custom CCs.

![State 10: Beta Akai MIDImix SVG Desk View](docs/screenshots/10-beta-midimix-svg.png)

### State 11 — `FX & Knobs (8)` Bank (`fx_1..fx_8` Dedicated Filter Strips & `[Clean / All FX Off]`)

Switching the segmented bank bar on `Strips` to **`FX & Knobs (8)`** displays the 8 dedicated FX/knob cards (`FX 1..FX 8`, pre-mapped to `Ch 1 CC 16–23` on APC40 mkII and nanoKONTROL2, Row-3 knobs on MIDImix and Launch Control XL, and always active for Stream Deck + / `obs-websocket` even on knobless controllers), cyan-to-amber filter intensity bars, formatted `display_value` readouts (`20.2 px`, `25%`), and the one-click **`[Clean / All FX Off]`** reset button (for Midi Fadester's own FX slots; Visual Sidechain's Panic is separate).

![State 11: FX & Knobs Bank](docs/screenshots/11-fx-bank-strips.png)

### State 12 — 3-Step `Set up` Sheet: `Filter or effect setting` (`Step 2 of 3` Range & Bypass Pickers)

Choosing **`Filter or effect setting`** on any fader or FX strip opens Step 2's source/scene, filter, and numeric setting pickers (including nested `OBS_PROPERTY_GROUP` settings such as Visual Sidechain reactivity), editable `At 0% (Clean):` / `At 100% (Max):` sub-ranges with `[Use current]` capture buttons, `[x] Turn filter off at 0% (saves GPU)` shared-lease bypass, and immediate single-writer conflict refusal if another slot already drives the same `(source, filter, setting)`.

![State 12: Set up Filter or Effect Setting](docs/screenshots/12-setup-filter-step2.png)

### State 13: Fadester Desk dock

The dock with an APC40 mkII connected: the title carries the version (`APC40 mkII connected · Midi Fadester 1.7.0`) beside the **?** and gear buttons; `PROGRAM Red` and `PREVIEW Blue` are the largest text; under them the scene buttons (`Red`, `Blue`, `Green`), then the `Fade, beats` row with the yellow cut pad and the seven greens from 32 beats down to ½; the pad rows `Show / hide`, `Fade out`, `Flash`, `Blend` and `Reset` over the eight fader bars (fader 1 amber: it waits to pick up); and `Reset all`, `Shift`, the green `Fade` and `Blackout` at the bottom.

![State 13: Fadester Desk dock](docs/screenshots/13-desk-dock.png)

---

## 3. Live Portable OBS 33 + `loopMIDI` Self-Test (`MFD_SELF_TEST=1`)

Run the live hardware-loopback and GPU pixel suite via `scripts/run-live-selftest.ps1`, which targets the machine's one test OBS, `C:\Users\jeffr\OBS-Studio-33-Portable`. That folder holds only settings: its `bin`, `core` and `data` are directory links to the installed OBS 33, and its `plugins\midi-fadester` is a link into the one plugin folder, `C:\ProgramData\obs-studio\plugins`, which the operator's OBS loads too. So the run copies what is in that plugin folder aside first, deploys the build under test with all of its `data` (shaders and the Tape Deck page too), and puts the folder back exactly as it was when it ends, pass or fail: the operator's OBS is left as it was found. The harness is only in a build configured with `-DMIDI_FADESTER_SELF_TEST=ON` (off by default, so no ordinary build or installer carries it); the script stops with the two commands to run if `build_x64` was configured without it:

```powershell
cmake --preset windows-x64 -DMIDI_FADESTER_SELF_TEST=ON
cmake --build --preset windows-x64 --config RelWithDebInfo
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\run-live-selftest.ps1
```

Afterwards configure with `-DMIDI_FADESTER_SELF_TEST=OFF` again, so that the next ordinary build and installer carry
no harness.

Remove one of the folder's links with `rmdir <link>`; never delete the folder with a recursive delete, which can follow a link and empty the installed OBS or the plugin folder.

### Test OBS Isolation & State-Hygiene Guarantees
1. **One OBS + Process Check:** `scripts/run-live-selftest.ps1` defaults to `C:\Users\jeffr\OBS-Studio-33-Portable`, refuses while any `obs64.exe` runs (a running OBS holds the plugin DLL the run replaces, and the run never closes one), and aborts if a sibling test runner (`obs-playlister`, `visual-sidechain`, `ctest`, `pytest`) is using the folder.
2. **Studio Mode Turned Off & `user.ini` Restored:** `run_live_selftest_worker()` in `src/obs/mfd-tbar.cpp` explicitly turns Studio Mode off (`obs_frontend_set_preview_program_mode(false)`) before teardown (`studio_off=1`), and `scripts/run-live-selftest.ps1` backs up and restores `config\obs-studio\user.ini` byte-for-byte after `obs64.exe` exits.
3. **Scene Collection (`basic\scenes\Untitled.json`) Protected & Restored:** `on_save_callback` in `src/obs/mfd-engine.c` skips writing `"midi_fadester_scene_collection"` when `MFD_SELF_TEST=1`, `run_live_selftest_worker()` detaches its opacity filters and removes all self-test scenes/sources, and `scripts/run-live-selftest.ps1` backs up and restores `basic\scenes\Untitled.json`, `Untitled.json.bak`, and `plugin_config\midi-fadester\global.json` byte-for-byte.

### Live Verification Matrix
When `obs64.exe` launches with `MFD_SELF_TEST=1` and a `loopMIDI Port` loopback device active, `src/obs/mfd-tbar.cpp` runs the full hardware-timed integration suite inside the real, installed OBS Studio 33:

- **GPU Pixel & Stack-Order Checks (`SCREENSHOT CHECK` & `SCENE SIGNALS`):**
  - Verifies HLSL `mfd_layer_mixer.effect` compositing via `obs-websocket` `GetSourceScreenshot` at `0%`, `50%`, and `100%` crossfade, plus T-bar mid-throw (`CC 119` -> `~93%` mix, asserting OBS does **not** snap early at `90%`).
  - Reorders scene items live and asserts automatic top/bottom alpha inversion without manual reconfiguration, plus missing-layer / missing-audio precondition gating.
- **WinMM `loopMIDI` Hardware-Loopback Cases (`LOOPMIDI CASE 1..8`):**
  - **Cases 1–2:** Full throw `0 -> 127` and reverse throw `127 -> 0` (bidirectional polarity flip, 1:1 scene swap).
  - **Case 3:** Slow sweep `100 -> 127` (`1 CC` per `300 ms` with a `2 s` natural hand pause at `CC 116`) — zero early release during pause, single release only upon entering the `3%` target rail (`CC >= 124`).
  - **Case 4:** Aborted throw `0 -> 60 -> 0` — returns to `3%` origin rail, writes `pos = 0`, calls `release` once so OBS cancels cleanly and re-enables Transition buttons, Program scene unchanged, zero polarity flip.
  - **Case 5:** Pause then complete `0 -> 60 -> pause -> 127` — single completion at target rail.
  - **Case 6:** Bottom-rail jitter `CC 3, 4, 3, 4, 3, 4` x5 inside the `6%` start deadband — **zero** transitions started.
  - **Case 7:** Micro-throw & cancel `CC 0 -> 8 -> 3` — crosses `6%` start band (`1` start) and retreats into `3%` origin rail (`1` cancel, Program unchanged).
  - **Case 8:** Mode-switch pick-up reset to `Idle` and clean teardown (`Number of memory leaks: 0`).
- **Live Filter Parameter & Shared Lease Suite (`FX FILTER LIVE CHECK`):**
  - Calls `get_catalog` against a live OBS `color_filter_v2`, binds `fx_1` (`filter_param`, `brightness` `[0.0 .. -1.0]`, `bypass_at_zero = true`), verifies GPU pixel darkening via `GetSourceScreenshot`, verifies external `obs_source_update` emits `fader_changed` with `origin == "obs"` + `display_value` and engages Pick-up, exercises live `"enable"` / `"update_properties"` / filter & host rename / filter remove + re-add signals, runs `reset_fx({ ms: 0 })` verifying pixel restoration and `obs_source_enabled == false`, and unbinds `fx_1` verifying `pre_mfd_enabled` lease restoration (`obs_source_enabled == true`).
- **In-Process Bridge (`bridge_pass`):** sets `fader_2` to `0.65` through the `midi_fadester_set_fader_value` proc, reads it back through `midi_fadester_get_slot_value`, and requires the `midi_fadester_fader_changed` signal to report `fader_2` at `0.65`.

`scripts/run-live-selftest.ps1` fails the run unless the `SELF-TEST RESULT` line shows `screenshot_all_pass`, `loopmidi_pass`, `studio_off`, `fx_filter_pass`, `bridge_pass`, `build_ok`, `tbar_mid_ok`, `tbar_end_ok` and `tbar_completed` all at `1`, and OBS reports zero memory leaks.

## Translations (0.6.0, 2026-11-01)

`ctest` checks every language file against `en-US.ini` (`check-locale-files`: same keys and `%1`..`%9`, no printf conversion, Qt mnemonics, UTF-8 without BOM, all twelve translations present, which with English makes 13 languages, with negative tests) and holds each `mfd_text` / `mfdText` English literal equal to `en-US.ini` (`check-locale-keys`). `test-ui-dialog` renders every strip-mode card in every language file and fails if any label is cut off (Segoe UI 10 px bold, the map's own `QFontMetrics` elide; boxes: Preview and Program 54 px, Left 48, Right 72, Layer 128, Filter 100). The widest of the others: Left 44 (es), Right 38 (es), Layer 76 (pt-BR), Filter 58 (ru). Preview / Program measured 2026-11-01: de 43/50, en 37/41, es "Previa" 29 (was "Vista previa" 55) / 46, fr 33 / "Prog." 25 (was "Programme" 55), ja 38/39, ko 40/40, nl 48/28, pt-BR "Prévia" 29 (was "Pré-visualização" 76; OBS 33's own pt-BR `Basic.AudioMixer.Category.Preview`) / 46, ru "Просмотр" 49 (was "Предпросмотр" 73; "Предпросм." 59 is still cut off) / 47, tr 44/41, zh-CN 20/20, zh-TW 20/20. In OBS, run `scripts/run-live-selftest.ps1` with the test copy's `config\obs-studio\user.ini` set to `[General] Language=de-DE` (or `ja-JP`, `ru-RU`, `nl-NL`) and put the file back afterwards; the script installs every language file and keeps the updater off.

| Check | Expected | Result |
|---|---|---|
| T.1 | Live self-test with OBS in German: the German file loads, every case passes, zero leaks, clean exit | Pass (2026-11-01, OBS 33.0.1) |
| T.2 | The same in Japanese | Pass (2026-11-01, OBS 33.0.1) |
| T.3 | The same in Russian | Pass (2026-11-01, OBS 33.0.1) |
| T.4 | By eye, OBS in German, Japanese, Russian and Dutch: the settings dialog, the setup sheet, the controller drawing and the strip labels; nothing cut off that is whole in English | Pending (English already cuts the nanoKONTROL2 STOP/PLAY and some strip labels) |
| T.5 | Live self-test with OBS in Dutch (nl-NL, added 2026-11-01): the Dutch file loads, every case passes, zero leaks, clean exit; the controller map's Dutch texts fit | Pass (2026-11-01, OBS 33.0.1, rerun after the QA changes to `nl-NL.ini`, started with `--portable --disable-updater --multi --disable-shutdown-check`; the log names no Midi Fadester text failure in nl-NL, `SELF-TEST RESULT` all 1, memory leaks 0; user.ini restored, hash checked. The map's fixed-width texts measured with the same Qt 6 `QFontMetrics` call the map uses: the beta-profile card (title, no-crossfader line, Learn line) and the four legend entries fit, the legend keeps the English positions; `Map.ModeProgram` "Programma" was 55 px in a 54 px box, so it is "Progr.". A by-eye look is part of T.4) |
| T.6 | By eye, OBS in Italian (it-IT, added 2026-11-20): the Fadester Desk dock on Windows and on a Mac, the settings dialog and the setup sheet; nothing cut off that is whole in English | Pending |

## Hand tests on real hardware

From the suite's hand-test records. Only checks recorded with a date are listed.

| Date | Build | What was checked | Result |
|---|---|---|---|
| 2026-11-16 | Midi Fadester 0.7.1 and Visual Sidechain 0.7.1 from CI, Apple Silicon Mac, OBS 33.0.1 | Loads (vendors registered, Studio Mode T-bar found), `get_state` answers over obs-websocket, quits with 0 memory leaks; all 11 built-in shaders compile, and on a still test image in silence the same 7 change the picture as on Windows | Pass; the shaders were not watched with music |
| 2026-11-27 and 2026-11-28 | Midi Fadester 1.5.1, Windows, OBS 33.0.1, Akai APC40 mkII (owner at the controls) | The crossfader drives OBS's T-bar (full throws, a parked throw, backing out) and swaps Program and Preview; the channel faders fade the layers of the scene on air; the dock shows `APC40 mkII connected · Midi Fadester 1.5.1` | Pass; the Master fader and the Device knobs were not part of it |

## T-bar requests for Fadester's apps: live checks still to run

`test-tbar-work` runs the T-bar requests' work against a stand-in for OBS, and `check-tbar-wiring` only shows that the hooks are written. No `ctest` test shows that OBS delivers its events, slider signals and MIDI writes through them at run time: that is left to the live checks of the T-bar design (v7, section 17.5), not yet run: **L3** (the throw record ends on a mouse drag, a mouse release mid-way, a MIDI throw, Studio Mode off and on, a collection switch: the slider's `valueChanged` and `sliderReleased` connections and the frontend events in `obs/mfd-tbar.cpp`), **L4** (a Fade started right after a first move, a timed Fade's audio tail, a finished throw's tail: the `transition_start` / `transition_stop` watch and the late "transition stopped" rule), **L6** (a listener inside OBS's T-bar event that turns Studio Mode off, moves or releases the slider: the re-checks after each call into OBS) and **L10** (OBS 34: the strict slider rule of `obs/mfd-tbar-slider.cpp` still recognises the T-bar, on OBS 33 as well as 34). **L11** (added in the final review of 1.7.0): a script or plugin that starts a manual transition from another thread in a tight loop while an app sends first moves where OBS does not start, and while a scene with its own transition is in Preview. Each answer is `ok`, `tbar_no_start` or `tbar_unconfirmed`; after `tbar_unconfirmed` without a cancel, OBS's T-bar is dragged and let go near the bottom to put it back. This covers the moments between Midi Fadester's last check and OBS's cancel, and before the corrective position on a swapped transition, that no `ctest` test can close (docs/SCRIPTING.md, "What Midi Fadester cannot rule out").
