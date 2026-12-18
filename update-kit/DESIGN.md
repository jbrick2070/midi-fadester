# Update check: one design for every app (agreed 2026-12-18)

**Not built yet.** Nobody has written or run any of this. It comes from reading the code of the three repos on 2026-12-18.

## What the owner decided

- Every app checks for a newer version by itself, **once a day, on by default**, with a switch that turns it off. The owner's model: Resolume, Topaz and OBS do this.
- The apps: **Playlister** (repo `obs-playlister`), **Midi Fadester** (`midi-fadester`), **Fadester for OBS** (`streamdeck-fadester`, including Marketplace installs: the plugin can't tell them apart), and **Fadester Companion only outside the stores**. The Microsoft Store edition (`Packaged` is true) and the Mac App Store edition (`Edition.current == .store`) never send the request and never show the switch: the stores update those copies, and their listings say the app makes no internet connection.
- agy (Gemini 4 Neon) reviews this design and the cards before any code; Claude Fable 5.2 QAs the plan. agy writes the code.

## Where each app keeps the switch and shows the line

| App | Switch | Kept in | Line shown |
|---|---|---|---|
| Playlister | OBS **Tools** menu, a checkable item, its own key `Update.ToolsCheckDaily` = `Playlister: check for updates once a day` (`obs_frontend_add_tools_menu_qaction`). Playlister has no plugin-wide settings window, and Properties belongs to one source. | `obs_module_config_path("update-check.json")`: OBS's own plugin settings folder, so R-PLAT-10 still holds. Keys `enabled`, `last_check`, `latest_seen`. | Properties: an info line placed **before** the version line (the version line and the Help rows stay last: R-LIST-6, `check-help-row`, `test-help-button`). Dock: a link line under the footer, hidden when empty. |
| Midi Fadester | Advanced tab of the settings dialog, a checkbox beside `mfdAdvDeskVideoCheck`, stored as `enabled` in its own file, like Playlister (its updater is a copy of Playlister's). | Its own file `obs_module_config_path("update-check.json")`, **not** `global.json`: `mfd_engine_save_global_config` goes through Export and sets `user_midi_layout_known`, which would end the scene-collection migration (B-04) on a fresh install (agy review, checked in the code). | Desk dock: a quiet label plus a link button (height 28 px or more, like the dock's other buttons), opened through `mfd_help_open_page_qt` so tests catch the click. Settings dialog: its own row, outside the one-banner chain (not under `stream_deck_companion_card_` or the Studio Mode note, which would hide it for weeks). |
| Fadester for OBS | Settings pages, a checkbox like `direct-open-obs` (`pressToOpenObs`, "missing means on"). | Stream Deck global settings through `GlobalSettingsStore.patch`. The first check waits until `settingsStore.isKnown()` (else from `onLateRead`), so a stored "off" is never missed. | Settings pages: a new element `#update-banner`, filled by one shared helper in both page families. Not `direct-top-status` (cleared on every OBS state) and not `#plugin-version` (its text is rewritten). Opened with `openUrl`. |
| Fadester Companion (outside the stores) | Its settings, Windows and Mac. Hidden in store editions. | Its own `update-check.json` beside `config.json` (Windows) and `panel-config.json` (Mac). Not inside them: Mac `Settings.integer` rejects numbers over 1,000,000 and `encoded()` drops unknown keys; a new `config.json` would change Windows' first-run test. | Windows: a link line in the footer, which becomes auto-height (it is fixed at 128/168 px now), above `suiteLink` so its order test holds. Mac: a wrapped line in the Setup tab or footer, not in the header beside `versionLabel` (no room). |

## The request (the same in every app)

- `GET https://api.github.com/repos/jbrick2070/<repo>/releases/latest`, HTTPS only, certificates always checked, no redirect followed in any app (every 3xx is an error; Playlister sets `max_redirects` = 0), no cookies kept or sent. Per stack: Playlister's `pl_fetch` code gets new options `accept` and `no_cookies` (`WINHTTP_DISABLE_COOKIES`; libcurl sends none by default), and Midi Fadester, which has no fetch code, gets a small new one cut from Playlister's with the Accept header and no cookies built in; Node `fetch(..., { redirect: "manual" })` and treat any 3xx as an error; .NET `AllowAutoRedirect = false`, `CookieContainer = null`; Swift `URLSessionConfiguration.ephemeral` with `httpShouldSetCookies = false` and a redirect delegate that refuses all redirects.
- Headers: `User-Agent: <product-id>/<own version>` (for example `obs-playlister/1.9.0`; GitHub refuses requests without one) and `Accept: application/vnd.github+json`. No cookies, no query string, no ID, no other data. GitHub sees the IP address, as with any web page.
- Time limits: 10 s to connect, 15 s for the whole request. Read at most 256 KiB of the reply; more is an error.
- From the reply read only:
  - `tag_name`: the plugin's version, `x.y.z` or `vx.y.z`. Anything else (prerelease suffix, four parts, missing) means "no line".
  - Companion only: the Companion version, from the first asset name matching `FadesterCompanion_<x.y.z>.0_` in `assets[].name`, because the tag is the Suite version, not the Companion's. One Companion number serves Windows and Mac (`components.companion.version`). No such asset: no line.
- `/releases/latest` never returns drafts or prereleases, so nothing else filters them.

## When it asks

- At most once in 24 hours. Keep `last_check` (Unix seconds, UTC) in the app's own settings. Ask when the switch is on and `now - last_check >= 86400`, or when `now < last_check` (the clock was set back).
- Moments that may start a check: the app has finished starting (OBS: `OBS_FRONTEND_EVENT_FINISHED_LOADING`; Stream Deck plugin: after connecting to Stream Deck; Companion: window shown), and the place that shows the line is opened. No timer of any kind: Midi Fadester's zero-timer audit forbids them, and none is needed.
- Write `last_check` = now when a request is started. When it ends with no HTTP status at all (name lookup, connect, TLS or timeout failure), rewrite it to `now - 86400 + 3600`, so the next moment at least an hour later asks again: a check that fires at sign-in before the network is up does not cost a day. Any HTTP status (200, 3xx, 403, 429, 5xx) keeps the full day. One test case per app.
- Keep `latest_seen` (the newest version read, `x.y.z`) too, so the line shows after a restart without a new request. A newer own version (after updating) hides the line at once, because the comparison is redone on every show.

## Comparing

- Three non-negative integers each side, compared in order. Newer only when strictly greater. Own version comes from the build (`PLUGIN_VERSION`, `manifest.json` `Version` without its fourth part, `components.companion.version`).
- A pure function with unit tests in each language: `1.9.0 < 1.10.0`, `1.9.0 == v1.9.0`, `2.0.0 > 1.99.99`, and rejects `1.9`, `1.9.0.1`, `1.9.0-rc1`, `v`, empty, `01.2.3` (leading zero: reject), numbers over 65535.

## What people see

- When a newer version is known and the switch is on: one quiet line, `Playlister 1.10.0 is out. Download` (product name, new version, then a link). The link always opens the fixed page `https://github.com/jbrick2070/<repo>/releases/latest`, never a URL from the reply.
- Nothing at all in every other case: switch off, no newer version, request failed, offline, rate-limited (HTTP 403/429), bad reply. Failures write one English line to the app's log and nothing on screen.
- The switch: `Check for updates once a day`, on by default. Turning it off sends nothing more and hides the line at once. Turning it on checks at the next moment above if 24 h have passed.
- Texts are locale keys in all 13 languages of each app. English: `Update.Available` = `%1 %2 is out.` (product, version), `Update.Download` = `Download`, `Update.CheckDaily` = `Check for updates once a day`. Apps whose locale format has another key style keep that style, with the same English.

## Starting and stopping

- Plugins register their own frontend callback for the check; they don't rely on the dock existing. Cancel and join on `OBS_FRONTEND_EVENT_EXIT`, before locale texts are freed.
- Companion: never in `--self-test`, preview or inert modes; on Windows cancel on a real close only (not when it hides to the tray); on Mac cancel in `applicationShouldTerminate` before it returns. The Mac store build leaves the network code out at compile time (`-DFADESTER_STORE`), as well as checking `Edition`.
- Fadester for OBS and Companion: no exit handling beyond what is listed above. The suite launcher already ends the plugin's process (`src/suite/launcher.ts`), and the 15 s limit and the switch abort a request. Windows Companion cancels on a real close without waiting; Mac Companion cancels the task (`updateTask?.cancel()`), with one session per check ended by `finishTasksAndInvalidate()`.

## Threads and shutdown

- The request never runs on a UI, graphics, audio or MIDI thread, and never under an app lock. Results reach the screen the way each app already moves data to its UI (Playlister: read by Properties when built and by the dock's 250 ms poll; Midi Fadester: its UI dispatcher; Stream Deck plugin: the settings-page state; Companion: `BeginInvoke` / main queue).
- The two OBS plugins use one design: libobs's own task queue (`util/task.h`, exported in OBS 33.0.0: `os_task_queue_create`, `os_task_queue_queue_task`, `os_task_queue_wait`, `os_task_queue_destroy`). The queue is created when the first check is due (none exists when nothing is due); one check is one queued task; at `OBS_FRONTEND_EVENT_EXIT` the plugin sets the fetch's stop flag, then calls `os_task_queue_destroy`, which runs the queued stop behind the task and joins, within 1 s. The switch is saved on the UI thread at the click; every save of `update-check.json` takes one save mutex, snapshots the state, then writes. Midi Fadester copies Playlister's `version.c`, `update-check.c`, `updater.c` and their tests with its own prefix, rather than a second design.
- Companion's `update-check.json` is written atomically (temp file, then replace; Mac `.atomic`), because an unreadable file loads as "on".

## Tests

- No test talks to the internet. Each app gets a seam (a function pointer or injected fetcher) that tests replace with a fake reply.
- Each app's tests show: switch off → no request; checked less than 24 h ago → no request; clock set back → request; newer tag → line; same or older → no line; error reply, 403, bad JSON, oversize, bad tag → no line and no crash; `latest_seen` shows the line after a restart without a request.

## Words that must change with it (each repo's cards name the exact lines)

- Requirement rows that forbid any cloud or network call now carry one exception: this check, described in one sentence, with the switch.
- Privacy texts and README lines that say the app "sends nothing" or "needs no internet" get one sentence: "Once a day <product> asks GitHub for the number of its newest version. Nothing else is sent; GitHub sees your IP address, as with any web page. Turn it off with **Check for updates once a day** in <place>."
- `docs/PRIVACY.md` in `streamdeck-fadester` is the page both stores link: it says the store editions never check, and the copies from Suite Setup and GitHub do, once a day.
- Store listing texts stay as they are: store editions never check.
- The full list, each with its own step in a card: Playlister R-ID-4, R-REM-5 (WinHTTP only; the check reuses Playlister's fetch code), R-BEH-1, R-LIST-6 (the line goes before the version line); Midi Fadester R-ID-5, R-PLAT-4 (WinHTTP on Windows, the system libcurl on macOS, as in Playlister), R-THR-1 (a fourth thread: the update worker), README line "Only Fadester Help needs the internet"; Fadester for OBS R-ID-6, VJster R-ID-5 and the VJster manifest description (they stay true: the check belongs to Fadester for OBS, not to VJster, and the cards say so in one sentence each), `docs/START-HERE.md`; Companion `tests/companion-suite-link.test.ts` (it bans HTTP code in the Windows panel: the new code goes in one new file that the test allows, and only that file).
- Each repo's release notes get the line under its next version: CHANGELOG.md, and in Midi Fadester docs/RELEASES.md.

## Facts the cards rely on

- The Windows Companion panel is compiled by the .NET Framework 4 `csc` with no app config, so TLS 1.2 is not on by default: the request sets `ServicePointManager.SecurityProtocol |= (SecurityProtocolType)3072` first. `System.Web.Extensions` is already referenced (`JavaScriptSerializer` reads the JSON).
- Release assets carry the Companion version: v1.8.4 has `FadesterCompanion_1.8.3.0_x64.msix`, v1.8.5 has `FadesterCompanion_1.8.4.0_x64.msix`.
- Tags: Playlister and Midi Fadester `x.y.z`; streamdeck-fadester `vx.y.z`.
- Elgato's plugin and submission guidelines (read 2026-12-18) have no rule on outbound requests; their privacy rules apply to collecting analytics or personal data, which this check doesn't do.
- Fadester for OBS from the Marketplace: GitHub can be ahead of the Marketplace (1.8.5 waits for Elgato until the new year), so such a user may see a line for a version the Marketplace doesn't have yet. The owner chose this.
- New plugin locale keys and any `tourbox/` change force a Companion version raise and new Store "What's new" texts at the next release (PUBLISHING.md).

- The three repository names are frozen: a renamed repo answers `releases/latest` with a redirect, which every shipped copy refuses, so it would never see an update again.
- Companion's version is read from the asset `FadesterCompanion_<x.y.z>.0_x64.msix`; `PUBLISHING.md` says so (streamdeck docs card), so the file keeps being attached.
- Midi Fadester's new fetch is tested against a loopback HTTP server like Playlister's `tests/test-fetch.c` (200 with a body, 302 refused, 403, a body over the cap, a hang ended by the stop in under 1 s, a timeout); the `https://` rule lives in the update-check code, not in the backends, so the loopback tests reach them.
- Rejected by the design review, with reasons in `reviews/fable-design-optimization.md`: ETag (a 304 is free only when authenticated), the redirect Location header or the Atom feed instead of the JSON reply, a shared C library across the two plugin repos, Qt Network in Midi Fadester (no Qt TLS backend in OBS).

## Not in these sprints

- Version raises and releases: done at the next release, by its own steps.
- Downloading or installing the update: the link opens the release page; the person installs it.
