# Design review of the update check (read-only; nothing edited, built or run)

The design is sound in its stack choices, timing rule and storage. Seven changes are worth making before agy codes; the first three matter most.

## Changes, ranked by gain

### 1. A failed check must not cost 24 hours (point 3; all apps)
- **Problem:** DESIGN stamps `last_check` "whatever its outcome". The Stream Deck plugin checks at connect and the Companion at start, and both can start at sign-in (`tourbox/panel/SignIn.cs:22`, `tourbox/macos/panel/Panel.swift:737`). A check that fires before the network is up fails, and the stamp silences it for a day; on a machine booted daily it may never succeed.
- **Change, DESIGN "When it asks", third bullet:** stamp `now` when the request starts, as today. When no HTTP status came back at all (name lookup, connect, TLS, timeout), rewrite the stamp to `now - 86400 + 3600`, so the next moment at least an hour later asks again. Any HTTP status, including 403 and 429, keeps the full day.
- **Cost:** no new key, no timer, the same due rule.
- **Cards:** Playlister S2 steps 5 and 6; Midi Fadester S8 steps 5 and 6; streamdeck S1 step 10, S3 step 11, S4 step 8. Each gets one test case.

### 2. One worker design for both OBS plugins, on libobs's own task queue (points 2 and 5)
- **Problem:** the two cards specify different designs for the same job.
  - Playlister S2 starts a parked thread at every OBS load, with `ask`, `checking` and `dirty` flags.
  - Midi Fadester S8 starts a raw `pthread` per check, with a "finished but not yet joined" state.
  - The types differ too (`uint32_t parts[3]` and 18 bytes, against `uint16_t` fields and 24 bytes).
- **A bug the Playlister version invites:** `pl_thread_join` calls `CancelSynchronousIo` every 100 ms (`src/providers/os-win.c:160-161`). That can abort the worker's own file save at exit, and S2 step 7 clears `dirty` before writing. A switch turned off just before quitting can be lost, and the check then asks again at the next start.
- **Change, DESIGN "Threads and shutdown":**
  - Both plugins create `os_task_queue_create()` when the first check is due; none exists when nothing is due.
  - One check is one queued task.
  - EXIT sets the fetch's stop, then calls `os_task_queue_destroy`, which drains and joins.
  - The switch is saved on the UI thread at the click.
- **Evidence:** `libobs/util/task.h` at OBS 33.0.0 exports the five `os_task_queue_*` functions. I read `task.c` only through a summarizing fetch: destroy queues a stop task behind the others and joins; the thread has the default stack. The lazy start has a precedent in the reaper (`src/providers/provider.c:237-245`).
- **Cards:**
  - Playlister S2 steps 2 to 4 and 7 to 10; `os_task_queue_wait` replaces `pl_updater_wait_idle_for_test`.
  - Midi Fadester S8 steps 2, 5, 7 and 10.
  - Midi Fadester S7 and S8 then copy Playlister's `version.c`, `update-check.c`, `updater.c` and their tests with the prefix changed, instead of a second design.
- **Sharing:** copying is right; a submodule across two repos for about 400 lines is not worth it.

### 3. Midi Fadester's new fetch is never run against a server (point 6)
- **Problem:** S7 says "only the refusals before any network call are tested", and step 3 puts the https-only refusal inside both backends. The ported asynchronous WinHTTP code (callbacks, handle closing, the stop) would ship without ever running in a test, and the libcurl file is compiled only on CI.
- **Change, S7:**
  - Move the `https://` rule out of the backends into `mfd-update-check.c`.
  - Port a cut of Playlister's loopback server, which is plain HTTP on 127.0.0.1 (`tests/test-fetch.c:19`, `:279-284`).
  - Cases: 200 with a body, 302 is an error, 403, a body over the cap, a hang ended by the stop in under 1 s, a timeout.

### 4. One redirect rule (point 1)
- **Problem:** Playlister S2 step 5 sets `max_redirects` = 5. The other four refuse every 3xx (`WINHTTP_DISABLE_REDIRECTS`, `redirect: "manual"`, `AllowAutoRedirect=false`, `completionHandler(nil)`).
- **Change:** Playlister S2 uses `max_redirects` = 0, and S1 adds a redirect-refused case on both backends. I did not check what 0 does in `fetch-winhttp.c:647`.
- **Consequence to write into DESIGN "Facts":** the three repo names are frozen. A renamed repo answers with a redirect (GitHub's documented behaviour, not re-read today), and every shipped copy would stop seeing updates for good.

### 5. Drop exit handling where the process simply ends (point 2)
- **Stream Deck plugin:** remove S1 step 14 (the `SIGTERM` and `SIGINT` listeners).
  - The launcher already kills the child (`src/suite/launcher.ts:193`) and the watchdog ends an orphan (`src/suite/launch-args.ts:25`).
  - No other signal handler exists in the child (`grep` finds only `launcher.ts:219-220`).
  - The listener changes how the process exits and buys nothing.
- **Windows Companion:** S3 step 14 keeps `Cancel()` and drops `updateTask.Wait(1000)`, which can stall the close for a second.
- **Mac Companion:** S4 drops the stored `UpdateFetcher` and its `cancel()`. `updateTask?.cancel()` is enough, with one session per check ended by `finishTasksAndInvalidate()`. This rests on standard URLSession behaviour, not checked here.
- **DESIGN:** in "Starting and stopping", the last bullet becomes "no exit handling; the 15 s limit and the switch abort the request". In "Threads and shutdown", "joined within 1 s" applies to the two OBS plugins only.

### 6. Atomic state file in the Companion (point 4)
- **Problem:** an unreadable `update-check.json` loads as "on". A torn write therefore turns a switched-off check back on.
- **Change:** S3 step 5 writes a temp file and then uses `File.Replace` or `File.Move`, as `config.json` already does (`FadesterTourBox.cs:1742`). S4 step 3 writes with `.atomic`.

### 7. Pin the asset name the Companion depends on (point 6)
- **Problem:** the Companion's version comes from the Store package's file name. If that file ever stops being attached, the line dies silently on Windows and Mac.
- **Change, S5:** one sentence at `PUBLISHING.md:157` saying the update check reads `FadesterCompanion_<x.y.z>.0_x64.msix`.

## Keep

| Point | Verdict and reason |
|---|---|
| 1. Request stack | **Playlister:** reuse `pl_fetch`; no new dependency (`CMakeLists.txt:23-31`). |
| | **Midi Fadester:** WinHTTP and the system libcurl. Qt Network is out: the OBS on this PC ships `Qt6Network.dll` but no Qt TLS backend. OBS's own `libcurl.dll` would make the whole plugin's loading depend on a private DLL (my judgment). |
| | **Node:** built-in `fetch`; there is no HTTP client in `src/` today, and the manifest pins Node 24. |
| | **.NET:** `HttpWebRequest` is in `System.dll`, already referenced (`tourbox/build.ps1:39`). `HttpClient` needs a new reference; `WebClient` cannot refuse redirects or cap the size. |
| | **Swift:** an ephemeral `URLSession`, as `ObsDiscovery.swift:20-22` already uses. |
| 3. Timing | Start plus "the place opens", once per 24 h, no timers: keep. Nothing fires mid-show, and the clock-back rule allows at most one extra request per jump. |
| | **ETag: no.** GitHub's best-practices page says a 304 is free only "while correctly authorized with an `Authorization` header". These requests are unauthenticated, at about four a day per machine against 60 an hour. |
| | Midi Fadester's 100 ms `curl_multi_poll` slices are fine for a 15 s request once a day. |
| 4. Storage | **Playlister:** own file; `src/` has no plugin-wide settings. |
| | **Midi Fadester:** own file; saving `global.json` sets `user_midi_layout_known` (`mfd-engine.c:10132-10138`). |
| | **Stream Deck:** global settings; only `global-store.ts:173` writes them. |
| | **Companion:** own file (`Model.swift:104` rejects large integers). |
| 4. Parsing | Full parse with each stack's built-in parser. |
| | The `releases/latest` Location header is lighter and fits "no redirects followed", but the Companion needs `assets[]`; two mechanisms are worse than one. |
| | The Atom feed lists prereleases and needs XML. |
| 5. Duplication | Five languages cannot share code; the same test table in each is right. |
| | The .NET 8 bridge cannot host the check: it is Windows-only (`FadesterCompanionBridge.csproj:4`) and runs only with controls on. |
| 6. Failure modes | **Stale line:** covered; the comparison is redone on every show. |
| | **Drafts and prereleases:** covered; all three workflows create drafts. |
| | **No asset yet:** cannot happen; assets are attached before a person publishes. |
| | **403 and 429:** silent, a full day. |
| | **Captive portal:** fails TLS, then retried after an hour under change 1. |
| | **Proxies:** a proxy that needs sign-in fails silently. I did not check Node's proxy behaviour. |

Not verified: how much stack the JSON parser needs for Playlister S2 test 9 (2,000 nested brackets on a 256 KB thread); the default stack in change 2 removes the question.

VERDICT: sound design, not yet optimal — make changes 1 to 3 before coding (the 24-hour lockout, one task-queue worker for both OBS plugins, a loopback test for Midi Fadester's fetch); 4 to 7 are small card edits.
