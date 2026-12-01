# Building Midi Fadester from source

[Back to the README](../README.md).

You need Visual Studio 2022 Build Tools (MSVC 14.44 and the Windows 10.0.26100 SDK) and CMake 3.28 or newer. The first configure downloads the OBS 33.0.0 sources, the prebuilt OBS dependencies and Qt6 named in `buildspec.json`.

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64 --config RelWithDebInfo
ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure
```

The built plugin lands in `build_x64\rundir\RelWithDebInfo\midi-fadester\`; copy that folder into your OBS `plugins` folder.

- **Tests.** The `ctest` tests, Midi Fadester's and Visual Sidechain's, run in about 25 seconds without OBS or hardware (CI runs every one and fails on none found): the MIDI parser and queue, the smoother, pick-up, the crossfade curves, the T-bar state machine, the filter math, every UI sentence, the vendor API with a fake websocket, the controller-app presence contract and its expiry, a real Qt6 dialog and the Fadester Desk dock that render the thirteen screenshots in `docs/screenshots/`, Visual Sidechain's audio analysis, modulator, shader parser and Tape Deck, and repository hygiene (UTF-8 without BOM, no timers, every locale key present, every translation in step with the English file).
- **OBS's own words.** `check-obs-labels` holds every text that names an OBS menu or window to OBS 33's words in all 13 languages (`tests/fixtures/obs-labels.json`, from the suite's snapshot), and fails on English left in a translation.
- **Installer.** The Windows installer (`cmake/windows/resources/installer-Windows.iss.in`) needs Inno Setup 6.7 or later for its Windows 11 look; CI installs 6.7.1 and compiles it on every run, pull requests included. It never closes OBS: while OBS runs, setup and uninstall ask in a box with their own **Try again** and **Cancel** buttons (in setup's language), and a silent run (`/SILENT`, `/VERYSILENT`, the uninstaller as Windows' quiet uninstall) shows no box at all: it stops at once with a non-zero exit code, changes nothing, and logs `OBS-RUNNING` or `OBS-UNKNOWN` (setup) or `UNINSTALL-OBS-RUNNING` or `UNINSTALL-OBS-UNKNOWN` (uninstall); *unknown* means Windows could not say whether OBS runs, which counts as running. `check-installer-zh` holds the installer's language files: the byte order mark on the Chinese and Korean files, every Inno Setup message the installer can show in the Chinese and Korean page files (used when Inno Setup has no file of its own for that language), and its own messages in all 13 languages.
- **Live self-test.** `scripts\run-live-selftest.ps1` boots a dedicated portable OBS 33 with a loopMIDI port, throws the T-bar eight ways, checks GPU pixels through `GetSourceScreenshot`, and exits with zero leaks. [TESTING.md](../TESTING.md) explains the setup.
- **Formatting.** CI checks C and C++ with clang-format 17 and CMake with gersemi, using the repository's `.clang-format` and `.gersemirc`.
- **Design.** The MIDI input thread is lock-free and never calls OBS; the engine has no timers and runs on MIDI and OBS events. [PLAN.md](../PLAN.md) has the thread contract.
