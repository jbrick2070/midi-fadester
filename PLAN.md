# Midi Fadester — Implementation Plan

> **Historical plan** (2026-10-27, Phase 1 onward). Since then Midi Fadester also runs on macOS (CoreMIDI), a fresh configure downloads its own dependencies (see [docs/BUILDING.md](docs/BUILDING.md)), the fade filter is named `Midi Fadester fade (leave on)`, and filter modulation lives in `src/core/filter-math.c` and `src/obs/mfd-engine.c` (there is no `mfd-filter-mod.c`). Where this plan and the code differ, the code, [README.md](README.md), [REQUIREMENTS.md](REQUIREMENTS.md) and [TESTING.md](TESTING.md) describe Midi Fadester today.

Status: 2026-10-27. Approved by the operator on 2026-10-27 (decisions: [REQUIREMENTS.md](REQUIREMENTS.md) Section 9).
Phase 1 is scoped to deliver a complete, usable APC40 mkII fader controller in OBS 33 (MIDI In, channel-aware learn, 30 ms smoothing, soft takeover, T-bar with both OBS 33 fixes + loud widget-missing error, single-layer fade, and two-source dip-free layer crossfade); buses, blend/key/wipe modes, the dock, and controller LEDs follow in Phases 2–5.

---

## 1. Local Machine & Toolchain Audit (Verified 2026-10-27)

| Component | Verified Path / Version | Notes |
|---|---|---|
| **Workspace** | `C:\midi-fadester` (`origin`: `https://github.com/jbrick2070/midi-fadester`) | Confirmed root workspace path (`D-7`). Branch `main`, `LICENSE` is `GPL-2.0` (`df0ea1c`). |
| **OBS Studio 33 Source & SDK** | `C:\Users\jeffr\Documents\obs-playlister\.deps\obs-studio-33.0.0` | Shared read-only OBS 33.0.0 source & headers (`libobs`, `obs-frontend-api`). |
| **OBS Prebuilt Deps & Qt6** | `C:\Users\jeffr\Documents\obs-playlister\.deps\obs-deps-2026-10-23-x64`<br>`C:\Users\jeffr\Documents\obs-playlister\.deps\obs-deps-qt6-2026-10-23-x64` | Shared read-only dependencies (zero modifications to `obs-playlister`). |
| **Portable OBS 33.0.0** | `C:\Users\jeffr\OBS-Studio-33-Portable\bin\64bit\obs64.exe` | Target for live harness verification (`plugins\midi-fadester\`). |
| **Compiler & SDK** | Visual Studio 2022 Build Tools 17.14 (`MSVC 14.44`, Windows SDK `10.0.26100.0`) | `Visual Studio 17 2022` generator, `x64,version=10.0.26100.0`, C17/C++17. |
| **CMake & Formatter** | CMake `4.4.0`; CI requires `clang-format 17.0.3`; `gersemi` `0.21.0` | Use the isolated x64 clang-format 17.0.3 environment for all `.c`/`.h`/`.cpp`/`.hpp` changes. The installed VS LLVM 19.1.5 formatter produces incompatible output and is not used for this repo. |
| **Windows MIDI API** | `winmm.dll` / `winmm.lib` (Windows SDK `10.0.26100.0`, `<mmsystem.h>`) | Zero external MIDI dependencies (`R-PLAT-4`). |

---

## 2. Pre-Planning Technical Audit Findings (Verified Against OBS 33.0.0 Source)

### 2.1 Check 1: Does the OBS Frontend T-Bar API Fail Cleanly When Studio Mode Is Off?
**No — calling T-bar functions when Studio Mode is off crashes OBS, and `obs_frontend_release_tbar()` cancels transitions even when Studio Mode is on.**

1. **Null / Use-After-Free Crash When Studio Mode Is Off:**
   - Inspected `frontend/widgets/OBSBasic.hpp:1519`, `frontend/widgets/OBSBasic_StudioMode.cpp:96-108, 259`, `frontend/OBSStudioAPI.cpp:110-123`, and `frontend/widgets/OBSBasic_Transitions.cpp:750-827`.
   - `QSlider *tBar;` on `OBSBasic` is an **uninitialized raw pointer** until Studio Mode is enabled for the first time (`CreateProgramOptions()`), and becomes a **dangling pointer** when Studio Mode is turned off (`delete programOptions;` at line 259 deletes its child `tBar` without nulling `tBar`).
   - `obs_frontend_get_tbar_position()` (`OBSStudioAPI.cpp:122`) and `OBSBasic::TBarReleased()` (`OBSBasic_Transitions.cpp:752`) both dereference `tBar->value()` unconditionally without checking `previewProgramMode`.
   - **Our Fix (`R-FADE-1`):** Every T-bar operation checks `obs_frontend_preview_program_mode_active()` first and tracks `OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED` / `DISABLED`. When Studio Mode is off, T-bar calls are blocked and the UI shows a clear status hint.

2. **OBS 33 `obs_frontend_set_tbar_position` + `obs_frontend_release_tbar` Cancellation Bug (and Future-OBS Guard):**
   - In `OBSStudioAPI.cpp:115-118`, `obs_frontend_set_tbar_position(position)` calls `OBSBasic::TBarChanged(position)` directly via `QMetaObject::invokeMethod` **without** updating `tBar->setValue(position)`.
   - Because `tBar->value()` remains `0`, calling `obs_frontend_release_tbar()` at the end of a fader throw (`position = 1023`) causes `OBSBasic::TBarReleased()` (`OBSBasic_Transitions.cpp:752-777`) to read `int val = tBar->value()` (`0 <= T_BAR_CLAMP`), which **cancels** the manual transition (`"Manual transition cancelled"`) and snaps back to the old scene instead of completing.
   - **Our Fix (`R-FADE-1`):** When Studio Mode is active, our Qt-thread T-bar driver locates the Studio Mode `QSlider` (`property("class") == "slider-tbar"`) under `obs_frontend_get_main_window()`, calls `tBar->setValue(pos)` (which updates `tBar->value()` and fires `QSlider::valueChanged` → `OBSBasic::TBarChanged(pos)`), and calls `obs_frontend_release_tbar()` when the smoothed fader hits the completion rail (`<= 2` or `>= 1021`).
   - **Loud Error When Internal Widget Changes:** Because locating `"slider-tbar"` reaches into OBS's internal Qt window hierarchy, if `obs_frontend_preview_program_mode_active()` is true and the `"slider-tbar"` `QSlider` is not found, the plugin logs a `LOG_ERROR` and displays a loud error banner in the UI (`"Studio Mode T-bar widget ('slider-tbar') not found — this OBS version changed its internal Studio Mode UI"`), never failing silently.

3. **Transition Type Support (`ValidTBarTransition`, `OBSBasic_Transitions.cpp:782-795`):**
   - OBS 33 rejects both `"cut_transition"` **and** `"obs_stinger_transition"` for manual T-bar scrubbing, overriding either to `"fade_transition"`. Fade, Swipe, Slide, Luma Wipe, and Fade to Color work natively.

### 2.2 Check 2: Two-Source Crossfade Math (`libobs/obs-scene.c`)
- Inspected `libobs/obs-scene.c:68-127`:
  - OBS 33 composites `OBS_BLEND_NORMAL` scene items in premultiplied alpha (`GS_BLEND_ONE, GS_BLEND_INVSRCALPHA`).
  - If Source A (bottom) and Source B (top) are both set to `50%` alpha at the midpoint of a fade, Porter-Duff compositing yields $0.5 B + (1 - 0.5)(0.5 A) = 0.5 B + 0.25 A$, letting `25%` of the black canvas bleed through.
  - **Our Fix (`R-MIX-1`, `D-2`):** Default two-source crossfades to our **Dip-Free Video Mixer Dissolve** curve ($\alpha_A = \min(1, 2(1-t)), \alpha_B = t$ when $B$ is above $A$), producing an exact $(1-t)A + tB$ optical crossfade with **100% total coverage and 0% black dip**.

### 2.3 Check 3: Akai APC40 mkII Communications Protocol v1.2 Exact Map

| Hardware Control | MIDI Message | Channel(s) | Phase | Role in Midi Fadester |
|---|---|---|---|---|
| **Crossfader (A/B)** | `CC 15` (`0x0F`) | Ch 1 (`0xB0`) | **Phase 1** | Defaults to **Studio Mode T-Bar** (`D-1`); configurable to **Two-Source Dip-Free Crossfade** (`Source A ↔ Source B`) or Phase 2 `A/B` Bus |
| **Track Faders 1–8** | `CC 7` (`0x07`) | **Ch 1–8** (`0xB0`–`0xB7`) | **Phase 1** | **8 Fader Slots** (Single-Layer Opacity Fade, Two-Source Dip-Free Crossfade, or Cubic Audio Level) |
| **Master Fader** | `CC 14` (`0x0E`) | Ch 1 (`0xB0`) | **Phase 1** | **Master Audio Level** or **Master Layer Opacity** |
| **Track `A|B` Buttons 1–8** | `Note 66` (`0x42`) | **Ch 1–8** (`0x90`–`0x97`) | **Phase 2** | **Crossfader Bus Assign:** cycles `Thru` → `Bus A` → `Bus B` |
| **Track / Device Knobs** | `CC 48–55` / `CC 16–23` | Ch 1 (`0xB0`) | **Phase 2–3** | **Filter Numeric Settings** (Phase 2) & **Luma Key / Wipe Parameters** (Phase 3) |
| **Clip Grid & Scene Pads** | `Notes 0–39`, `82–86` | Ch 1 (`0x90` / `0x80`) | **Phase 2** | **Scene Select, Transition, Mute, Timed Fade-to-Black, OBS Hotkeys** |
| **SysEx Mode 2 + RGB LEDs** | `F0 47 7F 29 60 ...` | SysEx / Ch 1–8 | **Phase 5** | **Mode 2 (`0x42`) Init + RGB Pad, `A|B`, Mute, and Knob Ring LEDs** |

---

## 3. Target Architecture & File Layout

```mermaid
flowchart LR
    subgraph WinMMThread["WinMM Callback Thread (Lock-Free)"]
        MIDIIN["midiInProc (winmm.dll)\n7-bit CC / 14-bit CC / Notes"]
        Q["mfd_midi_queue_t\n(Lock-Free SPSC Ring Buffer)"]
        MIDIIN --> Q
    end

    subgraph CoreEngine["Pure-C Core (src/core/ — 100% Headless Unit-Tested in Phase 1)"]
        PARSE["mfd_midi_parser\nChannel-Aware (Ch 1-16 + CC/Note)\n14-bit MSB/LSB + Learn"]
        TAKE["mfd_takeover\nSoft Takeover (Pick-Up)\nWait / Cross / Engage"]
        SMOOTH["mfd_smoother\n30 ms Exponential Slew\nEndpoint Snap"]
        MIX["mfd_mixer_math\nDip-Free Dissolve (A=min(1,2(1-t)), B=t)\nFull-Center / Cosine / Linear\nCubic Audio (def^3)"]
    end

    subgraph OBSTick["OBS Video Tick & Render (src/obs/)"]
        LAYER["mfd_layer_filter\n(mfd_layer_mixer.effect)\nSingle Layer & 2-Source Crossfade"]
        AUDIO["Audio Fader + AFV\nobs_source_set_volume (def^3)"]
    end

    subgraph QtUIThread["Qt UI Thread (src/ui/)"]
        TBAR["Safe T-Bar Driver\nStudio Mode Gate + 'slider-tbar' Sync\n+ Loud Missing-Widget Error"]
        DLG["Tools -> Midi Fadester Dialog (Phase 1)\n(Dock Added in Phase 4)"]
    end

    Q --> PARSE --> TAKE --> SMOOTH --> MIX
    MIX --> LAYER
    MIX --> AUDIO
    MIX --> TBAR
    DLG --> PARSE
```

### 3.1 Phase 1 File Layout (`C:\midi-fadester`)

```text
C:\midi-fadester\
  CMakeLists.txt
  CMakePresets.json
  buildspec.json
  LICENSE
  README.md
  REQUIREMENTS.md
  PLAN.md
  data/
    manifest.json.in
    locale/
      en-US.ini
    effects/
      mfd_layer_mixer.effect     Phase 1: DrawAlpha premultiplied opacity shader
                                 (Phase 3 adds DrawLumaKey and DrawWipe)
  src/
    plugin-main.c                Module entry, registers mfd_opacity_filter, starts engine & Tools menu
    plugin-support.c.in / .h     Template logging helper
    core/                        Pure C17, zero OBS/WinMM/Qt headers; 100% unit-tested via ctest
      midi-types.h               Channel-aware address (type, channel 0..15, number 0..127), events
      midi-queue.h / .c          Lock-free SPSC ring buffer (1024 events) + overflow counter
      midi-parser.h / .c         Short-message decoder, 14-bit CC MSB/LSB state, MIDI Learn tracker
      smoother.h / .c            Configurable tau_ms (default 30 ms) exponential slew + snap
      takeover.h / .c            Soft takeover (pick-up) state machine + bidirectional throw flip
      mixer-math.h / .c          Dip-Free Dissolve, Full-Center, Cosine, Linear, Cubic dB law
      apc40-profile.h / .c       APC40 mkII default fader map (CC 15 T-Bar, CC 7 Ch 1-8, CC 14)
    midi/
      winmm-device.h / .c        WinMM enumeration, midiInOpen, explicit MMSYSERR_ALLOCATED error
                                 reporting, hotplug rescan (Phase 5 adds midiOut)
    obs/
      mfd-engine.h / .c          Tick callback, fader slot evaluation, global device config +
                                 per-Scene-Collection save/load JSON persistence
      mfd-layer-filter.h / .c    "Midi Fadester — Layer Opacity" GPU filter (auto-attached as
                                 "__midi_fadester_opacity__")
      mfd-tbar.h / .cpp          Studio Mode-gated, Qt "slider-tbar"-synced T-bar driver with loud
                                 missing-widget error + bidirectional auto-flip throw
    ui/
      mfd-settings-dialog.hpp / .cpp  Tools -> Midi Fadester configuration dialog (MIDI In picker,
                                      WinMM/T-bar error banner, Reconnect, APC40 profile button,
                                      fader mapping table with MIDI Learn & Soft Takeover status)
  tests/
    CMakeLists.txt
    test-midi-queue.c
    test-midi-parser.c
    test-smoother.c
    test-takeover.c
    test-mixer-math.c
    test-apc40-profile.c
    test-shader-syntax.c
```

---

## 4. Phased Implementation Plan & Per-Step Tests

### Phase 1 — Core MVP: Solving the Fader Problem End-to-End (Usable on APC40 mkII)

- **Step 1.1: CMake & OBS 33 Non-Legacy Packaging Scaffold**
  - Create `CMakeLists.txt`, `CMakePresets.json` (`10.0.26100.0`), `buildspec.json`, `data/manifest.json.in`, `data/locale/en-US.ini`, and `src/plugin-support.c.in` targeting the OBS 33 non-legacy plugin layout (`R-PLAT-2`).
- **Step 1.2: Pure-C Core Engine (`src/core/`) & Headless `ctest` Suite (`tests/`)**
  - Implement:
    - `midi-queue.c`: Lock-free SPSC ring buffer (`1024` events).
    - `midi-parser.c`: Channel-aware `(type, ch 0..15, num 0..127)` matcher, 14-bit CC MSB/LSB combiner (`CC 0..31` + `CC 32..63`), and one-shot MIDI Learn tracker.
    - `smoother.c`: Frame-rate-independent exponential slew ($\tau = 30\text{ ms}$ default) with `0.0005` endpoint snap.
    - `takeover.c`: Soft Takeover pick-up state machine (`WAITING`, `ENGAGED`, `MOVE_UP`/`MOVE_DOWN` hints) + bidirectional T-bar throw polarity flip.
    - `mixer-math.c`: **Dip-Free Video Mixer Dissolve** ($\alpha_A = \min(1, 2(1-t)), \alpha_B = t$), Full-Center, Cosine, Linear, and OBS Cubic Audio ($\text{mul} = d^3$, $d = \sqrt[3]{\text{mul}}$).
    - `apc40-profile.c`: Default APC40 mkII fader bindings (`CC 15` Ch 1 → T-Bar per `D-1`; `CC 7` Ch 1–8 → Fader Slots 1–8; `CC 14` Ch 1 → Master Fader).
  - **Step 1.2 Automated Tests (`ctest`):**
    - `test-midi-queue`: SPSC wrap-around, 10,000-event burst, overflow drop count.
    - `test-midi-parser`: APC40 `CC 7` on Ch 1–8 independence; 14-bit MSB/LSB pairing; MIDI Learn capture.
    - `test-smoother`: 30 ms slew response across `30/60/120 Hz` ticks; exact `0.0` and `1.0` snap.
    - `test-takeover`: Pick-up waiting when OBS value diverges, upward/downward crossing lock, external jump re-arm, bidirectional throw flip.
    - `test-mixer-math`: Verifies Porter-Duff composite of Dip-Free Dissolve has `0.0%` black dip at `t = 0.25, 0.50, 0.75`; verifies cubic dB round-trip (`def^3` and `cbrtf`).
    - `test-apc40-profile`: Verifies APC40 mkII default slot creation and channel addressing.
- **Step 1.3: WinMM MIDI In, GPU Layer Opacity Filter & Two-Source Dip-Free Crossfade**
  - Implement `src/midi/winmm-device.c`: Enumerates MIDI In ports, opens via `midiInOpen`, surfaces explicit `MMSYSERR_ALLOCATED` ("device in use by another application") error strings (`R-MIDI-1`), and handles unplug/reconnect (`R-MIDI-2`).
  - Implement `src/obs/mfd-layer-filter.c` & `data/effects/mfd_layer_mixer.effect`: Registers `"Midi Fadester — Layer Opacity"` (`id = "midi_fadester_opacity_filter"`), auto-attaches `"__midi_fadester_opacity__"` to bound sources without touching user filters, multiplies premultiplied RGBA by `opacity`, and calls `obs_source_skip_video_filter` when `opacity >= 0.999f`.
  - Implement single-layer fade, **Two-Source Dip-Free Crossfade (`Source A ↔ Source B`)**, and **Cubic Audio Level + AFV** in `src/obs/mfd-engine.c`.
  - **Step 1.3 Automated Tests (`ctest`):**
    - `test-shader-syntax`: Validates `data/effects/mfd_layer_mixer.effect` syntax, balanced braces, uniforms, UTF-8 no-BOM, and zero banned words.
- **Step 1.4: Studio Mode T-Bar Driver (Both OBS 33 Fixes + Loud Widget Error) & Tools Dialog**
  - Implement `src/obs/mfd-tbar.cpp`:
    - Guards all T-bar operations on `obs_frontend_preview_program_mode_active()`.
    - Locates the `"slider-tbar"` `QSlider` under `obs_frontend_get_main_window()` on the Qt thread, updates `setValue(pos)`, and calls `obs_frontend_release_tbar()` at the completion rails (`<= 2` or `>= 1021`) with bidirectional auto-flip.
    - Logs `LOG_ERROR` and sets a loud UI error banner if Studio Mode is active but `"slider-tbar"` is missing in a future OBS version (`R-FADE-1`).
  - Implement `src/ui/mfd-settings-dialog.cpp` (**Tools → Midi Fadester**):
    - MIDI In selector, **Load APC40 mkII Defaults** button, **Reconnect** button, live status / error banner (WinMM busy, Studio Mode off, or T-bar widget missing), global smoothing slider (`30 ms` default), and fader mapping rows with **MIDI Learn**, target type (`Studio Mode T-Bar`, `Two-Source Crossfade (A ↔ B)`, `Single Layer Fade`, `Audio Volume`), Source A / Source B pickers, Crossfade Curve picker (`Dip-Free Dissolve` default), `AFV` checkbox, and live Soft Takeover status (`Locked` / `Move ▲` / `Move ▼`).
- **Step 1.5: Portable OBS 33 Live Harness Verification (`R-TST-2`)**
  - Deploy `midi-fadester.dll` and `data/` to `C:\Users\jeffr\OBS-Studio-33-Portable\plugins\midi-fadester\`.
  - Verify in portable OBS 33.0.0: clean load without `Legacy` badge, `mfd_layer_mixer.effect` D3D11 compilation, Studio Mode off T-bar safety, Studio Mode on `"slider-tbar"` lookup and crossfade completion, two-source dip-free crossfade, and clean exit with `obs_get_num_leaks() == 0`.

---

### Phase 2 — Multi-Strip Buses (`Thru | Bus A | Bus B`), Filter Modulation & Buttons/Hotkeys
- Add 8-strip `Thru | Bus A | Bus B` crossfader matrix (`Note 66` `A|B` assign on Ch 1–8) and N-source chain crossfader.
- Add `src/obs/mfd-filter-mod.c` to drive any numeric property (`OBS_PROPERTY_FLOAT` / `OBS_PROPERTY_INT`) on any filter with per-tick batching and epsilon gate.
- Add button/pad bindings for Preview/Program scene select, Trigger Transition, Mute, Timed Fade-to-Black over $N$ ms, and any registered OBS hotkey (`obs_enum_hotkeys` + `obs_hotkey_trigger_routed_callback`).

### Phase 3 — Hardware Video Mixer Blend Modes, Luma Key Fader & Wipe Faders
- Add per-layer OBS scene-item blend mode control (`OBS_BLEND_LIGHTEN` / NAM, `OBS_BLEND_ADDITIVE`, `OBS_BLEND_SCREEN`, `OBS_BLEND_MULTIPLY`, `OBS_BLEND_DARKEN`) with automatic Full-Center curve selection (`D-2`).
- Add `DrawLumaKey` (Bright/Dark Luma Key fader) and `DrawWipe` (Horizontal, Vertical, Radial Circle, Box soft-edge wipe faders) to `data/effects/mfd_layer_mixer.effect`.

### Phase 4 — Dockable Video Mixer Panel (`Midi Fadester` Dock)
- Add a dockable 8-strip Video Mixer Panel (`obs_frontend_add_dock_by_id`) with live fader meters, soft-takeover arrows, `Thru|A|B` bus buttons, and blend/key selectors inside the OBS main window (`D-3`).

### Phase 5 — Controller Lights & Bidirectional MIDI Out Feedback
- Add WinMM `midiOutOpen`, APC40 mkII SysEx Mode 2 (`0x42`) introduction (`D-4`), and dirty-checked MIDI Out feedback for the 5×8 RGB clip grid (Red = Program, Green = Preview, Cyan = Active Layer, Amber = Assigned), `A|B` bus LEDs, Mute/Activator LEDs (with soft-takeover blink), and Knob LED rings.

---

## 5. Risk Register (`R1 .. R6`)

| ID | Risk | Mitigation |
|---|---|---|
| `R1` | **OBS 33 Crash when calling T-bar API with Studio Mode off** (`OBSBasic::tBar` is null or deleted) | Always gate T-bar operations on `obs_frontend_preview_program_mode_active()` and listen to `OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED` / `DISABLED`. |
| `R2` | **OBS 33 `obs_frontend_release_tbar()` cancels transitions** because `obs_frontend_set_tbar_position` never updates `tBar->setValue()` — and reaching into `"slider-tbar"` could break in a future OBS version | Drive the Studio Mode `tBar` `QSlider` (`property("class") == "slider-tbar"`) on the Qt UI thread when Studio Mode is active, and **emit a loud `LOG_ERROR` + UI error banner if `"slider-tbar"` is not found while Studio Mode is active**. |
| `R3` | **25% midpoint brightness dip when crossfading two alpha layers in a scene** | Default Normal-blend two-source crossfades to our **Dip-Free Video Mixer Dissolve** curve ($\alpha_{\text{bottom}} = \min(1, 2(1-t)), \alpha_{\text{top}} = t$). |
| `R4` | **WinMM deadlock if `midiInClose` or `midiOut*` is called inside `midiInProc`** | `midiInProc` only pushes 8-byte events into the lock-free SPSC ring buffer (`R-THR-1`). All device open/close calls happen on the UI thread. |
| `R5` | **WinMM exclusive device lock (`MMSYSERR_ALLOCATED`)** when another app holds the APC40 mkII | Never fail silently (`R-MIDI-1`); display an explicit error banner naming the device and explaining that WinMM allows only one app at a time, with a 1-click **Reconnect** button. |
| `R6` | **Filter `obs_source_update` overhead during fast fader sweeps** | Layer opacity updates write directly to atomic floats in `mfd_layer_filter` (zero `obs_source_update` cost during a fade!). |

---

## 6. Autonomous Overnight Decisions (`D-8+`, 2026-10-27)

| ID | Decision | One-Line Reasoning |
|---|---|---|
| `D-8` | Apply the `6 %` T-bar origin start band symmetrically (`x > 0.06` normal polarity, `x < 0.94` reversed polarity) with throw progress $t$ rescaled to `0` at `0.06` / `0.94` on `Idle -> Throwing`, while keeping `Throwing -> Idle` abort at `x <= 0.03` / `x >= 0.97`. | Gives both rails an identical `3 %` hysteresis deadband (`CC 4..7` and `CC 120..123`) so rail jitter never starts spurious transitions regardless of current bidirectional polarity. |
| `D-9` | Normalize all `get_state` and UI `reason` strings to the exact trailing-period sentences in `MIDI-FADESTER-UI.md` (`"Studio Mode is off."`, `"Not used. Click to set up."`, `"<Layer> is no longer in scene <Scene>."`, `"Scene <Scene> was deleted."`, `"<Source> has no audio."`). | Ensures the engine, Tools dialog, and external obs-websocket surfaces share a single canonical sentence source of truth without string rewriting. |
| `D-10` | Ground scene stack-order detection in `libobs/obs-scene.c` (`scene->first_item` = index `0` rendered first/bottom; higher index = rendered later/on top), with an optional pinned `scene` per slot and automatic scene resolution when `scene` is omitted. | Preserves full v1 `API-CONTRACT.md` backward compatibility while guaranteeing Left (`0 %`) and Right (`100 %`) always show the user's chosen Left and Right layers regardless of scene stacking order. |
| `D-11` | Check `!obs_source_removed(src)` in `libobs` scene/source queries and subscribe to both `"source_remove"` and `"source_destroy"` on `obs_get_signal_handler()`. | `libobs` fires `"source_remove"` after setting `s->removed = true` but before unlinking the name from `public_sources`, so checking `obs_source_removed` updates preconditions immediately on deletion with zero polling. |
| `D-12` | Report the Output bar percentage directly from the calibrated position `last_raw_norm` ($\text{round}(x \times 100)$) in all states, and reset takeover (`WAITING`, `parked = false`, identity `[0, 1]` rescale, `polarity_reversed = false`) plus `tbar_state = MFD_TBAR_IDLE` whenever a slot's `target_type` changes. | Prevents carried-over rescale anchors or parked/throw flags from distorting the live readout or the next mode's fader mapping. |
| `D-13` | Remove both `QTimer`s from `src/ui/` (`33 ms` UI refresh poll and `2000 ms` MIDI health poll) and replace them with outermost-unlock `ui_notify_fn` coalescing (`MfdUiDispatcher` `Qt::QueuedConnection`) plus a Win32 `WM_DEVICECHANGE` `QAbstractNativeEventFilter`, enforced by a source-scan guard in `test-shader-syntax`. | Satisfies the standing "no timers anywhere" rule end-to-end while keeping live fader bars, smoother ramps, and USB hot-plug recovery strictly event-driven. |
| `D-14` | Harden `mfd_midi_queue` / `mfd_winmm_device` with `<util/threading.h>` `os_atomic_*` operations, protect all non-RT engine/WebSocket/UI state with a recursive `pthread_mutex_t state_mutex` that drains events and UI notifications strictly after the outermost unlock, and unregister WebSocket vendor requests before engine teardown. | Eliminates cross-thread data races, render-thread `obs_frontend_*` / disk-save stalls, and unload callback races across WinMM, OBS render, `obs-websocket`, and Qt UI threads. |
| `D-15` | Make the 3-step `Set up` sheet modeless and transactional via `mfd_setup_session` (`candidate_addr`, `candidate_invert`, `candidate_raw_norm`, `base_slot_rev`), pausing live OBS writes on the edited strip until **Done**, preserving hardware CCs on `[Not used]`, and sharing `evaluate_slot_preconditions_const` as the single validator for both Step 2/3 gating and commit. | Lets operators add or fix OBS sources mid-setup without closing the dialog, prevents accidental live broadcast writes during Step 3 `"Try it"`, and guarantees validator/engine equivalence structurally. |
| `D-16` | Gate the First-Run Offer on `!first_run_offer_dismissed && frontend_finished_loading && apc40_controller_detected`, defaulting `first_run_offer_dismissed = true` whenever an existing `0.1.x` `global.json` lacks `"first_run_offer_dismissed"` or a scene collection loads non-default slots, and binding `Master` on `[Yes]` only when an audio source matches `"Desktop Audio"` case-insensitively. | Protects existing `0.1.x` configurations from unsolicited reset prompts and avoids guessing an arbitrary audio source on non-English or custom OBS setups. |
| `D-17` | Add a structured `enum mfd_winmm_error_kind` on `mfd_winmm_device` and distinguish deleted audio sources (`"<Source> was deleted."`) from non-audio sources (`"<Source> has no audio."`), plus gate takeover pickup prompts on `has_last_fader == true`. | Closes every controller and strip state in a deterministic precedence table without brittle error-substring parsing or phantom pickup warnings on untouched faders at startup. |
| `D-18` | Link `Qt6::Svg` ONLY (`QSvgRenderer` inside a custom `QWidget::paintEvent`) and run `test-ui-dialog` on Windows `qwindows` (`QT_PLUGIN_PATH` + `Qt::WA_DontShowOnScreen` + `show()` + `grab()`), never linking `Qt6::SvgWidgets` or requiring `qoffscreen.dll`. | Verified directly against `C:\Users\jeffr\OBS-Studio-33-Portable\bin\64bit` and `obs-deps-qt6`: `Qt6Svg.dll` and `qwindows.dll` ship in OBS 33, whereas `Qt6SvgWidgets.dll` and `qoffscreen.dll` do not. |
| `D-19` | Heap-allocate `struct mfd_ui_catalog` (`mfd_ui_catalog_create` / `mfd_ui_catalog_destroy`) and validate UI screenshots in `${CMAKE_CURRENT_BINARY_DIR}/ui_screenshots` during normal `ctest` while exporting `docs/screenshots/*.png` via `--export-screenshots` for `TESTING.md`. | Prevents `> 600 KB` catalog structs from overflowing Windows' `1 MB` thread stack and keeps `ctest` runs non-tree-dirtying and font-hinting resilient across machines and CI. |
| `D-20` | Define `QT_NO_KEYWORDS` on Qt6-compiling targets (`midi-fadester` and `test-ui-dialog`) and derive `QT_PLUGIN_PATH` in `tests/CMakeLists.txt` from `Qt6::Core`'s `IMPORTED_LOCATION` (`<qt_root>/plugins`). | Avoids Qt's `#define slots` macro colliding with pure-C `struct mfd_ui_snapshot::slots` and ensures `test-ui-dialog` resolves `qwindows.dll` automatically on both local `obs-deps-qt6` caches and GitHub Actions `windows-2022`. |
| `D-21` | Generalize `src/core/apc40-profile.{h,c}` (`0.3.0`) into a declarative `struct mfd_controller_profile_def` registry carrying an explicit `enum mfd_profile_support_tier` (`CUSTOM`, `VERIFIED`, `BETA_UNTESTED`), WinMM port match substrings, physical topology flags (`has_crossfader`, `track_fader_count`, `has_master_fader`), upper desk SVG style (`CLIP_PADS`, `KNOB_ROWS_3`, `TRANSPORT_AND_KNOBS_1`), and factory CC bindings for `apc40mk2` (Verified) plus `apcminimk2`, `midimix`, `nanokontrol2`, and `launchcontrolxl` (Beta untested specs). | Lets operators plug in common 8- and 9-fader USB MIDI mixers immediately with honest amber `BETA (untested spec)` badges, physical-strip filtering on `Strips`, target-preserving layout switching (`mfd_engine_select_profile`), and 1-struct extensibility for future controllers without silent assumptions. |
| `D-22` | Expand the slot model from `10` to `18` slots (`0..9` fader strips + `10..17` `fx_1 .. fx_8` with `kind = "fx"`), keeping `fx_1..fx_8` `enabled = true` across all 6 profiles while `mfd_profile_has_physical_slot` remains strictly truthful about physical hardware controls (`apc40mk2` Device Knobs `Ch 1 CC 16..23`, `nanokontrol2` `CC 16..23`, `midimix` `CC 18..60`, `launchcontrolxl` `CC 49..56`, `0` on `apcminimk2`/`generic`), and keep `api_version: 1` per `PLAN-FX.md`. | Preserves channel faders (`V2`/`V3`/`V4` story layers in *Fabel*) and A/B crossfades while making all 8 FX slots usable from hardware knobs, MIDI Learn, and Stream Deck + dials without breaking `0.1.x` `SurfaceStore` clients. |
| `D-23` | Implement `MFD_TARGET_FILTER_PARAM` (`"filter_param"`) with `[from_val, to_val]` sub-range mapping (supporting inverted ranges and neutral-at-0% origins), quantized mapped-value write gating, signal-cached property metadata (zero `obs_source_properties()` calls on the video render tick), weak-ref tracked source/filter signal handlers (`obs_weak_source_t *`), and external OBS `"update"` Soft Takeover sync (`origin: "obs"`). | Eliminates 60 Hz `obs_source_properties()` heap churn and `obs_filter_get_parent()` lifetime hazards, supports nested `OBS_PROPERTY_GROUP` properties and Visual Sidechain dynamic `.shader` reloads with zero timers, and prevents physical knob jumps after OBS UI edits. |
| `D-24` | Manage `bypass_at_zero` through a per-`(source, filter)` aggregated lease table (`struct mfd_filter_bypass_lease`) with pre-mutation `detach_filter_binding_locked`, source/filter rename tracking, live shutdown restoration, and persisted `filter_pre_bypass_enabled`. | Allows two FX slots to modulate different properties on the same OBS filter without fighting over `obs_source_set_enabled`, and guarantees filters are never left secretly disabled after unbinding or unloading the plugin. |
| `D-25` | Provide `reset_fx` (`CLEAN / ALL FX OFF` in OBS UI, `obs-websocket` vendor API, and Stream Deck `__all_fx__` / dial actions) targeting every active `kind == "fx"` or `filter_param` slot (`ms = 0` or `50..20000`), snapping unavailable FX slots offline with `pending_clean_apply_on_avail = true`. | Satisfies *Fabel*'s live-show panic requirement: one press clears every FX slot back to clean (`from_val` + bypass) even across temporarily missing sources without disturbing non-filter channel faders, A/B crossfades, or media playback. |

---

## 7. Translations (`R-I18N-1..5`; requested by the operator 2026-10-31)

Goal: Midi Fadester follows the language OBS runs in, in the ten languages obs-playlister and visual-sidechain have.

*Added 2026-11-01 (operator):* Dutch (nl-NL) as an eleventh language, made the same way as the ten (OBS 33's own
Dutch where the English is word for word OBS's, Claude's draft, a Gemini 4 Argon review); REQUIRED_LOCALES, R-I18N-4
and the README list include it.

*Added 2026-11-20 (operator):* Italian (it-IT) as a twelfth language, 13 with English (OBS 33's own Italian where the
English is word for word OBS's, Claude's draft; not yet reviewed by a second model or a native speaker);
REQUIRED_LOCALES, R-I18N-4 and the README list include it.

Today `en-US.ini` has 5 keys; about 480 distinct visible strings are hardcoded (inventory 2026-10-31: settings dialog
~111, ui-sentences.c ~104, setup sheet ~79, engine reasons and errors ~75, controller drawing ~38, APC40 and MIDI
device texts). Each step ends with the full ctest green and its own commit; the push comes once, after step 6.

1. **Step 7.1 -- No English as data (no visible change).** `ui-sentences.c` stops comparing slot labels with the
   default English labels: whether a label is the default comes from comparing with the defaults the code itself
   generates (kept English), and the display then picks the translated default. The "Studio Mode is off." test
   (`ui-sentences.c:287`) becomes a reason code beside `cached_reason` in the engine; the API `reason` text stays
   English. The "At end." comparisons (`mfd-settings-dialog.cpp:1447, 2238`) become an `at_end` flag in
   `mfd_ui_strip_presentation`. The first-run layout finds desktop audio by output channel
   (`obs_get_output_source(1)`), not by the English name "Desktop Audio" (`mfd-engine.c:3493`, a bug in any other
   language today). Device and engine errors keep their English text for logs and the API and gain an error kind plus
   arguments for the UI. The self-test finds OBS's Transition button by object name, not by its text
   (`mfd-tbar.cpp:145`). Chained `.arg()` calls with user names become single-pass fills (a name containing "%1" must
   not be replaced again). **Tests**: existing ctest unchanged and green; new cases for the at-end flag, the reason
   code, and a scene name containing "%1".

   *As built (7.1):* new `src/core/slot-messages.{h,c}` (pure C17): `struct mfd_msg` = `enum mfd_msg_code` + five
   arguments; one table gives each code its API slug and English template (`%1`..`%5`, filled in one pass). Every slot
   reason and engine error is now set as a message; the English text for logs and the API is formatted from it and is
   byte-identical to before (long names now fit up to 255 bytes per argument). Slots keep `cached_reason` (English)
   beside `cached_reason_msg`; change detection compares code plus arguments. Public engine calls keep their
   char-buffer form and gain `_msg` siblings (`get_slot_status_msg`, `validate_setup_candidate_msg`,
   `commit_setup_session_msg`, `update_slot_config_msg`, `set_slot_value_msg`, `reset_fx_msg`,
   `validate_filter_param_binding_msg_locked`, `fill_vendor_catalog_msg_locked`). The vendor API adds `reason_code`
   to slot data and procs, `error_code` to every error response (engine codes from the table; API-only codes
   `missing_parameter`, `invalid_parameter`, `unknown_slot`, `unknown_profile`, `scene_not_found`, `source_not_found`,
   `slot_unavailable`, `shutting_down`) and `device.error_code` / `device.winmm_code`. The T-bar reason is the code
   `tbar_slider_missing` (same English). "Setting ... is already controlled by %3" also carries the owner's slot
   index as `%4`, so the UI can show its translated strip title.
   Default labels: profiles load with empty labels; `mfd_engine_set_slot_label` and config load store an empty label
   for any profile's English default (`mfd_profile_is_default_slot_label`, the single rule); the saved config and the
   API `name` use `mfd_engine_slot_english_label`. `mfd_ui_strip_title` uses the same rule (empty or a code-generated
   English default shows the short title), so old configs and the existing tests keep their titles; a typed label
   shows as typed. `is_stock_profile_slot_label` named in the review does not exist in this tree; the matchers in
   `mfd_engine_select_profile` now set empty labels. The MIDI Learn log line names the slot id.
   `mfd_ui_strip_presentation` gains `at_end`; `mfd_ui_strip_input` gains `reason_msg` (the amber Studio Mode action
   checks the code). The settings dialog and the SVG test the flag. First-run Master: the source on OBS output
   channel 1, then 2, through `mfd_scene_graph_ops.get_output_source_name` (production: `obs_get_output_source` with
   release; test fakes return their desktop audio). WinMM errors keep `last_error` and add `error_operation` (open or
   start), `error_code` (MMRESULT) and `error_device_name`, copied into the UI snapshot. The self-test finds OBS's
   Transition button as the first visible text push button in the layout holding the T-bar slider. The SVG header,
   strip and crossfader cells fill geometry first and names last in one multi-argument `arg`; the setup-sheet title
   uses one multi-argument `arg`.
   Tests: `test-ui-sentences` sets `reason_msg` for the Studio Mode case (it compared the English reason, which is now
   a code) and adds cases for the code-not-text rule, `at_end`, single-pass fill of names holding "%1"/"%2", message
   equality and slugs, empty default labels; `test-vendor-api` checks `reason_code`, `error_code`, the empty stored
   label with the English API `name`; both fake scene graphs inject the output-channel lookup. 15/15 green.
2. **Step 7.2 -- The text hook and the key check (`src/core/mfd-text.{h,c}`).** As obs-playlister's `pl_text`:
   `mfd_text(key, english)` returns the lookup's text or `english`; `mfd_text_set_lookup(fn)` is set in
   `plugin-main.c` to a wrapper of `obs_module_text` that returns NULL when OBS gives back the key;
   `mfd_text_fill(out, size, text, values, count)` fills `%1`..`%9` in one pass into a char buffer (a missing value is
   left out, other `%` stay, never printf). Qt gets `mfdText(key, english)` returning QString and a single-pass
   `mfdFill`. `check-locale-keys.cmake` learns `mfd_text("Key", "English")` and `mfdText("Key", "English")`, and checks
   that the English literal equals `en-US.ini`'s text. **Tests**: `test-mfd-text` (lookup, fallback, placeholders
   missing, repeated, out of order, `%10`, `%` kept, buffer too small); a negative key-check test for a changed English.

   *As built (7.2):* `src/core/mfd-text.{h,c}` (C17, no OBS): `mfd_text`, `mfd_text_set_lookup`, `mfd_text_fill`
   (single pass; a cut lands on a UTF-8 character boundary; returns the length), and `mfd_text_or_english(translate,
   key, english)` so one table can serve the UI (translated) and the API (English) without writing the English
   twice. `slot-messages.c` now fills through `mfd_text_fill` (`mfd_msg_fill`). `plugin-main.c` sets the lookup first
   in `obs_module_load` (cleared again if the engine fails) and clears it last in `obs_module_unload`; the wrapper uses
   `obs_module_get_string`'s boolean. `src/ui/mfd-text-qt.{hpp,cpp}`: `mfdText` (`QString::fromUtf8`) and `mfdFill`
   (one pass over `%1`..`%9`). `check-locale-keys.cmake` now reads `obs_module_text("Key")`,
   `mfd_text("Key", "English")`, `mfdText("Key", "English")` and `mfd_text_or_english(flag, "Key", "English")` with the
   English split over literals and lines, strips comments first, decodes C escapes (`\xHH`, `\n`, `\t`, `\"`) and
   en-US.ini's escapes to bytes and compares them, treats only `#` as a comment, reports a key built at run time unless
   its family is listed (only the hook's own two calls are), and reports any hook call it cannot read (a macro or
   variable as English, a complex flag), so nothing goes unchecked silently. The Qt and vendor-API test mains load
   `data/locale/en-US.ini` (path from CMake, `MFD_TEST_LOCALE_FILE`) with `text_lookup_create` into
   `obs_module_lookup`, install the hook, assert it works, and destroy it at the end; `test-ui-dialog` also checks
   `mfdFill`. Tests added: `test-mfd-text` (also two-/three-/four-byte cuts, exact fit, `mfd_msg_fill`) and four
   key-check cases (reads a wrapped call; fails on changed English, on changed English in a wrapped call, on a key
   built at run time). 20/20 green.
3. **Step 7.3 -- Core texts to keys.** `ui-sentences.c`, `midi-parser.c` (status lines), `filter-math.c`'s " (Off)" on
   the UI path, the APC40 and Generic profiles' display texts and notes (by slug), and the winmm device messages:
   whole-sentence keys with placeholders (up and down move hints as two sentences, fallback words such as "Left" or
   "layer" as their own keys, one and many forms for counts). **Tests**: the existing English assertions in
   `test-ui-sentences`, `test-midi-parser`, `test-takeover`, `test-apc40-profile` stay as they are (no lookup set, so
   English), plus a test with a lookup that returns marked text, proving every sentence goes through the hook.

   *As built (7.3):* `ui-sentences.c` rewritten: every sentence is one `mfd_text("Key", "English")` filled in one
   pass (`%1`..`%4`); a missing name has its own whole sentence (`*Unnamed`, `MixNoLeft` / `MixNoRight`), so no
   fallback word is stitched in. English is unchanged except: a half-chosen layer pair keeps the chosen name (as
   before), an unnamed single layer reads "Shows or hides a layer" / "Layer %1% visible", an incomplete filter
   binding reads "Filter setting" / "%1 controls a filter setting", and pickup hints are whole sentences per control:
   fader up/down, "Move the crossfader left/right to %1% to pick up.", "Turn the knob left/right ...". The one test
   that compared the crossfader's old "Move the fader down" English now expects the crossfader sentence (the plan's
   review asks for left/right there). Counts: "%1 is also in scene %2 and %3 other scenes" keeps its English; a
   translation words it without agreement. New UI helpers: `mfd_ui_strip_name` ("Fader %1" for a numbered default),
   `mfd_ui_format_db`, `mfd_ui_format_percent` (the decimal point stays "."), `mfd_ui_format_msg` (reasons and errors
   from their codes; "already controlled by" names the owner strip translated) and `mfd_ui_format_device_error`
   (banner from kind, operation, WinMM code and device; with no device at all the configured-but-missing case now
   leaves `error_device_name` empty and shows the no-devices sentence, as `last_error` does). `slot-messages.c`: one
   switch of `mfd_text_or_english(translate, "Msg.*", ...)`, `mfd_msg_format(msg, translate, ...)`; the API calls it
   with false, so its English is byte-identical. `midi-parser.c` (last MIDI readout, Learn button),
   `filter-math.c` (`_ex(translate)`: "%1 (Off)" only on the UI path), `apc40-profile.c`
   (`mfd_profile_ui_display_name/_short_name/_spec_note`: Generic's names and all six notes; brand names stay),
   `mfd_engine_format_slot_display_value_ex(translate)`, and `plugin-main.c` (`obs_module_name` returns the product
   name as is, `obs_module_description` through the hook; en-US.ini's unused old `PluginDescription` text replaced
   by the code's). `takeover.c`'s bar formatters are used only by tests and stay English. en-US.ini: 176 keys.
   Tests: `test-ui-sentences` gains a marked lookup (en-US.ini wrapped in guillemets, path from CMake) run over every
   formatter, target, state, code, kind, curve and profile, failing on any text without the mark or with a `%N`
   left, and checking the API English stays unmarked; `test-apc40-profile` checks the UI texts equal the English
   profile fields with no locale. 20/20 green.
4. **Step 7.4 -- Qt UI to keys.** The settings dialog, the setup sheet and the controller drawing (every SVG text
   through `xml_escape`), engine reasons and errors formatted from their codes in the UI, and the T-bar's error line.
   Combo labels are translated, their item data stay as they are. The Qt tests' `main()` loads `data/locale/en-US.ini`
   with `text_lookup_create` and sets it as the module lookup, so their English assertions keep passing through the
   real keys. **Tests**: `test-ui-dialog` unchanged and green; a run with a marked lookup that finds no hardcoded
   English left in the dialog's widget texts (every QLabel, QAbstractButton, QGroupBox, QComboBox item and tooltip).

   *As built (7.4):* every visible text in `mfd-settings-dialog.cpp` (`Dialog.*`, ~95 new keys plus reused core keys),
   `mfd-setup-sheet.cpp` (`Setup.*`, ~67) and `mfd-controller-svg.cpp` (`Map.*`, 38) is a `mfdText` key filled with
   `mfdFill`; no `QString::asprintf` or `.arg` on a translated text or over names remains (the remaining `.arg`
   calls fill numbers, colours and the font attribute). The English is unchanged, except the setup sheet's filter
   count, now count-free: "%1  (Filters: %2)" / "%1  (Scene · Filters: %2)" (no test asserted the old "1 filter" /
   "%1 filters"). Combo labels are translated, item data unchanged; the curve combo's "Full-center" keeps its own key
   because its English differs from the core's "Full at center". Help HTML is three keys, one per block. The UI shows
   profile names and notes through `mfd_profile_ui_*`, strip values through
   `mfd_engine_format_slot_display_value_ex(..., true)`, the device banner through `mfd_ui_format_device_error` (falls
   back to `last_error` if that gives nothing), and engine refusals through the `_msg` calls and `mfd_ui_format_msg`.
   `QProgressBar::setFormat` texts pass a helper that puts U+2060 after a `%` followed by p, v or m. Text-bearing
   labels and buttons in the setup sheet with `setFixedWidth` now use `setMinimumWidth` (11 places; the dialog had
   none besides the "×" glyph button). SVG: each `<text>` is built geometry first, then the text escaped once with
   `xml_escape` on insertion (the old `&amp;` / `&lt;` literals became plain text in the English); eliding is by
   measured Segoe UI width (`QFontMetrics`), the header status dot and the Beta badge follow the measured text.
   Left as is: painted numeric bar labels ("%1%  %2 %3%"), glyph-only buttons, `obs_module_text("ToolsMenuTitle")`.
   Tests: `test-ui-dialog` unchanged and green; at its end a marked lookup (en-US.ini in guillemets) builds a fresh
   dialog, every tab, the setup sheet, the controller map for all six profiles and the mode cards, and scans labels,
   buttons, group titles, placeholders, progress formats, spin suffixes and prefixes, combo items, tab texts, table
   headers and cells, tooltips, window titles and the SVG `<text>` nodes; marked spans (also elided ones) are removed
   and what is left must be data (the fake scene graph's names, brand names, the product name, the machine's MIDI
   port names, the unit "px"), matched as whole words. en-US.ini: 377 keys. 20/20 green. The portable OBS harness was
   not run: an OBS (`docs\demo-reel\production\obs\portable\bin\64bit\obs64.exe`) was running. Known for 7.6: with
   marks the nanoKONTROL2 transport labels ("STOP", "PLAY") and several strip labels elide, so longer translations
   will; the widths need the German/Russian/Japanese run.
5. **Step 7.5 -- The ten files and the file check.** `tests/check-locale-files.cmake` ported from obs-playlister
   (`%1`..`%9` sets, any printf conversion refused, `&` count kept for keys with a mnemonic, UTF-8 without BOM, names,
   all ten required) with its negative tests. Strings whose English is word for word OBS's own start from OBS 33.0.0's
   official translations; Claude drafts the rest; Gemini 4 Argon reviews each file; corrections are applied unless one
   breaks a rule. README gets a Languages section.

   *As built (7.5, the file check only; the ten files, REQUIRED_LOCALES and the README section come next):*
   `tests/check-locale-files.cmake` and `check-locale-files-bad.cmake` ported from obs-playlister (keys missing,
   extra or repeated; `%1`..`%9` sets; unescaped quotes; xx-YY.ini names; UTF-8 without BOM; REQUIRED_LOCALES when
   set). Added: printf conversions are refused in every file, en-US.ini included: positional (`%1$s`) and width forms
   (`%5s`, also `%1d`, so a placeholder may not be glued to a letter) on the raw text, then any other conversion with
   flags, length (`hh`..`L`, `I64`) and the letters `sdiufFeEgGxXocpnaASC` once the placeholders are out; `%%` is a
   literal; the space flag is not refused ("50 % visible"), so French/German spacing passes, while German "10%-ige"
   must be written "10 %-ige". Qt mnemonics: the count of `&` followed by a letter or digit must equal the English,
   after `&&` and HTML entities (`&rarr;`) are taken out, so "fader & video" and `Map.Transport` can be translated
   freely. Fixtures `tests/fixtures/locale-good` (adds a percent line and a mnemonic line) and `locale-bad` (adds a
   printf and a mnemonic fault). Tests: `check-locale-files` (real data/locale: 0 translations, 377 keys),
   `-passes-a-good-file` (also fails on any "CMake Error"), and ten `-catches-*` cases. 32/32 green.
6. **Step 7.6 -- Checks.** Sonnet 5.5 post-code QA before each build; full ctest; the portable OBS 33 harness (R-TST-2)
   in English; one run each in German (length), Japanese (CJK) and Russian, looking for cut-off text in the dialog and
   the controller drawing (fix elide widths). One push. The version (0.6.0) changes only on the operator's word.
   *As built (2026-11-01):* the live self-test (`scripts/run-live-selftest.ps1`, portable OBS 33.0.1, APC40 and
   loopMIDI) passes in full with zero memory leaks in English, German, Japanese and Russian (user.ini `Language=de-DE` /
   `ja-JP` for the run, restored after); the German and Japanese files load (no "Failed to load" line for
   midi-fadester.dll), the Transition button is found by structure in every language, and the dialog, setup sheet
   and controller drawing build without error. The script now installs every language file (it copied only
   en-US.ini before, so a non-English run tested the English fallback) and starts OBS with `--disable-updater`:
   OBS 33.0.1 (2026-10-29) was offered by the updater, its dialog blocked the window close, the run was killed
   and the next start reported a crash. Not done: a look by eye for cut-off text in the dialog and
   the drawing (the self-test checks behaviour, not layout); the marked-lookup test already showed the
   nanoKONTROL2 STOP/PLAY labels and some strip labels get cut in English, so long translations will too. Still
   0.6.0; the version changes on the operator's word.


**Review round 1 (2026-10-31, Codex GPT-6.1 Sol ultra and Gemini 4 Argon High via agy): taken, and binding for the
steps above where they differ.**

- *Defaults:* a default slot label is stored as an empty label (with a load-time migration: a stored label equal to
  that slot's English default becomes empty); the display shows the translated default, the API `name` and saved
  config keep the English default for an empty label. The duplicate stock-label matchers (`is_stock_profile_slot_label`,
  `mfd_engine_select_profile`) use the same rule. No English comparison remains.
- *"At end."*: also `mfd-controller-svg.cpp:353`; the `at_end` flag reaches the SVG builder. The engine's change
  detection (`mfd-engine.c:2183`) compares the reason code plus its arguments.
- *Transition button*: OBS 33 gives it no object name (`OBSBasic_StudioMode.cpp:78`); the self-test identifies it
  structurally (the push button beside OBS's T-bar slider), not by text.
- *Desktop audio*: found through the injectable scene-graph ops (`mfd_scene_graph_ops`), which call
  `obs_get_output_source(1)` and `(2)` and release them; the headless tests inject a fake.
- *API boundary*: everything the vendor API returns (`reason`, `error`, `label`, `name`, `display_value`,
  `profile_display_name`, `device.error`) stays English. The UI formats its own texts from structured values and
  codes: the filter " (Off)" suffix, profile display names and notes (all six profiles), device errors (extending
  the existing `error_kind` with the operation and error code). `reason_code` and `error_code` fields are added to the
  API alongside the English text, so the Stream Deck plugin can translate later.
- *Hook*: `src/core/mfd-text.{h,c}` is standard C17 only (no `dstr`, no OBS header); the bounded filler writes into a
  char buffer. The lookup in `plugin-main.c` uses `obs_module_get_string`'s boolean result. The hook pointer is set in
  `obs_module_load` before any consumer starts and cleared in `obs_module_unload` after they stop; text is looked up
  on use and never cached across a locale change. UI texts are built on the Qt thread; nothing on the video tick or a
  websocket thread calls the hook (the API stays English).
- *Qt*: `mfdText` / `mfdFill` live outside core (`src/ui/mfd-text-qt.{hpp,cpp}`), copying with `QString::fromUtf8`.
  The SVG builder formats its geometry first and inserts escaped texts last (no 14-argument `.arg` chain).
  `QProgressBar::setFormat` gets a text whose `%` are not followed by `p`, `v` or `m` (a filled value is escaped).
- *Tests*: `test-ui-dialog` and `test-vendor-api` define their own module text functions; their `main()` loads
  `en-US.ini` from a CMake-injected path with `text_lookup_create`, assigns it to the generated `obs_module_lookup`,
  installs the hook, asserts the load worked, and destroys the lookup after the last consumer. The first-run tests
  inject the output-channel lookup.
- *Sentences*: no fallback noun is stitched into another sentence; each case has its own whole sentence. Counts are
  phrased without agreement ("Filters: %1"), since two plural forms do not fit Russian; directions cover up/down,
  left/right (crossfader) and turning (FX knobs). "Beta", the "Last move" text and the "%d%% · %s" readouts are
  whole-sentence keys with placeholders.
- *Coverage*: window and file-dialog titles, progress formats, the " ms" and " %" suffixes, the mode cards, the module
  name and description; en-US.ini grows within each step, not at the end.
- *Checks*: `check-locale-keys.cmake` reads multi-line calls, treats only `#` as a comment (as OBS does), and fails
  on a key built at run time it cannot see unless that key family is listed in the check. Layout: the fixed-width
  captions and buttons in the setup sheet and dialog move to layouts that size to their text; the SVG elides by
  measured width, not by character count. A marked-lookup test scans the dialog's widgets, tabs, headers, window
  titles and the generated SVG for untranslated English.
Not in this plan: translating log lines and the vendor API's texts (the Stream Deck plugin would need codes first; a
follow-up), README itself.
