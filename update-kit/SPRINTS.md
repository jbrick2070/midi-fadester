# Midi Fadester: the fix round, the update check and release 1.9.0 (Sprints 1 to 11)

Where the code differs from the kit's DESIGN.md or from the checked review, the cards follow the code: Where DESIGN.md and this list disagree, this list wins. (1) DESIGN.md ("Each repo's CHANGELOG gets the line under its next version"): Midi Fadester has no CHANGELOG file; its release notes are `docs/RELEASES.md`, so the lines go under a new `## Unreleased` heading there, which Sprint 11 turns into the 1.9.0 heading. (2) DESIGN.md says Playlister's and Midi Fadester's `pl_fetch`-style code gets new options `accept` and `no_cookies`, and elsewhere tests "Midi Fadester's new fetch" against a loopback server: Midi Fadester has no fetch code to add options to, so Sprint 7 writes a small new one, cut from Playlister's, with the Accept header and no cookies built in, one call per request; the update check's files (`version.c`, update-check.c, updater.c and their tests) are copies of Playlister's with the `mfd_` prefix, as DESIGN says. (3) The request follows no redirect at all (any 3xx is an error), as the Node, .NET and Swift apps do. (4) The switch is stored as `enabled` in its own file, as DESIGN.md says (Playlister's updater, copied), no inverted flag; it reads off until the updater is opened, so test-ui-dialog opens the updater itself (Sprint 9). (5) OPT-9: `mfd_winmm_close` (in `src/midi`) cannot take an engine lock, and needs none: the engine only closes handles it took out with `midi_detach_handles_locked`, or after the tick is gone; so the detach and install take the new lock instead. (6) BUG-4: `mfd_blackout_tick` runs after the tick's unlock, so the tick takes the lock again to ask for the UI. (7) BUG-1's negative test cannot be made with REMOVE (it only deletes text): the check script gets SWAP_FROM / SWAP_TO. (8) Midi Fadester has only R-STD-1, not an R-STD-9, and R-STD-1 asks for no review: the review before each card commit is this plan's own (rules, "Review"), and the rules section says where this plan wins over R-STD-1. (9) `.gitignore` ignores everything not listed, `update-kit/` included: the kit PR must add `!/update-kit` (see "Before Round 1"). (10) Release: Sprint 11 prepares Midi Fadester 1.9.0 on `feat/update-check` (version, release notes, notes draft); there is no Arch or other packaging step: the repo has no `packaging/` folder and no PKGBUILD, and builds only for Windows and macOS (R-PLAT-1; CI's Ubuntu job is off). DESIGN.md's "Not in these sprints: Version raises and releases" does not hold for Midi Fadester: Sprint 11 raises the version. The section names below still say "Sprints 1 to 10" (the start prompt finds them by those names); they cover Sprint 11 too.

### Midi Fadester plan, Sprints 1 to 10 (agreed 2026-12-18)

**What the owner wants**
- First the six fixes from the checked review, in its order, each its own sprint, on `fix/fable-review`.
- Then the daily update check, on `feat/update-check`: a small HTTPS request once a day to GitHub, a switch on the settings window's Advanced tab, a quiet line with a Download button in the settings window and on the Fadester Desk dock.
- Then Midi Fadester 1.9.0: Sprint 11, the last card of Round 3, raises the version, turns `## Unreleased` into the 1.9.0 section and drafts the release notes, before the pull request leaves draft. agy makes no tag and no release: after the merge, on the owner's go, Claude tags 1.9.0 and publishes; then the Suite release follows.

**Nobody has built this.** The cards come from reading the code at commit `485bcc1`. Nothing in them has been compiled or run. You write the code and the tests.

**Who does what**
- agy (Gemini 4 Neon, in Antigravity) leads: writes the code and the tests from the cards, runs the checks, commits one card per commit, pushes each round's branch, opens its pull request as a draft at the first push, and never merges. Nobody else commits or pushes on these branches. Read this kit from GitHub main (the repo's update-kit folder, relative paths only).
- Two branches, one after the other: `fix/fable-review` (Round 1, Sprints 1 to 6, its own pull request) and `feat/update-check` (Rounds 2 and 3, Sprints 7 to 11, one pull request). `feat/update-check` is cut from `main` when the Round 1 pull request is merged, else from the tip of `fix/fable-review` (both add lines under the same `## Unreleased` heading, so they must not start apart).
- Claude Sonnet 5.5 reviews the staged diff before every card commit, read only (rules, "Review").
- Claude (Opus) merges green pull requests. Not agy. After the `feat/update-check` merge, on the owner's go, Claude tags `1.9.0` on `main` (the tag must equal `buildspec.json`'s version: `.github/workflows/push.yaml` `create-release` checks it), lets CI make the draft release with its files, adds the checksums to the notes Sprint 11 drafted, and publishes. The Suite release follows that.
- CI: a push of `fix/fable-review` or `feat/update-check` alone runs nothing (`push.yaml` runs only for `main`, `master`, `release/**` and tags). `pr-pull.yaml` runs when the pull request to `main` is opened (a draft too), and at every later push to its branch: check-format (clang-format 17.0.3 and gersemi on the changed files) and build-project (Windows build and ctest; macOS build and ctest on the owner's Mac mini runner, `fadester-mac`; the macOS AddressSanitizer ctest; the Ubuntu job is off). Its `paths-ignore: '**.md'` looks at the whole pull request, which always has code, so it runs. agy's PC builds and tests the Windows build only; the libcurl fetch (Sprint 7) is compiled and tested only by CI.

**Rounds.** In this order.
- Round 1 (`fix/fable-review`): Sprints 1 to 6. People see: OBS closes cleanly while the crossfader moves; pad lights no longer hold up the video thread; the first fader move no longer loads a filter on the video thread; a Visual Sidechain filter removal can no longer crash on a late audio buffer; Blackout lets its black source go at once.
- Round 2 (`feat/update-check`): Sprints 7 and 8. Nothing on screen yet: the request, its parser, its file and its task on libobs's task queue, all tested without the internet. Round 2 starts only after Playlister's update-check pull request is merged into obs-playlister's `main`: Sprints 7 and 8 copy its `src/core/version.c`, src/obs/update-check.c, src/obs/updater.c and their tests, read on GitHub. Check: `gh api repos/jbrick2070/obs-playlister/contents/src/obs/updater.c --silent` succeeds. If it doesn't, stop after Round 1 ("Before Round 2" 1 says where the WAITING line goes).
- Round 3 (`feat/update-check`): Sprints 9, 10 and 11. People see the switch, the line and the Download button, the docs say what is sent, and the branch is Midi Fadester 1.9.0, ready for Claude to merge, tag and publish.

**Every run starts here** (in the repo folder, on whatever branch the last run left). update-kit/RUN-LOG.md and update-kit/NEEDS-OWNER.md are tracked, on `main` and on both branches (the kit's pull request added them). A `git switch` in this plan to the branch you are already on (`git branch --show-current` prints it): leave it out and restore nothing, since RUN-LOG.md may hold uncommitted `BLOCKED`, `Baseline Round N:` or `CI red` lines that "Resuming" reads ("Resuming" 2 deals with the tree). Before a `git switch` that leaves the branch you are on: when `git status --porcelain` prints only ` M update-kit/RUN-LOG.md`, run `git restore update-kit/RUN-LOG.md` first (a branch is left only after its `Round N: log` commit or from a clean `main`, so the file then holds only RUNNING, WAITING and INFO notes, fine to lose; git refuses a switch that would overwrite them). When it prints anything else, switch nothing, write no file, give the list in your reply, and stop.
1. `git fetch origin`. Which part the run is in, first match wins:
   - All done: `gh pr list --repo jbrick2070/midi-fadester --head feat/update-check --state merged` lists the pull request, or it is ready and green (`gh pr view feat/update-check --repo jbrick2070/midi-fadester --json isDraft,state` says `"isDraft":false` and `"state":"OPEN"`, and `gh pr checks feat/update-check --repo jbrick2070/midi-fadester` exits 0). Nothing is left for you: say so in your reply (it waits for Claude's merge, or Claude's tag), write no file, and stop.
   - `git ls-remote --heads origin feat/update-check` or `git branch --list feat/update-check` prints the branch: the update-check part (Rounds 2 and 3). Do "Resuming" on `feat/update-check`.
   - `gh pr list --repo jbrick2070/midi-fadester --head fix/fable-review --state merged` lists the Round 1 pull request (its branch may be deleted after the merge): Round 1 is done. Do "Before Round 2".
   - `git ls-remote --heads origin fix/fable-review` or `git branch --list fix/fable-review` prints the branch: the fix part (Round 1). Do "Resuming" on `fix/fable-review`.
   - Else: do "Before Round 1".
2. Right after that section's `git switch`, append `RUNNING <UTC time, yyyy-MM-ddTHH:mmZ>` as a new last line of update-kit/RUN-LOG.md (`(Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mmZ')`; create the file if it is missing). Never write it while on `main`: `main` stays clean. Write it again, as a new line with the new time, at the start of every card and of every round-end step. It needs no commit of its own: it rides with the next commit. RUNNING lines are a log only: nothing reads them as a lock. Write every text file with `[IO.File]::WriteAllText` or `AppendAllText` and `(New-Object Text.UTF8Encoding $false)` (UTF-8 without a BOM); in Windows PowerShell 5.1 never `Out-File`, `Add-Content` or `Set-Content -Encoding utf8`, which write a BOM.

**Resuming** (the part's branch exists)
1. `git switch <branch>` (when it exists only on origin: `git switch --track origin/<branch>`); when `git branch --show-current` already prints `<branch>`, no switch and no restore.
2. A dirty tree (`git status --porcelain` prints anything besides update-kit/RUN-LOG.md): if every changed file is one that the next card (step 3) names in its steps or "New:" line, or a file under update-kit/, carry on with that card: run its fail-first tests (rules, "Building" 2) and log whether they are red or green now, finish any of its steps not done yet, then its card check (rules, "Testing" 2). A review file for that card already in update-kit/reviews/ counts only when `git diff --cached` is the diff it reviewed (the review file names no hash, so: when in doubt, review again). Otherwise stash nothing, change nothing, write the list of files in update-kit/NEEDS-OWNER.md, and stop.
3. What is done: `git log --oneline origin/main..HEAD` lists the `Sprint N:` commits made so far (on `feat/update-check` cut from `fix/fable-review` it also lists Sprints 1 to 6: only 7 to 11 count there); a round's round-end steps are done when its `Round N: log` commit is on the branch (`git log --format=%s origin/main..HEAD | Select-String -Pattern '^Round N: log$'`), not when RUN-LOG.md on disk has a `Round N:` line (that line may be written but not yet committed: then do "One round" 5 to 7); `git ls-remote --heads origin <branch>` shows whether the branch was pushed, and `gh pr list --repo jbrick2070/midi-fadester --head <branch> --state all` whether its pull request exists and its state.
4. First: a line starting `BLOCKED Sprint N` in RUN-LOG.md for a card of the round you are in (a round with no `Round N: log` commit yet): stop. Tell the owner in your reply what the line says; retry nothing, and the card does not count as done. (A `BLOCKED` line of a round whose `Round N: log` is committed belongs to a finished round: Claude picks it up after the pull request, and that card is never the missing one below.) Then the first thing missing decides, in this order: on `fix/fable-review` with no `Sprint` commit yet and no line starting `Baseline Round 1:` in RUN-LOG.md, do "Before Round 1" 2 to 5 first; on `feat/update-check` with no `Sprint 7:` commit yet and no line starting `Baseline Round 2:`, do "Before Round 2" 3 first; a card of the round not committed (do it); the round's last card committed but no `Round N: log` commit (do "One round" steps 3 to 7, keeping a `Round N:` entry already on disk); `Round N: log` committed but `git rev-parse HEAD` differs from `git rev-parse origin/<branch>` or no pull request (do "Pushing" from step 1); pushed but the checks not yet green (do "Pushing" from step 4; the count of red runs so far is the number of `CI red` lines for this round in RUN-LOG.md). On `fix/fable-review`: Round 1 green and its pull request still a draft: `gh pr ready fix/fable-review --repo jbrick2070/midi-fadester`; Round 1 green and its pull request ready: go to "Before Round 2". On `feat/update-check`: Round 2 green and Sprint 9 not committed (start Round 3); Round 3 green and the pull request still a draft (do "Pushing" 6).
5. Log in RUN-LOG.md what you found and where you carry on (INFO).

**Before Round 1** (no branch yet)
1. `git switch main`. If `git status --porcelain` prints anything on `main`, or `git pull --ff-only` then fails: change nothing, write no file (none on `main`), say so in your reply, and stop. Then `git switch -c fix/fable-review`.
2. `.gitignore` on `main` has the line `!/update-kit` (the kit's pull request, made by Claude before the run, adds it; `.gitignore` ignores everything it doesn't list): `Select-String -Path .gitignore -Pattern '^!/update-kit$'` prints it, and `git check-ignore -v update-kit/SPRINTS.md` prints nothing. If not, write that in update-kit/NEEDS-OWNER.md and stop.
3. Run the round check (rules, "Testing" 3) once on the branch, untouched but for the RUNNING line in update-kit/RUN-LOG.md (allowed: the formatter lines take only code and CMake files, and the byte check passes a file written without a BOM), and note what already fails. Those failures are not yours to chase. (On the untouched branch `$cf` and `$gf` are empty, so the formatter lines skip.)
4. CI checks every changed file whole, so check the existing files the cards change before you change them: `uvx --quiet --from clang-format==17.0.3 clang-format --dry-run -Werror src/obs/mfd-tbar.cpp src/obs/mfd-engine.c src/obs/mfd-engine.h src/obs/mfd-layer-filter.c src/obs/mfd-vendor-api.c src/obs/mfd-blackout.c src/obs/mfd-blackout.h src/core/filter-math.c src/core/mixer-math.c src/core/smoother.c src/core/takeover.c src/core/tbar-logic.c src/vs/obs/audio-tap.c src/vs/obs/audio-tap.h src/vs/obs/shader-filter.c src/plugin-main.c src/ui/mfd-settings-dialog.cpp src/ui/mfd-desk-dock.cpp tests/test-vendor-api.c tests/test-shader-syntax.c tests/test-ui-dialog.cpp` and `uvx --quiet --from gersemi==0.21.0 gersemi --check CMakeLists.txt tests/CMakeLists.txt tests/check-tbar-wiring.cmake`. Note each file that already fails. When a card changes such a file, format the whole file in that card's commit and say so in its commit message. This PC also has clang-format 19.1.5 and gersemi 0.29.2 on its PATH: never use those, they format differently from CI.
5. Write the notes of steps 3 and 4 in update-kit/RUN-LOG.md in one line starting `Baseline Round 1:` (or `Baseline Round 1: all pass`). That line marks "Before Round 1" as finished.

**Before Round 2** (Round 1 green and its pull request ready, or merged)
1. The Playlister check under "Rounds" passes; if not: when `fix/fable-review` still exists, `git switch fix/fable-review`, append `WAITING Round 2 waits for Playlister's update check` to update-kit/RUN-LOG.md there and leave it uncommitted (the next run's Resuming allows it); when the branch is gone after its merge, write nothing (no file on `main`), say in your reply that Round 2 waits for Playlister's update check, and stop.
2. Each `git switch` below follows the restore rule under "Every run starts here". `gh pr view fix/fable-review --repo jbrick2070/midi-fadester --json state` says `MERGED`: `git switch main`; if `git status --porcelain` then prints anything, or `git pull --ff-only` fails, change nothing, write no file, say so in your reply, and stop; then `git switch -c feat/update-check`. Otherwise `git switch fix/fable-review` and `git switch -c feat/update-check` from its tip, and log that (INFO).
3. Run the round check once on the untouched branch and note what already fails, as "Before Round 1" 3, then write it in update-kit/RUN-LOG.md in one line starting `Baseline Round 2:` (or `Baseline Round 2: all pass`). That line marks "Before Round 2" as finished.

**One round, step by step**
1. Log the commit you start from (`git rev-parse HEAD`) in RUN-LOG.md (INFO).
2. Do the cards in order. For each card: write the tests the card says must fail first, run them and see them fail, log the failing line (rules, "Testing" 1); then do the steps; stage everything (`git add -A`); run the card check (rules, "Testing" 2); have the staged diff reviewed (rules, "Review"); fix what is real; stage again (`git add -A`); run the card check again; commit (rules, "Building" 1). One commit per card.
3. After the round's last card, run the round check (rules, "Testing" 3).
4. Write the round's entry in update-kit/RUN-LOG.md, starting with a line `Round N: <UTC time>`: what changed, what the reviews found, what you did differently from a card and why, what is blocked.
5. `git add update-kit`; `git diff --cached --name-only` must list only files under update-kit/; commit `Round N: log`. No review for this commit: it holds only the run's own files, no code (rules, "Building" 1, which also names the one other unreviewed kind, a blocked card's revert).
6. Push and watch CI (rules, "Pushing"). Fix a red CI in new commits, each with its own review; for each red run append `CI red N: <run id> <what failed>` (N counts this round's red runs) to RUN-LOG.md. What CI must show, beyond green: Round 1, the macOS AddressSanitizer job green (Sprints 2 and 4 change locking and teardown); Round 2, the macOS jobs ran `test-fetch` and `test-updater` on the libcurl file and passed (read their log), and the AddressSanitizer job is green (Sprint 8's close); Round 3, check-format green and the Windows and macOS ctest runs green, `check-locale-keys`, `check-locale-files` and `check-manifest` (the 1.9.0 version and README) included; when Sprint 11 is BLOCKED or not done, `check-manifest` green at 1.8.0 counts as green. Anything else is a red run.
7. Tell the owner in two or three plain sentences what people will now see, what the reviews and CI said, and what you skipped. Round 1 green: mark its pull request ready (`gh pr ready fix/fable-review --repo jbrick2070/midi-fadester`), then "Before Round 2". Round 2 green: go straight on to Round 3. Round 3 green: "Pushing" 6, then stop.

**If a step doesn't fit the code,** the card's "Done when" still decides. Reach it the smallest way and log what you did differently.

**If a card is blocked,** try its "If something doesn't fit" version first. That counts as finished. If that fails too, undo it. A card that was never committed: `git restore --staged --worktree -- <the existing files it changed>`, then for the new files its steps made (its "New:" line names them by path), `git rm -f --ignore-unmatch -- <those files>` (staged ones) and `Remove-Item` on any that are left. `git status --porcelain` must then list only paths under update-kit/ (its review file may stay); if not, write the list in update-kit/NEEDS-OWNER.md and stop. A card that was committed: `git revert --no-edit <its commit>` (rules, "Building" 1). Then append `BLOCKED Sprint N: <reason>` to update-kit/RUN-LOG.md (it rides with the next commit) and finish the round with the cards that don't need it. Sprints 3, 4 and 5 need Sprint 2 (they add rules to its check script); Sprint 5's steps 11a and 11b need Sprint 4. Sprint 8 needs 7, Sprint 9 needs 8, Sprint 10 needs 9, Sprint 11 needs 7 to 10 (any of them BLOCKED: Sprint 11 is not done; log `BLOCKED Sprint 11: Sprint N is blocked`). If a round still fails its review or its check, push nothing. Claude (Opus) picks blocked cards up after the pull request.

**What nobody has tested yet.** OBS closing while a real controller moves, real APC40 mkII lights, a real request to GitHub from OBS on Windows and on a Mac, the line and the button in a real OBS window. Never write in a log, a card, a commit, a pull request or the docs that any of it was tried in OBS, with a controller, or on a Mac or a PC. Say what ctest and CI checked.

### Midi Fadester rules, Sprints 1 to 10

**The kit** is update-kit/ in the repo, on `main` since its pull request. update-kit/SPRINTS.md and update-kit/DESIGN.md are the plan: don't change them. Your run files go there: update-kit/RUN-LOG.md, update-kit/reviews/sprint-N.md, update-kit/NEEDS-OWNER.md (these two are tracked, on `main` too), and Sprint 11's update-kit/release-1.9.0/notes.md. They ride along with the next commit: a card's review file with that card, the `RUNNING`, `WAITING`, `INFO` and `BLOCKED` lines on a branch with whatever comes next, and the round's entry with its `Round N: log` commit.

The repo's rule files are `PLAN.md` and `REQUIREMENTS.md` (no AGENTS.md); the working rules are `REQUIREMENTS.md` R-STD-1. For these sprints, the owner has agreed that the plan above and these rules win over them on these points only:
- "Plan first and wait for operator approval": these cards are the approved plan. Don't ask again.
- "Maximum one git push attempt per cycle; verify HEAD == origin/main": one push attempt per round (and per CI fix), to the round's branch, and the check after it is HEAD == origin/<branch> ("Pushing" 2). If a push fails, write the PowerShell commands for the owner in update-kit/NEEDS-OWNER.md and stop.
- Nobody pushes to `main`, force-pushes, tags or releases; Claude (Opus) merges.
- R-STD-1 has no review rule: the review in "Review" is added by this plan, before every card commit.
- Rows the plan changes later are waived until the card that changes them: R-ID-5 ("Zero cloud services ... zero telemetry": Sprints 7 to 9 add the daily request), R-PLAT-4 (the libraries: Sprint 7 adds WinHTTP and libcurl) and R-THR-1 (the three-thread contract: Sprint 8 adds the update check's thread) until Sprint 10 rewrites them; R-MIDI-2 (it promises a 2-second rescan; the code has none, PLAN.md D-13 removed the timers) and R-I18N-3 (one and many texts; PLAN.md keeps counts without agreement) until Sprint 10 corrects them. A review finding that only says the diff breaks one of these rows before Sprint 10 is not a bug.
- The version: R-STD-1 doesn't name it, and "Building" 4 forbids changing it, except in Sprint 11, which raises it to 1.9.0. Nobody tags or releases: Claude does that after the merge.

Everything else in R-STD-1 still applies in full: UTF-8 without BOM, no 0-byte files, the banned placeholder word (d-u-m-m-y) never used, clang-format and gersemi, the full ctest after every change. No `--no-verify`, no history rewrite, no version raise but Sprint 11's, no tag, no release, no store listing touched.

**Building**
1. Four kinds of commit, and no others. A card: `Sprint N: <card title>` with a second paragraph `QA: Claude Sonnet 5.5 reviewed the staged diff: <what it found, what you fixed>.`, reviewed. A fix after a red CI: `Sprint N fix: <what>`, reviewed like a card (its review file is named for "N-fix-1" and so on, see "Review"). A round's log: `Round N: log`, only update-kit/ files, no review. A blocked card's undo, when it was committed: `git revert --no-edit <its commit>`, git's own message, no review (it only takes back a reviewed commit; the reason goes in its `BLOCKED Sprint N:` line). After fixing review findings, stage again (`git add -A`) before the commit.
2. A test a card says must fail before a step: write that test first, run it and see it red, log the failing line, then do the steps in order. If it passes already, log that and keep the test.
3. No timer and no sleep in `src/` (the zero-timer audit in `tests/test-shader-syntax.c`, over every `src/*.c`, `*.cpp`, `*.h`, `*.hpp`): never any of its `forbidden_tokens`, exactly `150 ms`, `QTimer`, `QBasicTimer`, `startTimer`, `SetTimer`, `sleep_for`, `Sleep(`, and after Sprint 5 never `os_sleep_ms(`, `wait_until(` or `wait_for(` beyond its allow-list. Not even in a comment or a string. Its one exception: text inside an `#ifdef MFD_ENABLE_SELF_TEST` block is not read.
4. Never change: the saved formats (global.json, the profiles), the obs-websocket requests and events, `.github/workflows`, the version in `buildspec.json`, any README "current release" line (Sprint 11 is the one card that changes the last two). If a card seems to need one, the card is blocked.
5. Every user-visible text is a locale key in all 13 files of `data/locale`, and the English in `mfdText("Key", "English")` equals `data/locale/en-US.ini` (check-locale-keys checks it).
6. Formatting: every C/C++ file changed or added anywhere in the repo, `src/` and `tests/` (fixtures included), and every CMake file and CMake script: CI's check-format checks every changed `*.c`, `*.h`, `*.cpp`, `*.hpp`, `*.m`, `*.mm` and every changed CMake file, whole. The card check runs the formatters ("Testing" 2).
7. Log levels. In RUN-LOG.md each line starts with its level, except the marker lines the resume reads, which start with their own word (`RUNNING <time>`, `Baseline Round N: <notes>`, `Round N: <time>`, `CI red N: <run id> <what failed>`): `INFO` (what was done, the start commit, where a resumed run carries on), `WARN` (a file that already failed a formatter, a test that failed once and passed alone, a step done differently from its card), `WAITING` (Round 2 waits for Playlister), `BLOCKED` (`BLOCKED Sprint N: <reason>`, a card that can't be done); NEEDS-OWNER.md holds what only the owner can fix. In the code: `obs_log(LOG_INFO, ...)` for `update check: asking GitHub for the newest version` and `update check: the newest version is <x.y.z>`; `LOG_WARNING` for every other `update check:` line (no answer, failed, no usable version, refused a URL, could not write, could not start, could not queue). Sprint 5's Visual Sidechain line is `LOG_WARNING`.
8. Files that are CRLF in git: none (`git ls-files --eol | Select-String 'i/crlf'` prints nothing at `485bcc1`). Every new and changed file is LF in git.

**Testing** (PowerShell, in the repo folder)
1. Fail first: see "Building" 2. For a bug a review finds, write the test first too.
2. Card check, after each card and again after a review fix:
   - `cmake --build --preset windows-x64 --config RelWithDebInfo`
   - the card's own tests (its "Run" line), then the full `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure --no-tests=error` (R-STD-1)
   - `$cf = @(git diff --name-only --diff-filter=ACM origin/main -- '*.c' '*.h' '*.cpp' '*.hpp' '*.m' '*.mm') + @(git diff --cached --name-only --diff-filter=ACM -- '*.c' '*.h' '*.cpp' '*.hpp' '*.m' '*.mm') | Sort-Object -Unique`
   - `$gf = @(git diff --name-only --diff-filter=ACM origin/main -- '*.cmake' '*CMakeLists.txt') + @(git diff --cached --name-only --diff-filter=ACM -- '*.cmake' '*CMakeLists.txt') | Sort-Object -Unique`
   - `if ($cf) { uvx --quiet --from clang-format==17.0.3 clang-format --dry-run -Werror $cf }`
   - `if ($gf) { uvx --quiet --from gersemi==0.21.0 gersemi --check $gf }` (an empty list skips the formatter: without files clang-format would wait for input)
   - Fix formatting with the same commands, `-i` in place of `--dry-run -Werror` and `--check`, then `git add -A`.
   - No banned word in the staged diff: `git diff --cached -U0 | Select-String -Pattern ('^\+.*' + 'd' + 'ummy')` prints nothing (added lines only) (the word is built from two parts so this file doesn't hold it); and the byte check of "Testing" 3 prints nothing.
3. Round check, after a round's last card: `cmake --preset windows-x64`, then `cmake --build --preset windows-x64 --config RelWithDebInfo --clean-first`, the full ctest, the two formatter lines of the card check, the CRLF line ("Building" 8), and this byte check, which must print nothing: `git diff --name-only --diff-filter=AM origin/main | Where-Object { Test-Path $_ } | ForEach-Object { $b = [IO.File]::ReadAllBytes((Resolve-Path $_).Path); if ($b.Length -eq 0 -or ($b.Length -ge 3 -and $b[0] -eq 0xEF -and $b[1] -eq 0xBB -and $b[2] -eq 0xBF)) { "BAD: $_" } }`
4. `test-ui-dialog` draws real Qt widgets and is the slowest; `test-fetch` gives a loopback connection 5 s. A test that fails once with nothing else running may be run again alone, at most twice (`ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure --rerun-failed`); log every rerun by name (WARN). If it fails again, it is real: fix it.
5. The test count in `TESTING.md` ("the table lists 15 of Midi Fadester's N tests") is what `ctest --preset windows-x64 -C RelWithDebInfo -N` lists, minus the tests whose names start with `vs-`. The cards give the number expected after each one; the listing decides.
6. The macOS code (the libcurl fetch in Sprint 7) is only built and tested by CI's macOS jobs: read their logs after the push ("One round" 6).

**Review** (each card and each CI fix, before its commit). R-STD-1 asks for no review; this one is the plan's. Stage everything with `git add -A`, then, with `$n` the sprint number (a fix after CI: `"$n-fix-1"` and so on) and `$ids` the requirement IDs the card touches (Sprints 1 to 4 and 6: `R-THR-1, R-STD-1`; Sprint 5: `R-THR-1, R-TST-1, R-STD-1`; Sprint 7: `R-ID-5, R-PLAT-4, R-TST-1, R-STD-1`; Sprint 8: `R-ID-5, R-THR-1, R-STD-1`; Sprint 9: `R-ID-5, R-I18N-1, R-I18N-2, R-STD-1`; Sprint 10: `R-ID-5, R-PLAT-4, R-THR-1, R-MIDI-2, R-I18N-3, R-STD-1`; Sprint 11: `R-STD-1`). You read REQUIREMENTS.md's R-STD rows and the rows a card's "Read first" names; the reviewer reads every row in `$ids` itself. The prompt gives the diff, the documents, the IDs and the rows waived until Sprint 10, and none of your conclusions.

```powershell
$n = 1; $ids = "R-THR-1, R-STD-1"; [Console]::OutputEncoding = [Text.Encoding]::UTF8
New-Item -ItemType Directory -Force update-kit\reviews | Out-Null
$out = "Review git diff --cached in this repo, read only, against REQUIREMENTS.md and PLAN.md (and update-kit/SPRINTS.md, Sprint $n, and update-kit/DESIGN.md, which win where they differ) for correctness, requirement coverage, threading, locking and ownership mistakes, and the R-STD-1 rules. The step claims: $ids. Read those rows of REQUIREMENTS.md. Until Sprint 10, R-ID-5, R-PLAT-4, R-THR-1, R-MIDI-2 and R-I18N-3 are waived where the plan changes them (update-kit/SPRINTS.md, the rules' override list): a diff that only differs from those rows is not a bug. Report real bugs, with file, line and how each one fails. No style points. End with a line that starts with VERDICT." | claude -p --model claude-sonnet-5-5 --permission-mode plan --allowedTools "Bash(git diff:*),Bash(git show:*),Bash(git log:*),Read,Grep,Glob"
[IO.File]::WriteAllText((Join-Path (Resolve-Path update-kit\reviews).Path "sprint-$n.md"), (($out -join "`n") + "`n"), (New-Object Text.UTF8Encoding $false))
```

It takes up to 15 minutes. If the command fails (no model, no sign-in), write that in update-kit/NEEDS-OWNER.md and stop: never commit a card without its review. Check each finding in the code. Fix the real ones (with a test where one can show it), stage again (`git add -A`), run the card check again, and log what you left and why. The review file is staged with the card.

**Pushing** (after a round passed its check). `<branch>` is `fix/fable-review` in Round 1, `feat/update-check` in Rounds 2 and 3.
1. First push of a branch: `git push -u origin <branch>`; later: `git push origin <branch>`. One attempt.
2. After every push (R-STD-1): `git fetch origin`; `git rev-parse HEAD` must equal `git rev-parse origin/<branch>`; and the byte check of "Testing" 3 (no 0-byte file, no BOM, over every file changed against `origin/main`) prints nothing. If either fails, write it in update-kit/NEEDS-OWNER.md and stop.
3. First push of a branch only: Round 1 `gh pr create --repo jbrick2070/midi-fadester --draft --base main --head fix/fable-review --title "Midi Fadester: fixes from the code review" --body "Sprints 1 to 6 of update-kit/SPRINTS.md. Checked by ctest and CI. Nobody has tried this in OBS or with a controller yet."`; Round 2 `gh pr create --repo jbrick2070/midi-fadester --draft --base main --head feat/update-check --title "Midi Fadester: check for updates once a day" --body "Sprints 7 to 11 of update-kit/SPRINTS.md (Sprint 11: version 1.9.0, no tag). Checked by ctest and CI. Nobody has tried this in OBS yet."`
4. Watch the checks, at most 45 minutes (`--watch` alone never returns while the Mac mini runner `fadester-mac` is off). Round 1:
   ```powershell
   $j = Start-Job { gh pr checks fix/fable-review --repo jbrick2070/midi-fadester --watch; "EXIT $LASTEXITCODE" }
   if (-not (Wait-Job $j -Timeout 2700)) { Stop-Job $j; Remove-Job $j -Force; "TIMEOUT" } else { Receive-Job $j; Remove-Job $j }
   ```
   Rounds 2 and 3:
   ```powershell
   $j = Start-Job { gh pr checks feat/update-check --repo jbrick2070/midi-fadester --watch; "EXIT $LASTEXITCODE" }
   if (-not (Wait-Job $j -Timeout 2700)) { Stop-Job $j; Remove-Job $j -Force; "TIMEOUT" } else { Receive-Job $j; Remove-Job $j }
   ```
   `TIMEOUT`: write in update-kit/NEEDS-OWNER.md which checks were still queued or running (`gh pr checks <branch> --repo jbrick2070/midi-fadester`), and stop. `EXIT 0`: green. Any other `EXIT`: red ("Pushing" 5). Right after a push or `gh pr create` it can end at once with "no checks reported"; then wait 30 s and run the block again, up to three times, before you treat it as a stop.
5. Red: append `CI red N: <run id> <what failed>` to RUN-LOG.md ("One round" 6), `gh run view <run id> --repo jbrick2070/midi-fadester --log-failed`, fix, review, card check, push again. After the third red run of the same round (`CI red 3`), stop and write what fails in update-kit/NEEDS-OWNER.md.
6. Round 3, when green. Sprint 11 committed: `gh pr edit feat/update-check --repo jbrick2070/midi-fadester --title "Midi Fadester 1.9.0: check for updates once a day, and six fixes"` ("six" follows Sprint 11's fix-count rule: with a BLOCKED Round 1 card, the number that went in, as a word), then `gh pr ready feat/update-check --repo jbrick2070/midi-fadester`. Sprint 11 BLOCKED or not done (`check-manifest` green at 1.8.0 counts as green): keep the Round 2 title and run only `gh pr ready feat/update-check --repo jbrick2070/midi-fadester`. Then stop: Claude merges, and tags and publishes on the owner's go.

**Never skip:** the review before each card commit, the card check before each commit, the round check before each push, the after-push check, a green CI run before the next round and before marking a pull request ready, the zero-timer audit, check-locale-keys and check-locale-files.

#### Sprint 1: the T-bar stops reading OBS's main window off OBS's thread (BUG-1)

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** OBS closes cleanly when a crossfader move arrives while it shuts down; before, the video thread could post to a main window that was already gone.

**Needs first:** nothing.

**Read first**
- `src/obs/mfd-tbar.cpp` `mfd_tbar_driver_apply`: its end reads `g_main_win` and posts to it with `QMetaObject::invokeMethod` from the video tick.
- `src/obs/mfd-tbar.cpp` `mfd_tbar_is_studio_mode_active`: reads `g_main_win` on any thread; its only caller is `mfd_tbar_driver_apply`.
- `src/obs/mfd-tbar.cpp` `post_refusal_hand_off` and `request_slider_reresolve`: the pattern to copy (post to `QCoreApplication::instance()`, return early on `!g_tbar_receiver`). Both also post from the video tick, and their queued lambdas call `refresh_studio_mode_state_on_ui_thread` (which calls `obs_frontend_get_main_window` and `obs_frontend_preview_program_mode_active`) or `midi_throw_left_to_operator_on_ui_thread`: after EXIT those frontend calls run on a main window that is gone, so they get the same guard (steps 12a and 12b).
- `src/obs/mfd-tbar.cpp` `on_tbar_frontend_event` (the `OBS_FRONTEND_EVENT_EXIT` case), `mfd_tbar_init`, `mfd_tbar_shutdown`.
- `tests/check-tbar-wiring.cmake`: `function_body`, `require_in_order`, the `_drv` block, the `_events` checks.
- `tests/CMakeLists.txt`: the `check-tbar-wiring` test and its foreach of `check-tbar-wiring-catches-<name>` cases; `tests/expect-failure.cmake`.

**Know this first**
- `g_main_win` is a `QPointer<QWidget>`: safe to read only on OBS's thread. At OBS 33's exit the main window is deleted before modules unload, and the tick keeps running until `mfd_engine_shutdown`.
- The application object lives until the process ends, but `g_tbar_receiver` lives until unload, so it can't tell "after EXIT" apart: that needs a new flag.
- The same-thread branch stays (an obs-websocket T-bar request can run on OBS's thread); it now compares against the application's thread.

**Steps**
1. `tests/check-tbar-wiring.cmake`: after the `REMOVE` block, add two optional inputs: when `SWAP_FROM` is defined and not empty, `string(REPLACE "${SWAP_FROM}" "${SWAP_TO}" _src "${_src}")`. Add them to the header comment's "Run with" line.
2. `tests/check-tbar-wiring.cmake`, right after the `require_in_order("the look again" "${_drv}" ...)` call: if `_drv` contains `g_main_win` (`string(FIND)`), append the fault `\n  mfd_tbar_driver_apply reads g_main_win off OBS's thread`. Then `function_body("bool mfd_tbar_is_studio_mode_active(void)" _studio)`; if it is empty append `\n  mfd_tbar_is_studio_mode_active is missing`; if it contains `g_main_win` append `\n  mfd_tbar_is_studio_mode_active reads g_main_win off OBS's thread`.
3. `tests/check-tbar-wiring.cmake`, after `function_body("static void on_tbar_frontend_event(enum obs_frontend_event event, void *unused)" _events)` and its three `require_in_order` calls, before `function_body("static void tbar_ops_call(...)" _call)` (`_events` is empty before that line; `_drv`, `_refused` and `_rr` are already set above it): `require_in_order("the T-bar's exit guard" "${_drv}" "QCoreApplication *app = QCoreApplication::instance();" "if (!app || g_tbar_after_exit.load(std::memory_order_acquire)) {" "if (QThread::currentThread() == app->thread()) {" "if (!g_tbar_receiver || g_tbar_after_exit.load(std::memory_order_acquire)) {" "Qt::QueuedConnection")` and `require_in_order("the T-bar's exit guard" "${_events}" "if (event == OBS_FRONTEND_EVENT_EXIT) {" "g_tbar_after_exit.store(true, std::memory_order_release);" "g_tbar_desk.close();")`, `require_in_order("the T-bar's exit guard" "${_refused}" "if (g_tbar_after_exit.load(std::memory_order_acquire)) {" "QMetaObject::invokeMethod(" "if (!g_tbar_receiver) {" "if (g_tbar_after_exit.load(std::memory_order_acquire)) {")` and the same for `${_rr}`. The existing "the refused throw" and "the look again" checks stay as they are: steps 12a and 12b add lines and change none of the lines they look for.
4. `tests/CMakeLists.txt`: add `"after-exit|g_tbar_after_exit.store(true, std::memory_order_release)|the T-bar's exit guard"` to the foreach list (no `;` in it: the list splits on it).
5. `tests/CMakeLists.txt`, after that foreach: a new `add_test(NAME check-tbar-wiring-catches-main-win-on-tick ...)` written like the foreach's, with `"-DSCRIPT_ARGS=-DSOURCE=${CMAKE_SOURCE_DIR}/src/obs/mfd-tbar.cpp|||-DSWAP_FROM=QThread::currentThread() == app->thread()|||-DSWAP_TO=QThread::currentThread() == g_main_win.data()->thread()"` and `"-DEXPECT=reads g_main_win off OBS's thread"`.
6. Build and run `ctest ... -R "^check-tbar-wiring$"`: it must fail with "mfd_tbar_driver_apply reads g_main_win off OBS's thread". Log that it did.
7. `src/obs/mfd-tbar.cpp`: below `g_studio_mode_active`, add `static std::atomic<bool> g_tbar_after_exit{false};` with the comment "OBS's EXIT has run: nothing more is posted to OBS's thread".
8. `src/obs/mfd-tbar.cpp` `mfd_tbar_init`: add `g_tbar_after_exit.store(false, std::memory_order_release);` next to the other stores.
9. `src/obs/mfd-tbar.cpp` `on_tbar_frontend_event`: inside `if (event == OBS_FRONTEND_EVENT_EXIT) {`, before `g_tbar_desk.close();`, add `g_tbar_after_exit.store(true, std::memory_order_release);`.
10. `src/obs/mfd-tbar.cpp` `mfd_tbar_is_studio_mode_active`: replace `QWidget *main_win = g_main_win.data();` and its `if` with `QCoreApplication *app = QCoreApplication::instance();` and `if (app && QThread::currentThread() == app->thread()) {`. The body inside the `if` and the final `return g_studio_mode_active.load(...)` stay.
11. `src/obs/mfd-tbar.cpp` `mfd_tbar_driver_apply`: replace `QWidget *main_win = g_main_win.data(); if (!main_win) { return true; }` with `QCoreApplication *app = QCoreApplication::instance();` and `if (!app || g_tbar_after_exit.load(std::memory_order_acquire)) {` `return true;` `}`.
12. Same function: the thread test becomes `if (QThread::currentThread() == app->thread()) {` (direct `execute_tbar_on_ui_thread` call unchanged); the `else` posts to `app` instead of `main_win`, and its lambda starts with `if (!g_tbar_receiver || g_tbar_after_exit.load(std::memory_order_acquire)) {` `return; /* shut down, or OBS is closing */` `}` before `execute_tbar_on_ui_thread(pos, do_set, do_rel, epoch);`.
12a. `src/obs/mfd-tbar.cpp` `post_refusal_hand_off`: as its first lines, `if (g_tbar_after_exit.load(std::memory_order_acquire)) {` `return; /* OBS is closing */` `}` (a separate `if`, so the existing `if (!app || g_refused_hand_off_epoch.exchange(...) == epoch) {` line stays whole for the check). In its lambda, right after the `if (!g_tbar_receiver) { return; }` block, the same three lines.
12b. `src/obs/mfd-tbar.cpp` `request_slider_reresolve`: the same: the three lines first in the function, and again in its lambda right after the `if (!g_tbar_receiver) { return; }` block (after the `fetch_and` that clears the queued bit, which stays first).
13. `TESTING.md` line 38: "check-tbar-wiring with its 39 fixture cases" becomes 41; "`check-manifest` with its two fixture cases" becomes "nine fixture cases" (the seven `check-manifest-catches-readme-*` cases were never counted); "102 tests" becomes 111. 102 was already stale: `tests/CMakeLists.txt` at `485bcc1` registers 109 tests besides the `vs-` ones, and Sprint 1 adds two. The listing decides (rules, "Testing" 5).
14. `docs/RELEASES.md`: above `## 1.8.0 — 2026-12-03, the current release` add `## Unreleased` and the line `- **Closing OBS:** a crossfader move that arrives while OBS closes no longer reaches OBS's main window after it is gone.`
15. Format `src/obs/mfd-tbar.cpp` (clang-format 17) and the two CMake files (gersemi 0.21.0); check BOM, 0-byte files and the banned word; run the full ctest.

**New:** `g_tbar_after_exit`, `SWAP_FROM`, `SWAP_TO`, the tests `check-tbar-wiring-catches-main-win-on-tick` and `check-tbar-wiring-catches-after-exit`, the `## Unreleased` heading.

**Keep as is**
- `execute_tbar_on_ui_thread` and everything it does: it still finds the main window itself, on OBS's thread (`tbar_main_window`).
- Every other `g_main_win` read in `src/obs/mfd-tbar.cpp`: all are on OBS's thread.
- `mfd_tbar_shutdown`: still deletes `g_tbar_receiver` and clears `g_main_win` last.
- The 39 existing `check-tbar-wiring-catches-*` cases and their texts.

**Tests to write**
- `tests/check-tbar-wiring.cmake` (steps 2 and 3): on the code at `485bcc1` it fails (step 6); after the change it passes.
- `check-tbar-wiring-catches-main-win-on-tick`: swaps `app->thread()` back to `g_main_win.data()->thread()` and must see "reads g_main_win off OBS's thread".
- `check-tbar-wiring-catches-after-exit`: removes the EXIT store and must see "the T-bar's exit guard".
- The guards in `post_refusal_hand_off` and `request_slider_reresolve` have no fixture case of their own (a REMOVE of the guard line would take out every copy of it at once, the driver's too, and the after-exit case already catches that): steps 2 and 3 pin them.
- Why no unit test: the bug is a race between the video thread and the window's deletion at exit; the source check pins the fix.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^check-tbar-wiring"`, then the full ctest.

**Done when**
- `ctest -R "^check-tbar-wiring"` runs 42 tests (1 + 41 cases) and all pass.
- `mfd_tbar_driver_apply` and `mfd_tbar_is_studio_mode_active` contain no `g_main_win` (the check says so).
- The card check passes (rules, "Testing" 2). CI is read at the round's end ("One round" 6).

**If something doesn't fit:** ship steps 1 to 3 and 7 to 12 (the fix and the positive checks); leave out the SWAP negative case and log why.

#### Sprint 2: pad lights are sent outside the engine lock (OPT-9)

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** nothing changes on the APC40 mkII's lights, but a slow MIDI driver can no longer hold up OBS's video thread while up to 48 light messages go out.

**Needs first:** nothing.

**Read first**
- `src/obs/mfd-engine.c` `vj_flush_leds_locked`: up to 48 sends per tick under the engine lock; `vj_led_sent[i]` is set only after a successful send and the loop stops at the first failure.
- `src/obs/mfd-engine.c` `vj_leds_off_locked`, `vj_release_all_locked`: turn lights off / forget what was sent.
- `src/obs/mfd-engine.c` `mfd_engine_tick`: the end, `vj_tidy_locked`, `vj_hold_epoch_sync_locked`, `vj_flush_leds_locked(eng);`, ..., `mfd_engine_unlock(eng);`.
- `src/obs/mfd-engine.c` `g_midi_io_mutex` (its comment gives the lock order), `midi_detach_handles_locked`, `midi_install_device_locked`, `midi_reopen_unlocked`.
- `src/midi/winmm-device.c` and `src/midi/coremidi-device.c` `mfd_winmm_send_short`: read only `dev->out_handle`.
- `src/obs/mfd-engine.h` `struct mfd_engine`: `vj_led_sent`.
- `tests/check-tbar-wiring.cmake`: the model for the new check script.

**Know this first**
- Lock order after this card: `g_midi_io_mutex`, then the engine lock, then the new `g_midi_out_mutex`. The send after the unlock holds only `g_midi_out_mutex` and never takes the engine lock.
- `eng->midi_dev.out_handle` is written only by `midi_detach_handles_locked` and `midi_install_device_locked` while the tick runs (init and shutdown run without the tick), so both take `g_midi_out_mutex` and the send can read it under that lock alone.
- `vj_leds_off_locked` runs when the pads stop (rarely on the tick) and at shutdown: it keeps sending under the engine lock, now also under `g_midi_out_mutex`, and bumps a generation so a batch collected before it is dropped.
- No test can send MIDI (no Out port in ctest), so a source check pins the rule.
- `os_atomic_exchange_bool` is in OBS 33.0.0's headers, not in this repo: the repo's .deps folder, obs-studio-33.0.0/libobs/util/threading-windows.h (line 117) and threading-posix.h (line 69), both included by libobs's util/threading.h, a `static inline` that returns the old value. Use it as written.
- One exception to "the engine only closes detached handles": `src/obs/mfd-tbar.cpp` calls `mfd_winmm_close(&eng->midi_dev)` directly, inside `#ifdef MFD_ENABLE_SELF_TEST` (the self-test build only, never the shipped plugin). This card doesn't cover it; leave it as it is.

**Steps**
1. New `tests/check-thread-rules.cmake` (licence header like `tests/check-tbar-wiring.cmake`), run as `cmake -DSOURCE_DIR=<repo> [-DREMOVE=<text>] -P check-thread-rules.cmake`. It reads `src/obs/mfd-engine.c` into `_engine` (CRLF to LF, then REMOVE), and has `require_in_order` copied from `tests/check-tbar-wiring.cmake` plus a new `function_body_from(text prefix out)`: the text from `\n<prefix>` to the first `\n}\n` after it (works for wrapped signatures).
2. Same file, the rules: in `function_body_from(_engine "void mfd_engine_tick(struct mfd_engine *eng, float seconds)")`: `require_in_order("the LED send after the unlock" ... "vj_collect_leds_locked(eng," "mfd_engine_unlock(eng);" "vj_send_leds_unlocked(eng,")`, and a fault `mfd_engine_tick sends MIDI under the engine lock` if the body contains `mfd_winmm_send_short(`. In `static void vj_send_leds_unlocked(`: `require_in_order("the MIDI Out lock" ... "pthread_mutex_lock(&g_midi_out_mutex);" "mfd_winmm_send_short(" "pthread_mutex_unlock(&g_midi_out_mutex);")`. In `static void midi_detach_handles_locked(`: the same label with `"pthread_mutex_lock(&g_midi_out_mutex);" "eng->midi_dev.out_handle = NULL;" "pthread_mutex_unlock(&g_midi_out_mutex);"`. In `static void midi_install_device_locked(`: `"pthread_mutex_lock(&g_midi_out_mutex);" "dst->out_handle = fresh->out_handle;" "pthread_mutex_unlock(&g_midi_out_mutex);"`. In `static void vj_leds_off_locked(`: `"pthread_mutex_lock(&g_midi_out_mutex);" "++eng->vj_led_gen;" "pthread_mutex_unlock(&g_midi_out_mutex);"`. Faults end in `message(FATAL_ERROR "Thread rules:${_faults}")`, else `message(STATUS "Thread rules: every rule holds")`.
3. `tests/CMakeLists.txt`, after the check-tbar-wiring cases: `add_test(NAME check-thread-rules COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-thread-rules.cmake")` and a foreach like check-tbar-wiring's, test names `check-thread-rules-catches-<name>`, `-DSCRIPT_ARGS=-DSOURCE_DIR=${CMAKE_SOURCE_DIR}|||-DREMOVE=<remove>`, cases `"led-send|vj_send_leds_unlocked(eng,|the LED send after the unlock"` and `"out-lock|pthread_mutex_lock(&g_midi_out_mutex)|the MIDI Out lock"`.
4. Build and run `ctest ... -R "^check-thread-rules$"`: it must fail. Log it.
5. `src/obs/mfd-engine.h` `struct mfd_engine`, after `vj_led_sent`: `uint32_t vj_led_gen; /* bumped when the lights are turned off: a batch collected before is dropped */` and `volatile bool vj_led_send_failed; /* a send after the unlock failed: send everything again */`.
6. `src/obs/mfd-engine.c`, after `g_midi_io_mutex`: `static pthread_mutex_t g_midi_out_mutex = PTHREAD_MUTEX_INITIALIZER;` with a comment: guards `midi_dev.out_handle` and every MIDI Out send; taken after the engine lock, never before it.
7. `src/obs/mfd-engine.c`: `midi_detach_handles_locked` wraps `eng->midi_dev.out_handle = NULL;` and `midi_install_device_locked` wraps `dst->out_handle = fresh->out_handle;` in `pthread_mutex_lock(&g_midi_out_mutex);` / `pthread_mutex_unlock(&g_midi_out_mutex);`.
8. `src/obs/mfd-engine.c`, near the LED code: `struct vj_led_msg { uint8_t status, data1, data2; };` and `#define VJ_LED_BATCH_MAX 50` (48 sends, plus one when the last light is animated).
9. Rename `vj_flush_leds_locked` to `static size_t vj_collect_leds_locked(struct mfd_engine *eng, struct vj_led_msg *out, size_t cap, uint32_t *out_gen)`: the same early return and the same loop (48-send budget, dim end first for an animated pad), but it appends messages to `out` (never past `cap`) instead of sending, and sets `vj_led_sent[i] = key` for each light it appends. In this order: its first line is `*out_gen = eng->vj_led_gen;` (so the caller has a value on every path); then the existing early return (`!vj_active || !mfd_winmm_has_output || device_closed_unexpectedly`), which now returns 0; then, if `os_atomic_exchange_bool(&eng->vj_led_send_failed, false)` is true, `memset(eng->vj_led_sent, 255, sizeof(eng->vj_led_sent))` (after the early return, so a failure seen while the desk is gone is kept until it is back); then the loop. Returns the count.
10. New `static void vj_send_leds_unlocked(struct mfd_engine *eng, const struct vj_led_msg *msgs, size_t count, uint32_t gen)`: returns at once when `count == 0`; else locks `g_midi_out_mutex`; if `eng->vj_led_gen == gen`, sends each message with `mfd_winmm_send_short(&eng->midi_dev, ...)` and on the first failure sets `os_atomic_set_bool(&eng->vj_led_send_failed, true)` and stops; unlocks.
11. `vj_leds_off_locked`: lock `g_midi_out_mutex` first, then `++eng->vj_led_gen;`, then its existing sends, then unlock before the `memset`.
12. `mfd_engine_tick`: replace `vj_flush_leds_locked(eng);` with `struct vj_led_msg leds[VJ_LED_BATCH_MAX];`, `uint32_t led_gen = 0U;`, `const size_t nleds = vj_collect_leds_locked(eng, leds, VJ_LED_BATCH_MAX, &led_gen);`, and right after the tick's final `mfd_engine_unlock(eng);` add `vj_send_leds_unlocked(eng, leds, nleds, led_gen);` (before the mix loop).
13. `TESTING.md`: in the sentence that lists the rest, after check-tbar-wiring's entry, add "`check-thread-rules` with its two fixture cases (which code may send MIDI, and under which lock, in `src/obs/mfd-engine.c`)"; 111 tests becomes 114.
14. `docs/RELEASES.md` under `## Unreleased`: `- **APC40 mkII lights:** the pad lights are sent after the video frame's work, outside the engine's lock, so a slow MIDI driver no longer holds up OBS's video thread.`
15. Format (clang-format 17 on `src/obs/mfd-engine.c` and `src/obs/mfd-engine.h`; gersemi on the two CMake files); BOM, 0-byte, banned word; full ctest.

**New:** `tests/check-thread-rules.cmake`, `function_body_from`, `g_midi_out_mutex`, `vj_led_gen`, `vj_led_send_failed`, `vj_led_msg`, `VJ_LED_BATCH_MAX`, `vj_collect_leds_locked`, `vj_send_leds_unlocked`, the tests `check-thread-rules`, `check-thread-rules-catches-led-send`, `check-thread-rules-catches-out-lock`.

**Keep as is**
- The light table (`mfd_vj_pads_leds`, `tests/test-vj-pads.c`) and the 48-send budget per tick.
- `g_midi_io_mutex` and `midi_reopen_unlocked`: they close detached copies, which the send never sees.
- The shutdown order in `mfd_engine_shutdown`: the tick is removed before `vj_leds_off_locked` and `mfd_winmm_close`.

**Tests to write**
- `check-thread-rules`: fails at `485bcc1` (no `vj_collect_leds_locked`), passes after.
- `check-thread-rules-catches-led-send` and `-catches-out-lock`: each removal must be caught with its label.
- Change nothing in `tests/test-vendor-api.c` or `tests/test-ui-dialog.cpp`: they have no MIDI Out port, so no light is sent before or after.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^check-thread-rules|^test-vendor-api$|^test-ui-dialog$"`, then the full ctest.

**Done when**
- `ctest -R "^check-thread-rules"` runs 3 tests, all pass.
- `mfd_engine_tick` contains no `mfd_winmm_send_short(` call (the check).
- The card check passes. CI, the macOS AddressSanitizer job included, is read at the round's end ("One round" 6).

**If something doesn't fit:** keep the collect-then-send split and the `g_midi_out_mutex` in detach and install; drop the generation (`vj_led_gen`) and its rule, and log that a batch may still go out just after the lights are turned off.

#### Sprint 3: the fade filter is made when a strip is set up, not on the first move (OPT-3)

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** the first move of a Layer or Two-Source strip no longer stalls a video frame while OBS loads the fade filter's effect: the filter is added on OBS's main thread when the strip is set up.

**Needs first:** Sprint 2 (its check script gets one more rule here).

**Read first**
- `src/obs/mfd-engine.c` `apply_source_opacity_and_afv` (the definition that calls `scene_graph_ops->apply_opacity`, then `mfd_ensure_layer_opacity_filter`): runs on the tick.
- `src/obs/mfd-layer-filter.c` `mfd_ensure_layer_opacity_filter`: finds the private filter by name, else creates and adds it at 100 % opacity, with nothing between the find and the add. Its only caller today, `apply_source_opacity_and_afv`, runs under the engine lock; `mfd_layer_filter_create` takes `obs_enter_graphics`. The file already includes util/threading.h.
- `src/obs/mfd-engine.c` `on_obs_host_filter_add`: returns at once for an internal filter, so adding the fade filter takes no engine lock.
- `tests/check-thread-rules.cmake` (Sprint 2): `function_body_from`, `require_in_order`.
- `src/obs/mfd-engine.c` `refresh_filter_meta_on_ui_thread`: the pattern (a pending flag; jobs collected under the lock, done outside it).
- `src/obs/mfd-engine.c` `mfd_engine_mark_ui_dirty`, `mfd_engine_flush_pending_ui_work`.
- `src/obs/mfd-engine.h` `struct mfd_scene_graph_ops` (its last member is `get_opacity`), `filter_meta_refresh_pending`.
- `tests/test-vendor-api.c` `g_fake_sg_ops`, `struct fake_sg_source`, `fake_op_apply_opacity`, `graph_test_engine`, `lock_order_mix_slot`, `test_blackout_logic`.

**Know this first**
- `g_fake_sg_ops` (test-vendor-api) and `k_fake_sg_ops` (test-ui-dialog) are positional initializers: the new member goes last, so both stay valid with it NULL.
- The new fake op only counts. It adds no fake filter and writes no opacity, so the `has_internal_opacity` checks in the get_catalog test and `total_opacity_writes` don't change.
- In real OBS, `get_catalog`'s `has_internal_opacity` becomes true when the strip is set up instead of at the first move. The filter starts at 100 %: no change in the picture.
- After this card two threads call `mfd_ensure_layer_opacity_filter`: the UI flush (no engine lock) and the tick (under the engine lock). Without a lock of its own both can find no filter, and one source gets two fade filters (the Set up sheet's "try it" step has the person moving the fader just as the strip is committed). A file-static mutex makes the find, create and add one step. Lock order: the engine lock, then this mutex, then OBS's graphics lock (inside the create); this mutex is never held while taking the engine lock.

**Steps**
1. `src/obs/mfd-engine.h` `struct mfd_scene_graph_ops`: append last `void (*ensure_opacity_filter)(const char *source_name, void *user_data); /* tests: the private fade filter is asked for; NULL: nothing */`.
2. `src/obs/mfd-engine.h` `struct mfd_engine`, after `filter_meta_refresh_pending`: `bool opacity_filters_pending; /* a strip's layers changed: make their fade filters on the UI thread */`.
3. `tests/test-vendor-api.c`: add `int ensure_calls;` to `struct fake_sg_source`, and `static void fake_op_ensure_opacity_filter(const char *source_name, void *user_data)` that finds the source with `fake_sg_find_source` and increments `ensure_calls`.
4. `tests/test-vendor-api.c`: new `static int test_opacity_filter_precreate(void)`, called from `main` next to `REQUIRE(test_blackout_logic() == 0);` as `REQUIRE(test_opacity_filter_precreate() == 0);`. It: zeroes a `static struct fake_scene_graph sg`; adds sources "Cam", "Loop A", "Loop B" (`fake_sg_add_source(&sg, name, false)`: its third argument is `has_audio`), scene "Red" with all three (`fake_sg_add_scene`, `fake_sg_scene_add_item`); copies `struct mfd_scene_graph_ops ops = g_fake_sg_ops;` and sets `ops.ensure_opacity_filter = fake_op_ensure_opacity_filter;`; `graph_test_engine(&sg, &ops, &sg, &sh)`; slot 1 SINGLE_LAYER on "Cam" (`enabled`, `cached_available`, `scene_name` "Red", `source_a_name` "Cam"); slot 2 with `lock_order_mix_slot(eng, 2, "fader_2", "Red", "Loop A", "Loop B")` and `cached_available = true`; then lock, `mfd_engine_mark_ui_dirty(eng, true)`, unlock, `mfd_engine_flush_pending_ui_work(eng)`. It must show: each source's `ensure_calls == 1` and `sg.total_opacity_writes == 0`; a second flush: still 1; `mfd_engine_mark_ui_dirty(eng, false)` and a flush: still 1; `mfd_engine_mark_ui_dirty(eng, true)` and a flush: 2. Ends with `graph_test_engine_free`.
5. Build and run `ctest ... -R "^test-vendor-api$"`: it must fail on `ensure_calls == 1`. Log it.
6. `src/obs/mfd-engine.c` `mfd_engine_mark_ui_dirty`: in the `is_topology` branch add `eng->opacity_filters_pending = true;`.
7. `src/obs/mfd-engine.c`: new `static void prepare_opacity_filters_on_ui_thread(struct mfd_engine *eng)` (prototype next to `refresh_filter_meta_on_ui_thread`'s, definition after it). Under the lock: return if not `opacity_filters_pending`; clear it; collect into a `bzalloc`'d array of `2 * MFD_MAX_FADER_SLOTS` names of `MFD_SOURCE_NAME_MAX` the non-empty, non-duplicate `source_a_name` of enabled, `cached_available` slots of type `MFD_TARGET_SINGLE_LAYER`, and `source_a_name` and `source_b_name` of type `MFD_TARGET_TWO_SOURCE_MIX`; copy `eng->scene_graph_ops` and `eng->scene_graph_user_data`. Unlock. Then for each name: with ops set, call `ops->ensure_opacity_filter` when it is not NULL and nothing else; with no ops and `obs_initialized()`, `obs_get_source_by_name`, `mfd_ensure_layer_opacity_filter`, and release both references. `bfree` the array.
8. `src/obs/mfd-engine.c` `mfd_engine_flush_pending_ui_work`: call `prepare_opacity_filters_on_ui_thread(eng);` right after `refresh_filter_meta_on_ui_thread(eng);`.
9. `src/obs/mfd-layer-filter.c`: `static pthread_mutex_t g_opacity_filter_mutex = PTHREAD_MUTEX_INITIALIZER;` with the comment "the find, create and add of the fade filter are one step: the UI flush and the tick both ask for it; taken after the engine lock, never before it". In `mfd_ensure_layer_opacity_filter`, after the `OBS_SOURCE_VIDEO` check: `pthread_mutex_lock(&g_opacity_filter_mutex);` before `obs_source_get_filter_by_name`, and `pthread_mutex_unlock(&g_opacity_filter_mutex);` on each of the three ways out after it (the `existing` return, the create failure, and after `obs_source_filter_add(target_source, created);`).
10. `tests/check-thread-rules.cmake`: read `src/obs/mfd-layer-filter.c` into `_layer_filter` the same way as `_engine` (CRLF to LF, then REMOVE), and in `function_body_from(_layer_filter "obs_source_t *mfd_ensure_layer_opacity_filter(obs_source_t *target_source)")`: `require_in_order("the fade filter lock" ... "pthread_mutex_lock(&g_opacity_filter_mutex);" "obs_source_get_filter_by_name(" "obs_source_filter_add(target_source, created);" "pthread_mutex_unlock(&g_opacity_filter_mutex);")`. No fixture case for it (the count of tests stays as it is); check by hand once that the rule bites, and log the output line: `cmake "-DSOURCE_DIR=$((Get-Location).Path)" "-DREMOVE=pthread_mutex_lock(&g_opacity_filter_mutex);" -P tests/check-thread-rules.cmake` must end in an error that names "the fade filter lock" (REMOVE applies to `_layer_filter` too, step 10; nothing in the repo is edited for this).
11. `TESTING.md` row 10 (`test-vendor-api`): add "the fade filter asked for on the UI thread when a Layer or Two-Source strip is set up (not on the tick)". The count stays 114.
12. `docs/RELEASES.md` under `## Unreleased`: `- **First fader move:** the fade filter of a Layer or Two-Source strip is added when the strip is set up, on OBS's main thread, so the first move no longer loads it on the video thread, and one source can't get two of them.`
13. Format (rules, "Building" 6: clang-format 17 on `src/obs/mfd-engine.c`, `src/obs/mfd-engine.h`, `src/obs/mfd-layer-filter.c` and `tests/test-vendor-api.c`; gersemi on `tests/check-thread-rules.cmake`); BOM, 0-byte, banned word; full ctest.

**New:** `ensure_opacity_filter`, `opacity_filters_pending`, `prepare_opacity_filters_on_ui_thread`, `fake_op_ensure_opacity_filter`, `ensure_calls`, `test_opacity_filter_precreate`, `g_opacity_filter_mutex`, `_layer_filter`.

**Keep as is**
- The tick's `apply_source_opacity_and_afv` still calls `mfd_ensure_layer_opacity_filter`: it covers a source that appears after set-up.
- `apply_opacity` and `source_has_internal_opacity` ops, and the get_catalog assertions on `has_internal_opacity`.
- `mfd_ensure_layer_opacity_filter`'s behaviour (100 % start, private, its name): only the lock is new.

**Tests to write**
- `tests/test-vendor-api.c` `test_opacity_filter_precreate` (step 4): fails before steps 6 to 8 (no call), passes after.
- No existing test changes: `g_fake_sg_ops` and `k_fake_sg_ops` leave the new op NULL.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^test-vendor-api$|^test-ui-dialog$|^check-thread-rules"`, then the full ctest.

**Done when**
- `test_opacity_filter_precreate` passes: one ensure per source after a topology change, none after a telemetry change, zero opacity writes.
- `check-thread-rules` passes with the fade filter lock rule (`ctest -R "^check-thread-rules"` still runs 3 tests).
- The card check passes.

**If something doesn't fit:** only SINGLE_LAYER strips (source A), and log that Two-Source strips still make their filters on the first move.

#### Sprint 4: a late audio buffer can't reach a freed analyzer (BUG-5)

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** removing a Visual Sidechain shader or modulator filter while its audio source is being deleted can no longer crash OBS on a late audio buffer.

**Needs first:** Sprint 2 (its check script).

**Read first**
- `src/vs/obs/audio-tap.c` `source_audio_capture_callback`, `raw_audio_callback`, `detach_tap_callbacks` (skips the removal when the weak source no longer resolves), `vs_audio_tap_init`, `vs_audio_tap_destroy`.
- `src/vs/obs/audio-tap.h` `struct vs_audio_tap`.
- `src/vs/obs/shader-filter.c` `shader_filter_create` and `src/vs/obs/modulator-filter.c` (the two callers of init and destroy).
- `tests/check-thread-rules.cmake` (Sprint 2).

**Know this first**
- OBS holds the source's audio-callback lock while it runs `source_audio_capture_callback`, and the callback then takes the new lock. So `vs_audio_tap_destroy` must never hold the new lock while it calls into libobs (`detach_tap_callbacks`): take the tap off the list, unlock, then detach and free.
- The review rejected holding a strong source reference (a cycle on the parent; deleted sources kept alive). Don't add one.
- `raw_audio_callback` stays as it is: `obs_remove_raw_audio_callback` always runs.
- A race: no unit test can show it. The source check pins the order.

**Steps**
1. `tests/check-thread-rules.cmake`: also read `src/vs/obs/audio-tap.c` into `_tap` (CRLF to LF, then REMOVE). Rules, label "the audio tap's live list": in `function_body_from(_tap "void vs_audio_tap_destroy(struct vs_audio_tap *tap)")` the order `"pthread_mutex_lock(&g_tap_live_mutex);" "tap_live_remove_locked(tap);" "pthread_mutex_unlock(&g_tap_live_mutex);" "detach_tap_callbacks(tap);" "vs_analyzer_free(&tap->analyzer);"`; in `static void source_audio_capture_callback(` the order `"pthread_mutex_lock(&g_tap_live_mutex);" "tap_live_contains_locked(tap)" "vs_analyzer_push_planar(" "pthread_mutex_unlock(&g_tap_live_mutex);"`; in `bool vs_audio_tap_init(struct vs_audio_tap *tap, bool upload_gpu_textures)` the order `"if (!vs_analyzer_init(&tap->analyzer, &cfg))" "tap_live_add(tap);"`.
2. `tests/CMakeLists.txt`: add the case `"tap-live|tap_live_remove_locked(tap)|the audio tap's live list"` to the check-thread-rules foreach.
3. Build and run `ctest ... -R "^check-thread-rules$"`: it must fail on the audio tap rules. Log it.
4. `src/vs/obs/audio-tap.h` `struct vs_audio_tap`: add `struct vs_audio_tap *live_next; /* the live list in audio-tap.c, under its lock */` and `bool live_listed;`.
5. `src/vs/obs/audio-tap.c`: file statics `static pthread_mutex_t g_tap_live_mutex = PTHREAD_MUTEX_INITIALIZER;` and `static struct vs_audio_tap *g_tap_live_head = NULL;` (util/threading.h is already included).
6. `src/vs/obs/audio-tap.c`: `static void tap_live_add(struct vs_audio_tap *tap)` (locks; when `!tap->live_listed`, puts the tap first in the list and sets `live_listed`, so a second call can't make a loop; unlocks); `static bool tap_live_contains_locked(const struct vs_audio_tap *tap)` (walks the list comparing pointers); `static void tap_live_remove_locked(struct vs_audio_tap *tap)` (unlinks it when present, then sets `tap->live_next = NULL` and clears `live_listed`).
7. `vs_audio_tap_init`: after `sync_tap_status_atomics(tap);`, before `return true;`, call `tap_live_add(tap);`. A failed init is never listed.
8. `vs_audio_tap_destroy`: right after the NULL check, `pthread_mutex_lock(&g_tap_live_mutex); tap_live_remove_locked(tap); pthread_mutex_unlock(&g_tap_live_mutex);`, then the existing detach, textures and free.
9. `source_audio_capture_callback`: after its early return, lock `g_tap_live_mutex`; call the existing `vs_analyzer_push_planar(...)` only `if (tap_live_contains_locked(tap))`; unlock.
10. `TESTING.md`: check-thread-rules gets "three fixture cases" and "and the audio tap's live list in `src/vs/obs/audio-tap.c`"; 114 tests becomes 115.
11. `docs/RELEASES.md` under `## Unreleased`: `- **Visual Sidechain:** removing a shader or modulator filter while its audio source is being deleted can no longer let a late audio buffer reach the freed analyzer.`
12. Format (clang-format 17 on the two audio-tap files; gersemi on the CMake files); BOM, 0-byte, banned word; full ctest.

**New:** `g_tap_live_mutex`, `g_tap_live_head`, `live_next`, `live_listed`, `tap_live_add`, `tap_live_contains_locked`, `tap_live_remove_locked`, the test `check-thread-rules-catches-tap-live`.

**Keep as is**
- `raw_audio_callback` and `detach_tap_callbacks`; no strong source reference.
- `modulator-filter.c`'s handling of a failed init (it fails create).
- The analyzer has no lock of its own; the tick still reads it as before.

**Tests to write**
- `check-thread-rules` (step 1): fails before steps 4 to 9, passes after.
- `check-thread-rules-catches-tap-live`: the removal must be caught with "the audio tap's live list".
- Existing Visual Sidechain tests that build `audio-tap.c` (`vs-test-modulator-properties` among them) must still pass.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^check-thread-rules|^vs-"`, then the full ctest.

**Done when**
- `ctest -R "^check-thread-rules"` runs 4 tests, all pass; every `vs-` test passes.
- The card check passes. CI, the macOS AddressSanitizer job included, is read at the round's end ("One round" 6).

**If something doesn't fit:** keep the list and the destroy order; if the callback's lock costs too much in a profile, log it and still ship (one uncontended lock per audio buffer).

#### Sprint 5: Blackout lets go at once, and three hygiene fixes (BUG-4, zero-sleep audit, SLOP-4, SLOP-5)

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** after Blackout fades back by hotkey or from an app with the dock hidden, its black source is let go at once instead of whenever the UI next wakes. A shader filter whose audio analysis can't start says so in the log.

**Needs first:** Sprint 2 (its check script) and Sprint 4 (steps 11a and 11b use its `_tap` text and `tap_live_add`). With Sprint 4 BLOCKED, leave out steps 11a and 11b, keep step 11, and log it.

**Read first**
- `src/obs/mfd-blackout.c` `mfd_blackout_tick` (writes only while the source is attached), `mfd_blackout_toggle`, `mfd_blackout_ui` (lets the source go), the `g_bo` state.
- `src/obs/mfd-blackout.h`; `src/obs/mfd-engine.c` `mfd_engine_tick` (its last line calls `mfd_blackout_tick` after the unlock).
- `tests/test-vendor-api.c` `test_blackout_logic` (also calls `mfd_blackout_tick(0.5f)`).
- `tests/test-shader-syntax.c` `check_production_source_file`, its `forbidden_tokens`; `tests/CMakeLists.txt` the `test-shader-syntax-guard-*` tests.
- `src/vs/obs/shader-filter.c` `shader_filter_create` (it calls `shader_filter_update`, which reaches `vs_audio_tap_update_from_settings` and `vs_audio_tap_configure`, also after a failed init), `shader_filter_video_tick` (`vs_audio_tap_tick`) and the render's `vs_audio_tap_upload_if_stale`.
- `src/vs/obs/audio-tap.c` `vs_audio_tap_init` (a failed `vs_analyzer_init` returns false with the tap zeroed), `vs_audio_tap_configure`, the static `tap_tick`, `vs_audio_tap_upload_if_stale`; `src/vs/obs/audio-tap.h` `struct vs_audio_tap`.
- The copies of `clamp01` in `src/core/filter-math.c` (named `clamp01f`), `src/core/mixer-math.c`, `src/core/smoother.c`, `src/core/takeover.c`, `src/core/tbar-logic.c`, `src/obs/mfd-engine.c`, `src/obs/mfd-layer-filter.c`, `src/obs/mfd-vendor-api.c`: all eight bodies are the same.

**Know this first**
- The tick's `mfd_blackout_tick` call is after `mfd_engine_unlock`, so setting `pending_ui_notify` there would wake nobody: the tick locks, sets it and unlocks, and that unlock wakes the UI.
- The wake is asked once per fade-out (`release_asked`), not on every tick while the source is held. It is cleared by a new press (`mfd_blackout_toggle`), by `mfd_blackout_reset`, and where `mfd_blackout_ui` lets the source go.
- After a failed `vs_audio_tap_init`, `shader_filter_create` still calls `shader_filter_update`, which configures the tap (attaches audio callbacks, updates the analyzer that never started), and every tick calls `vs_audio_tap_tick`. An `analysis_ready` flag set only by a successful init, checked at the top of `vs_audio_tap_configure`, `tap_tick` and `vs_audio_tap_upload_if_stale`, makes "it draws without audio" true. `vs_audio_tap_destroy` stays as it is (`detach_tap_callbacks` and `vs_analyzer_free` already run on a zeroed tap today). The modulator filter fails its create on a failed init and is not changed.
- Today `os_sleep_ms(` is in `src/vs/obs/modulator-filter.c` (1) and `src/vs/tubester/listener.c` (1), and `wait_until(` in `src/obs/mfd-tbar-jobs.cpp` (2). `wait_for(` is in no file: the token has the `(` so `unlocked_calls_wait_for_none` in `src/obs/mfd-vendor-api.c` doesn't match.
- `src/vs` keeps its own clamp copies (envelope, fader-bridge, onset, spectrum): Visual Sidechain's code stays apart.

**Steps**
1. `src/obs/mfd-blackout.h`: declare `bool mfd_blackout_release_due(bool to_black, float level, bool held, bool asked);` next to `mfd_blackout_next_level`, and in `src/obs/mfd-blackout.c` a first body that only returns false (step 7 writes the real one), so the test below builds and fails at run time, not at compile time. Then `tests/test-vendor-api.c` `test_blackout_logic`: add `REQUIRE(mfd_blackout_release_due(false, 0.0f, true, false));` and that each of `(true, 0.0f, true, false)`, `(false, 0.2f, true, false)`, `(false, 0.0f, false, false)`, `(false, 0.0f, true, true)` is false.
2. `tests/check-thread-rules.cmake` (write step 11b's rule and its case here too, before the red run of step 5): in the `mfd_engine_tick` body, `require_in_order("the Blackout release wake" ... "if (mfd_blackout_tick(seconds)) {" "mfd_engine_lock(eng);" "eng->pending_ui_notify = true;" "mfd_engine_unlock(eng);")`. `tests/CMakeLists.txt`: add the case `"blackout-wake|if (mfd_blackout_tick(seconds)) {|the Blackout release wake"`.
3. New `tests/fixtures/guard-sleep-outside.c`: a comment "Fixture for test-shader-syntax: a wait outside the allow-list must fail the guard." and `static void production(void)` whose body calls `os_sleep_ms(1);`.
4. `tests/CMakeLists.txt`, after the guard foreach: `add_test(NAME test-shader-syntax-guard-sleep-outside COMMAND test-shader-syntax "${CMAKE_SOURCE_DIR}/data/effects/mfd_layer_mixer.effect" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/guard-sleep-outside.c")` with `PASS_REGULAR_EXPRESSION "forbidden token 'os_sleep_ms\\(' found in .*guard-sleep-outside\\.c"`.
5. Build and run `ctest ... -R "test-shader-syntax-guard-sleep|^check-thread-rules$|^test-vendor-api$"`: all three must fail (check-thread-rules fails on the Blackout rule; write the step 11b rule in this same red run, so it fails on both) (test-vendor-api at run time, on the first `REQUIRE` of step 1). Log it.
6. `src/obs/mfd-blackout.h`: give `mfd_blackout_release_due` (step 1) its comment: true when `!to_black && level <= 0.0f && held && !asked`; change `void mfd_blackout_tick(float seconds);` to `bool mfd_blackout_tick(float seconds);` with the comment "true once per fade back, when the black source can be let go: the caller wakes the UI thread, where `mfd_blackout_ui` lets it go".
7. `src/obs/mfd-blackout.c`: add `bool release_asked;` to `g_bo`; give `mfd_blackout_release_due` its real body; in `mfd_blackout_tick` return false on the early return; under the lock, after the `if (g_bo.source && g_bo.channel >= 0) { ... }` block (not inside it), compute `release = mfd_blackout_release_due(g_bo.target, g_bo.level, g_bo.source != NULL, g_bo.release_asked)` and set `g_bo.release_asked = true` when it is true; return `release` at the end. `g_bo.source != NULL`, not "and a channel": when `mfd_blackout_ui` finds no free output channel it sets `channel = -1`, `target = false` and `level = 0` and keeps the source, which only a wake can let go. `mfd_blackout_toggle`: `g_bo.release_asked = false;` under its lock. `mfd_blackout_reset`: `g_bo.release_asked = false;` next to `g_bo.target = false;`. `mfd_blackout_ui`, in the release block (`if (!g_bo.target && g_bo.level <= 0.0f && g_bo.source == src) {`): `g_bo.release_asked = false;` next to `g_bo.source = NULL;`.
8. `src/obs/mfd-engine.c` `mfd_engine_tick`: replace the last line with `if (mfd_blackout_tick(seconds)) {` `mfd_engine_lock(eng);` `eng->pending_ui_notify = true;` `mfd_engine_unlock(eng);` `}`.
9. `tests/test-shader-syntax.c`: `struct wait_allowance { const char *path_suffix; const char *token; size_t count; };`, `static const struct wait_allowance k_wait_allowances[]` with exactly three entries (suffix, token, count): `src/vs/obs/modulator-filter.c`, `os_sleep_ms(`, 1; `src/vs/tubester/listener.c`, `os_sleep_ms(`, 1; `src/obs/mfd-tbar-jobs.cpp`, `wait_until(`, 2; and `static size_t count_token(const char *buf, const char *token)`.
10. `tests/test-shader-syntax.c` `check_production_source_file`, after the forbidden loop: with the path's `\` turned to `/`, for each of `"os_sleep_ms("`, `"wait_until("`, `"wait_for("`: `allowed` is the count of the allowance whose suffix ends the path and whose token matches (else 0). More than allowed: print `FAIL: forbidden token '%s' found in %s` and return false. Fewer: print `FAIL: allow-list for '%s' in %s says %zu, found %zu` and return false (the list stays exact).
11. `src/vs/obs/shader-filter.c` `shader_filter_create`: `if (!vs_audio_tap_init(&sf->tap, true)) {` `blog(LOG_WARNING, "[visual-sidechain] Audio analysis could not start for this shader filter: it draws without audio.");` `}`.
11a. `src/vs/obs/audio-tap.h` `struct vs_audio_tap`: `bool analysis_ready; /* vs_audio_tap_init succeeded: only then is the tap configured, ticked or uploaded */`. `src/vs/obs/audio-tap.c` `vs_audio_tap_init`: `tap->analysis_ready = true;` right before `tap_live_add(tap);` (Sprint 4), after `sync_tap_status_atomics(tap);`. `vs_audio_tap_configure` and the static `tap_tick`: their `if (!tap)` becomes `if (!tap || !tap->analysis_ready)`; `vs_audio_tap_upload_if_stale`: `if (!tap || !tap->analysis_ready || !tap->textures_stale)`.
11b. `tests/check-thread-rules.cmake`, label "the audio tap's ready guard": in `function_body_from(_tap "bool vs_audio_tap_init(struct vs_audio_tap *tap, bool upload_gpu_textures)")` the order `"if (!vs_analyzer_init(&tap->analyzer, &cfg))" "tap->analysis_ready = true;" "tap_live_add(tap);"`; and each of the bodies of `void vs_audio_tap_configure(` and `static void tap_tick(` contains `if (!tap || !tap->analysis_ready)` (else a fault naming the function). `tests/CMakeLists.txt`: add the case `"tap-ready|tap->analysis_ready = true;|the audio tap's ready guard"` to the check-thread-rules foreach.
12. New `src/core/mfd-clamp.h` (licence header, include guard by `#pragma once`, `#include <math.h>`): `static inline float mfd_clamp01(float v)` with the same body as the copies.
13. In each of the eight files under "Read first": delete the static copy, include `"core/mfd-clamp.h"`, and rename every call of `clamp01(` / `clamp01f(` to `mfd_clamp01(` (4 + 12 + 5 + 12 + 10 + 7 + 5 + 4 places, counting the definitions). `CMakeLists.txt`: add `src/core/mfd-clamp.h` to the `target_sources` list after `src/core/filter-math.c`.
14. `TESTING.md` row 13: the token list gains "`os_sleep_ms(`, `wait_until(` and `wait_for(` outside an exact per-file allow-list (`src/vs/obs/modulator-filter.c` and `src/vs/tubester/listener.c` one `os_sleep_ms(` each, `src/obs/mfd-tbar-jobs.cpp` two `wait_until(`)"; "Three more tests" becomes "Four more tests", adding "`test-shader-syntax-guard-sleep-outside` (a wait outside the allow-list fails)". In the "rest" sentence: "the three `test-shader-syntax-guard-*`" becomes "four", check-thread-rules gets "five fixture cases" and "and the Blackout release wake, and the audio tap's ready guard"; 115 tests becomes 118.
15. `docs/RELEASES.md` under `## Unreleased`: `- **Blackout:** after a fade back by hotkey or from an app, the black source is let go at once, also with the dock hidden.` and `- **Visual Sidechain:** a shader filter whose audio analysis can't start says so in OBS's log, and draws without audio instead of feeding an analyzer that never started.`
16. Format (rules, "Building" 6: clang-format 17 on every changed or new C file, `src/` and `tests/`, `tests/test-vendor-api.c`, `tests/test-shader-syntax.c` and `tests/fixtures/guard-sleep-outside.c` included; gersemi on the CMake files); BOM, 0-byte, banned word; full ctest.

**New:** `mfd_blackout_release_due`, `release_asked`, `tests/fixtures/guard-sleep-outside.c`, `wait_allowance`, `k_wait_allowances`, `count_token`, `src/core/mfd-clamp.h`, `mfd_clamp01`, `analysis_ready`, the tests `test-shader-syntax-guard-sleep-outside`, `check-thread-rules-catches-blackout-wake` and `check-thread-rules-catches-tap-ready`.

**Keep as is**
- `mfd_blackout_ui` is still the only place that lets the source go; `mfd_blackout_next_level` and `mfd_blackout_rate_for_ms` unchanged.
- `tests/test-vendor-api.c` `test_blackout_logic`'s call `mfd_blackout_tick(0.5f);` (its result is ignored; no OBS, so it is false).
- The 7 existing forbidden tokens, the self-test exception, the three existing guard fixtures and their regex.
- The four `clamp01` copies in `src/vs/core`.

**Tests to write**
- `test_blackout_logic` (step 1), `check-thread-rules` (step 2) and `test-shader-syntax-guard-sleep-outside` (steps 3 and 4) fail before the change and pass after.
- `check-thread-rules-catches-blackout-wake` and `check-thread-rules-catches-tap-ready`: each removal is caught.
- Why no unit test for the ready guard: no test can make `vs_analyzer_init` fail; the source check pins the guard.
- `test-shader-syntax` itself must still pass on every `src/` file with the allow-list.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "test-shader-syntax|^check-thread-rules|^test-vendor-api$"`, then the full ctest.

**Done when**
- `ctest -R "test-shader-syntax"` runs 5 tests, all pass; `ctest -R "^check-thread-rules"` runs 6, all pass.
- `Select-String -Path src/core/*.c,src/obs/*.c -Pattern 'static float clamp01' -SimpleMatch` prints nothing.
- The card check passes, the formatter lines included.

**If something doesn't fit:** ship the Blackout fix and the zero-sleep audit; leave SLOP-5 (the clamp header) out and log it.

#### Sprint 6: state events and mix requests leave from OBS's main thread (OPT-1 + OPT-2)

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** nothing in the apps except that `state_changed` and the Fadester mix requests can arrive one frame later; for the tick's own work (pads, devices, strips) the video thread no longer builds the whole state, and it never calls obs-websocket for a mix request. A scene change the tick picks up still sends its `state_changed` from the video thread, as today.

**Needs first:** Sprint 2 (both edit the end of `mfd_engine_tick`).

**Read first**
- `src/obs/mfd-engine.c` `mfd_engine_unlock`: at depth 0 it emits `state_changed` when `pending_state_event`, and wakes the UI when `pending_ui_notify`.
- `src/obs/mfd-engine.c` `mfd_engine_notify_state_changed`; `mfd_engine_tick`: the mix collection (`mix_send_wait`, `mix_pending`, the arrays `mix_slots`, `mix_revs`, `mix_dbs`), `vj_state_dirty`, the final unlock and the `mfd_vendor_send_mix_set` loop.
- `src/obs/mfd-engine.c` `mfd_engine_flush_pending_ui_work`: its last lock section (`pending_config_save`, `tbar_retry`).
- `src/obs/mfd-vendor-api.c` `mfd_vendor_send_mix_set` (takes the engine lock itself).
- `tests/test-vendor-api.c` `main`: the Mix Master block after `mfd_vendor_set_event_sink(on_fake_ws_event, &ws_log);` and the `state_changed_count` checks.
- `docs/SCRIPTING.md`: `state_changed` is "A job, device, layout or Studio Mode changes." No order between events is promised.

**Know this first**
- Only the tick's own final unlock defers. `mfd_engine_tick` first calls `mfd_engine_process_scene_graph_changes` before it takes the lock; that drain locks, reaches `finish_changes_locked`, then `mfd_engine_reevaluate_slots(eng, true)`, and emits at its own unlock, still on the video thread. This card leaves that path as it is (the drain also runs from the UI and from a vendor request, `src/obs/mfd-vendor-api.c`, and wrapping it in the tick's lock would hold the engine lock across its OBS calls). Vendor handlers, `mfd_engine_reevaluate_slots` and the UI still emit at their own unlock, so the `state_changed_count` checks in test-vendor-api (load_profile, set_slot, reorder, remove) stay as they are.
- Fader events still go out at the tick's unlock: a `state_changed` from the same frame now comes after them.
- In ctest no UI drains the engine: tests call `mfd_engine_flush_pending_ui_work` themselves.

**Steps**
1. `tests/test-vendor-api.c`, the first Mix Master check: after `push_midi_cc(&eng, 0, 23, 127); mfd_engine_tick(&eng, 0.06f);` insert `REQUIRE(ws_log.mix_requests == 0);` then `mfd_engine_flush_pending_ui_work(&eng);` before the existing `REQUIRE(ws_log.mix_requests == 1 && ...)`.
2. Same block: add `mfd_engine_flush_pending_ui_work(&eng);` right after each `mfd_engine_tick(&eng, 0.06f);` that follows a `push_midi_cc` on a Mix Master slot, because the request (and with it `mix_delivery = MFD_MIX_WAITING`, set in `mfd_vendor_send_mix_set`, and `ws_log.mix_id`) now goes out at the flush. Seven places, by what follows them:
   - before `REQUIRE(ws_log.mix_requests == 2 && ...)`;
   - before `REQUIRE(ws_log.mix_requests == mix_before + 2);`;
   - before `REQUIRE(mix->mix_delivery == MFD_MIX_WAITING);` and the provider block that reads `ws_log.mix_id` (the identity-pinning check, after `push_midi_cc(&eng, 0, 23, 100);`);
   - before `REQUIRE(ws_log.mix_requests == reqs_before_conflict_move && ...)`;
   - after `push_midi_cc(&eng, 0, 23, 90);`, before `obs_data_set_string(prov_reply, "id", ws_log.mix_id);` and `REQUIRE(strcmp(eng.mix_provider_id, "1111...") == 0);`;
   - after `push_midi_cc(&eng, 0, 23, 60);`, before `REQUIRE(mix->mix_delivery == MFD_MIX_WAITING);`;
   - after `push_midi_cc(&eng, 0, 23, 80);`, before the reply that reads `ws_log.mix_id` and `REQUIRE(obs_data_get_bool(prov_receipt, "accepted") && mix->mix_delivery == MFD_MIX_CONFIRMED);`.
   Not after the tick that only ages `mix_sent_ns` (before `REQUIRE(mix->mix_delivery == MFD_MIX_NO_REPLY ...)`): the tick itself sets NO_REPLY.
3. `tests/test-vendor-api.c`, right before `ws_log.state_changed_count = 0;` (the load_profile check): `const int st_tick = ws_log.state_changed_count; eng.vj_state_dirty = true; mfd_engine_tick(&eng, 0.016f); REQUIRE(ws_log.state_changed_count == st_tick); mfd_engine_flush_pending_ui_work(&eng); REQUIRE(ws_log.state_changed_count == st_tick + 1);`.
4. `tests/check-thread-rules.cmake`: a fault `mfd_engine_tick sends a mix request` if the tick body contains `mfd_vendor_send_mix_set(`, and in `function_body_from(_engine "void mfd_engine_flush_pending_ui_work(struct mfd_engine *eng)")` `require_in_order("the mix requests on the UI thread" ... "if (eng->mix_send_due) {" "mfd_engine_unlock(eng);" "mfd_vendor_send_mix_set(eng,")`.
5. Build and run `ctest ... -R "^test-vendor-api$|^check-thread-rules$"`: both must fail. Log it.
6. `src/obs/mfd-engine.h` `struct mfd_engine`, next to `mix_send_wait`: `bool mix_send_due; /* the tick saw mix requests to send: the UI flush sends them */` and `bool state_event_from_tick; /* the tick changed the state: the UI flush emits state_changed */`.
7. `src/obs/mfd-engine.c` `mfd_engine_tick`: keep `eng->mix_send_wait = fmaxf(0.0f, eng->mix_send_wait - seconds);`; replace the collection and its arrays with: when `mix_send_wait <= 0.0f` and any slot has `mix_pending`, set `eng->mix_send_due = true;` and `eng->pending_ui_notify = true;`. Delete the `mfd_vendor_send_mix_set` loop after the unlock.
8. `mfd_engine_tick`, just before its final `mfd_engine_unlock(eng);`: `if (eng->pending_state_event) {` `eng->pending_state_event = false;` `eng->state_event_from_tick = true;` `eng->pending_ui_notify = true;` `}`.
9. `mfd_engine_flush_pending_ui_work`, in the last lock section (the one with `pending_config_save`): if `state_event_from_tick`, clear it and set `pending_state_event = true` (that section's unlock emits it); and `if (eng->mix_send_due) {` clear it, collect the `mix_pending` slots into local `mix_slots` / `mix_revs` / `mix_dbs` arrays exactly as the tick did (clearing `mix_pending`), and set `eng->mix_send_wait = 0.05f` when any were taken `}`. After that section's `mfd_engine_unlock(eng);`, before `if (tbar_retry)`, call `mfd_vendor_send_mix_set(eng, mix_slots[k], mix_revs[k], mix_dbs[k])` for each.
10. `TESTING.md` row 10: "`state_changed` from the video tick and the mix requests are sent by the UI flush (checked by flushing after the tick)". The count stays 118.
11. `docs/RELEASES.md` under `## Unreleased`: `- **Apps on obs-websocket:** the Fadester mix requests, and \`state_changed\` for pad, device and strip changes, are sent from OBS's main thread, at most a frame later, instead of from the video thread. A scene change still sends its \`state_changed\` as before.`
12. Format (clang-format 17 on the engine files and the test; gersemi on the CMake file); BOM, 0-byte, banned word; full ctest.

**New:** `mix_send_due`, `state_event_from_tick`.

**Keep as is**
- The 50 ms gap between mix sends (`mix_send_wait` 0.05) and the request's content (`mfd_vendor_send_mix_set` unchanged).
- Fader events at the tick's unlock; every other unlock's `state_changed`.
- The `state_changed_count` checks after load_profile, set_slot, reorder and remove.

**Tests to write**
- Steps 1 and 3 fail before the change (the tick sends and emits) and pass after; step 4's rules too.
- Change the three later mix checks (step 2): a flush after the tick, the counts unchanged.
- If any other REQUIRE in `tests/test-vendor-api.c` or `tests/test-ui-dialog.cpp` that reads what a mix request or `state_changed` leaves behind (`mix_requests`, `mix_id`, `mix_delivery`, `mix_provider_id`, a reply's `accepted`, `state_changed_count`) fails right after a `mfd_engine_tick`, add `mfd_engine_flush_pending_ui_work` after that tick and log the place. Change nothing else in those tests.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^test-vendor-api$|^test-ui-dialog$|^check-thread-rules"`, then the full ctest.

**Done when**
- `mfd_engine_tick` has no `mfd_vendor_send_mix_set(` call (the check), and the new checks in test-vendor-api pass.
- The card check passes.

**If something doesn't fit:** ship OPT-2 (mix requests from the flush) alone and leave `state_changed` on the tick; log it.

#### Sprint 7: the request, the version rules and the file, tested without the internet

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1` and the Playlister plan of 2026-12-18. Expect to adjust them.

**What people will see:** nothing yet. This is the code that asks GitHub, reads the answer and keeps the result.

**Needs first:** Round 1 merged, or this branch cut from it (see the plan), and Playlister's update-check pull request merged into obs-playlister's `main` (this card copies two of its files). If that pull request is not merged, don't start this card: log "Round 2 waits for Playlister's update check" and stop after Round 1.

**Read first**
- Playlister's files to copy, on obs-playlister's main once its update-check pull request is merged: https://github.com/jbrick2070/obs-playlister/blob/main/src/core/version.h, https://github.com/jbrick2070/obs-playlister/blob/main/src/core/version.c, https://github.com/jbrick2070/obs-playlister/blob/main/src/obs/update-check.h, https://github.com/jbrick2070/obs-playlister/blob/main/src/obs/update-check.c, https://github.com/jbrick2070/obs-playlister/blob/main/tests/test-version.c, https://github.com/jbrick2070/obs-playlister/blob/main/tests/test-update-check.c
- Playlister's fetch to cut from (copy only what is named below): https://github.com/jbrick2070/obs-playlister/blob/471cf6fc93358ad60718b99c1985dd61bcfcc6d7/src/providers/fetch-winhttp.c and https://github.com/jbrick2070/obs-playlister/blob/471cf6fc93358ad60718b99c1985dd61bcfcc6d7/src/providers/fetch-curl.c with https://github.com/jbrick2070/obs-playlister/blob/471cf6fc93358ad60718b99c1985dd61bcfcc6d7/src/providers/fetch.h
- Playlister's loopback server to cut from: https://github.com/jbrick2070/obs-playlister/blob/471cf6fc93358ad60718b99c1985dd61bcfcc6d7/tests/test-fetch.c (`send_all`, `send_text`, `hang`, `serve`, `accept_loop`, `bound_port`, `listen_on_loopback`, `start_server`, `stop_server`, `seconds_since`, `set_later`, `test_stops`, and `main`'s proxy clearing and SIGPIPE line)
- `CMakeLists.txt`: the `if(OS_WINDOWS)` / `elseif(OS_MACOS)` block that sets `_midi_backend` and `_midi_libraries`, and the explicit `target_sources` list.
- `tests/CMakeLists.txt` `midi_fadester_add_test` (links only `OBS::libobs`), the `test-vendor-api` target (how it adds `plugin-support` and compile definitions).
- `src/plugin-support.h`: `PLUGIN_VERSION` is `extern const char *`, a variable, not a string literal.
- `src/obs/mfd-engine.c` `mfd_engine_save_global_config` region: `obs_module_config_path`, `os_mkdirs`, `obs_data_save_json_safe(data, filepath, "tmp", "bak")`, `obs_data_create_from_json_file_safe`.
- `tests/test-shader-syntax.c`: the tokens no `src/` file may hold.

**Know this first**
- Copying means Playlister's shapes: `uint32_t parts[3]`, a text size of 18, `is_newer(candidate, own)`, `parse_reply(body, size, version, version_size)` with its nesting guard, the store with `enabled`, `last_check`, `latest_seen`. Copy them as Playlister's Sprints 1 and 2 leave them. Leave out what its Sprint 3 adds to them: `pl_update_line_html` (it builds the line as HTML through Playlister's text lookup, its src/core/text.c) and its test `test_line_html`; Midi Fadester builds the line in Qt with `mfdFill` (Sprint 9), so neither its source nor its test links a text file. Otherwise swap `pl_` for `mfd_` and `PL_` for `MFD_`, and change only Playlister's own values, which its header keeps together under "Playlister's own values": `MFD_UPDATE_API_URL` = `"https://api.github.com/repos/jbrick2070/midi-fadester/releases/latest"`, `MFD_UPDATE_PAGE_URL` = `"https://github.com/jbrick2070/midi-fadester/releases/latest"`, `MFD_UPDATE_AGENT_NAME` = `"midi-fadester"`, `MFD_UPDATE_PRODUCT` = `"Midi Fadester"`. If a name on Playlister's main differs from this card, use Playlister's name with the `mfd_` prefix and log it.
- `mfd_update_parse_reply` as Playlister's card now has it (its Sprint 1 step 12): false, with nothing written to `version`, when `version` is NULL or `version_size` is below `MFD_VERSION_TEXT_SIZE`; false for a NULL body, a size of 0 or over `MFD_UPDATE_MAX_REPLY`, a NUL inside the first `size` bytes, or nesting over `MFD_UPDATE_MAX_DEPTH`; only then it parses, from a NUL-ended copy (`bstrdup_n(body, size)`, freed on every path), so a body without a NUL after it is safe. Check the copied file has all of these; if Playlister's main lacks one, add it and log it.
- Midi Fadester has no fetch code: this card writes a small one, `src/obs/mfd-fetch.h` with one backend per platform, cut from Playlister's. One call does the whole request (`mfd_fetch_get`); Playlister's is open, read, close. Sprint 8 deals with that difference.
- The https rule lives in the update-check code (`mfd_update_url_allowed`), not in the backends: the backends take `http://` and `https://`, so the loopback test (plain HTTP on 127.0.0.1) reaches them. The update check only ever asks `MFD_UPDATE_API_URL`.
- No redirect is followed: WinHTTP has `WINHTTP_DISABLE_REDIRECTS`, libcurl `CURLOPT_FOLLOWLOCATION` 0, so a 3xx comes back as `MFD_FETCH_HTTP_STATUS` with its status. Playlister's guard for a 3xx body (its fetch pauses the body and follows redirects) has no match here: this fetch never pauses and never follows, so libcurl hands a 3xx body to the write callback like any other. The one rule both backends need: a status outside 200 to 299 is `MFD_FETCH_HTTP_STATUS` whatever happened to its body, a body past `max_bytes` included, so the status decides before the too-large flag. No cookie is kept or sent. Certificates are always checked: never turn that off.
- `*http_status` is the status as soon as one was read, on every result after that (OK, `MFD_FETCH_HTTP_STATUS`, `MFD_FETCH_TOO_LARGE`, and a timeout or stop during the body), and 0 when none came (name lookup, connect, TLS, a timeout or stop before the headers). Sprint 8 asks again after an hour when it is 0.
- The WinHTTP copy of Playlister's static `wait_for` must be named `await_callback`: after Sprint 5 the zero-sleep audit refuses `wait_for(` in `src/`. Neither backend uses `Sleep(`.
- The fetch files never call `obs_log` (test-fetch links only `OBS::libobs`, not `plugin-support`).
- libcurl: `CURLOPT_QUICK_EXIT` (libcurl 7.87 and later) lets the close return without waiting for libcurl's name-lookup thread; without it an exit during a lookup waits until the system's resolver gives up, past Sprint 8's 1 s.
- `src/core` is pure C17 with no OBS (R-TST-1): the version code goes there; the JSON and the file need libobs and go in `src/obs`.
- The file is `update-check.json` in OBS's plugin config folder, never global.json (saving that ends the scene-collection migration B-04).
- No test talks to the internet: test-fetch runs its own HTTP server on 127.0.0.1.

**Steps**
1. New `src/core/version.h` and `src/core/version.c`: Playlister's, prefix swapped (`MFD_VERSION_TEXT_SIZE`, `mfd_version_parse`, `mfd_version_format`, `mfd_version_is_newer`), with Midi Fadester's licence header (copy it from `src/core/mfd-text.c`).
2. New `src/obs/mfd-fetch.h` (C, `extern "C"` guards, `<stdbool.h>`, `<stddef.h>`, `<stdint.h>`): `enum mfd_fetch_result { MFD_FETCH_OK, MFD_FETCH_CANCELLED, MFD_FETCH_TIMEOUT, MFD_FETCH_HTTP_STATUS, MFD_FETCH_TOO_LARGE, MFD_FETCH_REFUSED, MFD_FETCH_NETWORK_ERROR };`; `static inline const char *mfd_fetch_result_name(enum mfd_fetch_result result)` in this header (English, for the log; "unknown" for anything else), so it needs no .c file of its own; `struct mfd_fetch_stop;` with `mfd_fetch_stop_create`, `mfd_fetch_stop_set`, `mfd_fetch_stop_is_set`, `mfd_fetch_stop_destroy`; `struct mfd_fetch_request { const char *url; const char *user_agent; const char *accept; struct mfd_fetch_stop *stop; uint32_t connect_ms; uint32_t total_ms; size_t max_bytes; };`; `enum mfd_fetch_result mfd_fetch_get(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status)`. Its comment says, and both backends do, in this order before any network call: when `body`, `size` and `http_status` are not NULL they are set to NULL, 0 and 0 first; a NULL `req`, `body`, `size` or `http_status`, a NULL or empty `url`, `user_agent` or `accept`, or a `connect_ms`, `total_ms` or `max_bytes` of 0 is `MFD_FETCH_REFUSED` (a caller's mistake: the update check always fills them); a URL that is neither `http://` nor `https://` is `MFD_FETCH_REFUSED`; a `stop` that is set is `MFD_FETCH_CANCELLED` (`stop` may be NULL: then nothing can stop the call but `total_ms`). Once a status came, a stop or the deadline still wins: `MFD_FETCH_CANCELLED` or `MFD_FETCH_TIMEOUT`, with `*http_status` the status that came (as Playlister's silent cancel: a cancel is a cancel, whatever the status), and a status outside 200 to 299 is `MFD_FETCH_HTTP_STATUS` (WinHTTP answers it as soon as the status is read, without reading the body; libcurl when the transfer ends, so on libcurl a stop during such a body is CANCELLED with that status; Sprint 8 treats both the same way: a status came, the full day is kept); a 3xx is not followed; `*http_status` as in "Know this first"; `*body` is `bmalloc`'d and NUL-ended on OK only (else NULL), the caller `bfree`s it; never logs.
3. New `src/obs/mfd-fetch-winhttp.c`: first, before any WinHTTP call, the argument checks of step 2 in its order; a URL that starts with neither `http://` nor `https://` is `MFD_FETCH_REFUSED` (`WinHttpCrackUrl` itself fails on other schemes, which would read as a network error), and a stop already set is `MFD_FETCH_CANCELLED`. The stop is a manual-reset event (`CreateEventW(NULL, TRUE, FALSE, NULL)`). Port Playlister's `struct pl_fetch` fields (session, connect, request, completed, all_closed, open_handles, tracked, done_status, done_bytes, done_error, stop_event, deadline_ns, a 16 KiB buffer), its `on_status` as `on_fetch_status` (drop the REDIRECT case), `track`, `to_wide`, its `wait_for` as `await_callback`, its `failure` cut to: `ERROR_WINHTTP_TIMEOUT` is `MFD_FETCH_TIMEOUT`, `ERROR_WINHTTP_OPERATION_CANCELLED` is `MFD_FETCH_CANCELLED`, anything else `MFD_FETCH_NETWORK_ERROR` (a `WINHTTP_CALLBACK_STATUS_REQUEST_ERROR` goes through it), and its close (close request, connect, session; wait for `all_closed`; close the events). `deadline_ns` = `os_gettime_ns()` at the start of the call + `total_ms` * 1000000. Session: `WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC)`, `WinHttpSetTimeouts(session, connect_ms, connect_ms, total_ms, total_ms)`. `WinHttpCrackUrl` (a failure is `MFD_FETCH_REFUSED` too, and so is an `nScheme` other than `INTERNET_SCHEME_HTTP` or `INTERNET_SCHEME_HTTPS`); host, `nPort` and path (with its extra part) from it; `WinHttpConnect(session, host, parts.nPort, 0)`; `WinHttpOpenRequest(... L"GET", path, ..., secure ? WINHTTP_FLAG_SECURE : 0)` with `secure` = the scheme is HTTPS; `WINHTTP_OPTION_DISABLE_FEATURE` with `WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS`; send with the header `Accept: <accept>\r\n`; status by `WinHttpQueryHeaders` with `WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER` into `*http_status`; outside 200 to 299 is `MFD_FETCH_HTTP_STATUS`; read up to `max_bytes + 1` (more is `MFD_FETCH_TOO_LARGE`). Leave out Playlister's proxy settings, credentials, redirects, info and sniffing. Never cancel by closing handles from another thread: that races with the call.
4. New `src/obs/mfd-fetch-curl.c`: the stop is a struct with a `volatile bool` set through `os_atomic_set_bool` and read through `os_atomic_load_bool`. The argument checks of step 2, then a URL that starts with neither `http://` nor `https://` is `MFD_FETCH_REFUSED`, then a stop already set is `MFD_FETCH_CANCELLED`: all three before any curl call (no handle made, no connection: test case 8 counts the server's connections). `curl_global_init(CURL_GLOBAL_DEFAULT)` once, through `pthread_once`. An easy handle in a multi handle; `CURLOPT_URL`, `CURLOPT_USERAGENT`, `CURLOPT_HTTPHEADER` (the Accept line; the `curl_slist` lives until after `curl_easy_cleanup`, then `curl_slist_free_all`), `CURLOPT_FOLLOWLOCATION` 0, `CURLOPT_NOSIGNAL` 1, `CURLOPT_CONNECTTIMEOUT_MS` and `CURLOPT_TIMEOUT_MS` from the request, protocols http and https (`CURLOPT_PROTOCOLS_STR` "http,https" under `#if LIBCURL_VERSION_NUM >= 0x075500`, else `CURLOPT_PROTOCOLS` with `CURLPROTO_HTTP | CURLPROTO_HTTPS`), `CURLOPT_QUICK_EXIT` 1 under `#if LIBCURL_VERSION_NUM >= 0x075700` (as Playlister's fetch-curl.c), and a write callback that stops past `max_bytes` (a too-large flag, return 0). Loop, in this order each pass: stop set gives CANCELLED; past the deadline (start + `total_ms`) gives TIMEOUT; `curl_multi_perform`; done when nothing runs; else `curl_multi_poll(multi, NULL, 0, 100, NULL)` (100 ms slices, so a stop is seen within 100 ms). CANCELLED and TIMEOUT from the loop return with `*http_status` from `CURLINFO_RESPONSE_CODE` (0 when none came) and no body, whatever the status. `*http_status` from `CURLINFO_RESPONSE_CODE` (0 when none came). When the transfer finished, in this order: a status that came and is outside 200 to 299 is `MFD_FETCH_HTTP_STATUS` (before the too-large flag and the write error it causes); the too-large flag is TOO_LARGE; `CURLE_OPERATION_TIMEDOUT` is TIMEOUT; other errors NETWORK_ERROR. No cookie engine is turned on (`CURLOPT_COOKIEFILE` and `CURLOPT_COOKIEJAR` never set).
5. New `src/obs/mfd-update-check.h` and `src/obs/mfd-update-check.c`: Playlister's src/obs/update-check.h and .c, prefix swapped and Midi Fadester's values (see "Know this first"); `#include "core/version.h"` stays. Add Midi Fadester's own, with one-line comments: `#define MFD_UPDATE_CONNECT_MS 10000`, `#define MFD_UPDATE_TOTAL_MS 15000`, and `bool mfd_update_url_allowed(const char *url);`: true only when `url` starts with exactly `https://` (lower case) and has at least one character after it; NULL is false. The file never calls `obs_log`.
6. `CMakeLists.txt`: in the `if(OS_WINDOWS)` branch set `_update_fetch_backend` to `"${CMAKE_CURRENT_SOURCE_DIR}/src/obs/mfd-fetch-winhttp.c"` and `_update_fetch_libraries` to `winhttp`; in the `elseif(OS_MACOS)` branch `find_package(CURL REQUIRED)`, the curl file, and `CURL::libcurl`. After the MIDI `target_sources` / `target_link_libraries`, the same two lines for these. In the explicit `target_sources` list add `src/core/version.h`, `src/core/version.c`, `src/obs/mfd-fetch.h`, `src/obs/mfd-update-check.h`, `src/obs/mfd-update-check.c`.
7. `tests/CMakeLists.txt`: `midi_fadester_add_test(test-version test-version.c "${_core}/version.c")`; `midi_fadester_add_test(test-update-check test-update-check.c "${CMAKE_SOURCE_DIR}/src/obs/mfd-update-check.c" "${_core}/version.c")` with `target_compile_definitions(test-update-check PRIVATE "MFD_TEST_STORE_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/update-check-store\"")`; `midi_fadester_add_test(test-fetch test-fetch.c "${_update_fetch_backend}")` with `target_link_libraries(test-fetch PRIVATE ${_update_fetch_libraries})`, plus `ws2_32` on Windows (`if(OS_WINDOWS)`).
8. New `tests/test-version.c` and `tests/test-update-check.c`: Playlister's, prefix swapped, without `test_line_html`. Midi Fadester has no tests/test-common.h: use `fopen` for the hand-written store files, `os_mkdirs` / `os_unlink` / `os_rmdir` for the folder `MFD_TEST_STORE_DIR`, and drop `pl_test_no_crash_dialogs`. `main` starts by deleting what an earlier, stopped run may have left in `MFD_TEST_STORE_DIR` (`update-check.json`, `update-check.json.bak`, `update-check.json.tmp`, then the folder; a missing file is fine), then `os_mkdirs` it, and removes them again at the end. Keep the `bnum_allocs()` check. Add the `mfd_update_url_allowed` cases (Tests to write).
9. New `tests/test-fetch.c`: a cut of Playlister's loopback server (Read first), one listener only. Routes, each with `Content-Length` and `Connection: close`: `/ok` 200 with the body `hello` (and a counter of its hits); and a counter of every connection accepted (a total that never goes down, beside Playlister's live `connections` count); `/headers` 200 with the body `<Accept value>|<User-Agent value>` read from the request; `/redirect` `302 Found` with `Location: /ok` and the body `moved` (a 3xx with a body, as Playlister's new test sends); `/status/403`; `/big` 200 with 300 KiB of `b`; `/big-403` `403` with 300 KiB of `b`; `/hang-headers` (sends nothing until the server stops); `/hang-body` (test case 12). `main`: clear the eight proxy variables for the run and put them back at the end (Playlister's `set_environment` / `get_environment`), on macOS `signal(SIGPIPE, SIG_IGN)`, `start_server`, the cases, `stop_server` (no connection still open), and `bnum_allocs()` back where it started.
10. `TESTING.md`: add the three tests to the "rest" sentence ("`test-version`, `test-update-check` and `test-fetch`: the update check's version rules, its reply, its file and its https rule, and its request against a server inside the test on 127.0.0.1"); 118 tests becomes 121.
11. Format (rules, "Building" 6: clang-format 17 on the new files in `src/` and `tests/`; gersemi on both CMake files); BOM, 0-byte, banned word; full ctest. No `docs/RELEASES.md` line yet: nothing is on screen (Sprint 10 writes it).

**New:** `src/core/version.h`, `src/core/version.c`, `src/obs/mfd-fetch.h`, `src/obs/mfd-fetch-winhttp.c`, `src/obs/mfd-fetch-curl.c`, `src/obs/mfd-update-check.h`, `src/obs/mfd-update-check.c`, `tests/test-version.c`, `tests/test-update-check.c`, `tests/test-fetch.c`, `update-check.json`, `MFD_VERSION_TEXT_SIZE`, `mfd_version_parse`, `mfd_version_format`, `mfd_version_is_newer`, `mfd_fetch_result`, `MFD_FETCH_OK`, `MFD_FETCH_CANCELLED`, `MFD_FETCH_TIMEOUT`, `MFD_FETCH_HTTP_STATUS`, `MFD_FETCH_TOO_LARGE`, `MFD_FETCH_REFUSED`, `MFD_FETCH_NETWORK_ERROR`, `mfd_fetch_stop`, `mfd_fetch_stop_create`, `mfd_fetch_stop_set`, `mfd_fetch_stop_is_set`, `mfd_fetch_stop_destroy`, `mfd_fetch_request`, `mfd_fetch_get`, `mfd_fetch_result_name`, `max_bytes`, `connect_ms`, `total_ms`, `on_fetch_status`, `await_callback`, `MFD_UPDATE_API_URL`, `MFD_UPDATE_PAGE_URL`, `MFD_UPDATE_ACCEPT`, `MFD_UPDATE_AGENT_NAME`, `MFD_UPDATE_PRODUCT`, `MFD_UPDATE_STORE_FILE`, `MFD_UPDATE_DAY_S`, `MFD_UPDATE_RETRY_S`, `MFD_UPDATE_MAX_REPLY`, `MFD_UPDATE_MAX_DEPTH`, `MFD_UPDATE_CONNECT_MS`, `MFD_UPDATE_TOTAL_MS`, `mfd_update_store`, `last_check`, `latest_seen`, `mfd_update_store_load`, `mfd_update_store_save`, `mfd_update_due`, `mfd_update_parse_reply`, `nesting_too_deep`, `mfd_update_url_allowed`, `_update_fetch_backend`, `_update_fetch_libraries`, `MFD_TEST_STORE_DIR`, the tests `test-version`, `test-update-check`, `test-fetch`.

**Keep as is**
- global.json and `mfd_engine_save_global_config`: untouched.
- The MIDI backends and `_midi_libraries`.
- `tests/test-shader-syntax.c`'s tokens: none may appear in the new `src/` files, comments included.

**Tests to write**
- `tests/test-version.c`: Playlister's cases, prefix swapped (among them `1.9.0 < 1.10.0`, `1.9.0 == v1.9.0`, `2.0.0 > 1.99.99`, and refusals of `1.9`, `1.9.0.1`, `1.9.0-rc1`, `v`, `V1.9.0`, empty, NULL, `01.2.3`, `65536.0.0`, ` 1.9.0`).
- `tests/test-update-check.c`: Playlister's reply, depth, store and due cases (not `test_line_html`), prefix swapped, the store in `MFD_TEST_STORE_DIR`. Among them, or added if its main lacks them: a `version` buffer of `MFD_VERSION_TEXT_SIZE - 1` gives false and leaves the buffer as it was; `{"tag_name":"1.10.0"}` passed with a size that stops before its closing `}` (no NUL after `size` bytes) gives false without reading past `size`. Plus `mfd_update_url_allowed`: `MFD_UPDATE_API_URL` true; `http://api.github.com/x`, `HTTPS://api.github.com/x`, `https://`, `ftp://x`, empty and NULL false.
- `tests/test-fetch.c`, every request with `connect_ms` 5000, `total_ms` 5000, `max_bytes` 256 KiB, accept `application/vnd.github+json`, agent `midi-fadester/test`, unless a case says otherwise:
  1. `/ok`: OK, status 200, body `hello`, size 5, NUL after it.
  2. `/headers`: OK, body exactly `application/vnd.github+json|midi-fadester/test`.
  3. `/redirect`: `MFD_FETCH_HTTP_STATUS`, status 302, body NULL, and `/ok`'s hit counter did not move (the redirect was not followed).
  4. `/status/403`: `MFD_FETCH_HTTP_STATUS`, status 403, body NULL. `/big-403`: `MFD_FETCH_HTTP_STATUS` (not TOO_LARGE), status 403, body NULL.
  5. `/big`: `MFD_FETCH_TOO_LARGE`, status 200, body NULL. With `max_bytes` = 300 KiB: OK and size 300 KiB.
  6. The stop: `/hang-headers` with `total_ms` 20000 and a stop that a second thread sets 300 ms after the call starts (Playlister's `set_later`): `MFD_FETCH_CANCELLED`, status 0, body NULL, and the call returns less than 1000 ms after the stop was set (`os_gettime_ns`).
  7. The timeout: `/hang-headers` with `total_ms` 1500: `MFD_FETCH_TIMEOUT`, status 0, after at least 1.4 s and less than 8 s.
  8. A stop set before the call: `MFD_FETCH_CANCELLED` at once, body NULL, and the server's count of accepted connections did not move.
  9. `ftp://127.0.0.1/x`: `MFD_FETCH_REFUSED`, status 0, body NULL.
  10. `mfd_fetch_result_name` of each result is a non-empty text.
  11. Argument rules, each `MFD_FETCH_REFUSED` with body NULL, size 0, status 0, and the accepted-connections count unchanged: `url` NULL; `url` ""; `accept` NULL; `user_agent` NULL; `connect_ms` 0; `total_ms` 0; `max_bytes` 0; and `mfd_fetch_get(NULL, &body, &size, &status)`.
  12. A stop during the body: add the route `/hang-body` (sends `HTTP/1.1 200 OK`, `Content-Length: 100`, the blank line and 10 bytes, then nothing until the server stops); stop set 300 ms after the call starts: `MFD_FETCH_CANCELLED`, status 200, body NULL, on both backends.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^test-version$|^test-update-check$|^test-fetch$"`, then the full ctest.

**Done when**
- That ctest line runs 3 tests, all pass, with no network but the loopback (they pass with the network cable out).
- `test-shader-syntax` passes (no forbidden token in the new files).

**If something doesn't fit:** the stop (case 6) and the timeout (case 7) are required on both backends: Sprint 8's exit depends on them. If one loopback case can't be staged on one backend (for example a runner sends WinHTTP's loopback request through a proxy), skip that case on that backend with a printed reason, keep it on the other, and log it. If `/headers` can't read a header back, drop that case and log it. Never cancel by closing WinHTTP handles from another thread.

#### Sprint 8: the update check on libobs's task queue, started and stopped with OBS

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1` and the Playlister plan of 2026-12-18. Expect to adjust them.

**What people will see:** nothing on screen yet. When OBS has finished loading, Midi Fadester asks GitHub for its newest version if the last question is a day old, and keeps the answer; OBS's log says so in one line. A check that got no answer at all (no network yet) is tried again at the first moment an hour or more later. OBS's exit stops it within 1 s.

**Needs first:** Sprint 7 (and so Playlister's update-check pull request merged).

**Read first**
- Playlister's files to copy, on obs-playlister's main: https://github.com/jbrick2070/obs-playlister/blob/main/src/obs/updater.h, https://github.com/jbrick2070/obs-playlister/blob/main/src/obs/updater.c, https://github.com/jbrick2070/obs-playlister/blob/main/tests/test-updater.c, https://github.com/jbrick2070/obs-playlister/blob/main/tests/check-update-wiring.cmake, and the wiring its pull request added to https://github.com/jbrick2070/obs-playlister/blob/main/src/plugin-main.c (`updater_event`, `g_updater_callback`).
- OBS 33.0.0's util/task.h and util/task.c (the copy the build fetched, under the repo's .deps folder): `os_task_queue_create`, `os_task_queue_queue_task`, `os_task_queue_wait`, `os_task_queue_destroy`. One thread per queue, default stack; tasks run one after another; destroy queues a stop behind the tasks already queued, then joins; wait blocks until every task queued before it has run. Exported by libobs; needs no `obs_startup`.
- `src/plugin-main.c` `obs_module_load`, `obs_module_unload` (no `obs_module_free_locale` here: `mfd_text_set_lookup(NULL)` is the last line of unload).
- `src/obs/mfd-engine.c` `mfd_engine_mark_ui_dirty`, `mfd_engine_lock`, `mfd_engine_unlock` (wakes the UI dispatcher at depth 0).
- `src/obs/mfd-update-check.h`, `src/obs/mfd-fetch.h` (Sprint 7); `src/plugin-support.h` (`PLUGIN_VERSION` is a `const char *` variable).

**Know this first**
- This card copies Playlister's updater (src/obs/updater.c and .h, `tests/test-updater.c`, `tests/check-update-wiring.cmake`) with `pl_` swapped for `mfd_` and `PL_` for `MFD_`: one queue made when the first check is due, one check is one task, a state lock and a save lock, the switch saved on the calling thread at the click, the retry an hour after a check with no HTTP status, the stop and `os_task_queue_destroy` at EXIT. If Playlister's merged files name something differently from this card, follow Playlister's name with the `mfd_` prefix, but keep the five functions Sprint 9 calls (`mfd_updater_moment`, `mfd_updater_enabled`, `mfd_updater_set_enabled`, `mfd_updater_newer`, `mfd_updater_set_latest_for_test`), and log the difference.
- Where Midi Fadester's copy differs, and only there:
  1. The fetch seam: `struct mfd_update_fetch_api { enum mfd_fetch_result (*get)(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status); };`, default `{mfd_fetch_get}`. The task calls `get` once instead of Playlister's open, info, read and close; the status is `*http_status`, the body is `bfree`d by the task.
  2. The stop: `mfd_fetch_stop_create`, `mfd_fetch_stop_set`, `mfd_fetch_stop_is_set`, `mfd_fetch_stop_destroy` (Sprint 7). One stop per open, set only by close, so no reset is needed.
  3. `mfd_updater_open(const char *store_path, const char *own_version, void (*on_change)(void *data), void *on_change_data)`: two more arguments. The task calls `on_change` after its save, outside both locks, when it changed `latest_seen` (that is: the switch is on and the stop is not set) and `on_change` is not NULL (test-ui-dialog opens with NULL). The plugin's `on_change` marks the engine's UI dirty; the engine's unlock wakes the UI dispatcher, which redraws the settings window and the dock (Sprint 9).
  4. The test hooks sit under `#ifdef MFD_ENGINE_TEST_HOOKS` (test-ui-dialog already defines it), with one more: `void mfd_updater_set_latest_for_test(const char *version);` writes `latest_seen` under the state lock (NULL clears it).
  5. The default clock is `(int64_t)time(NULL)` (Midi Fadester has no `pl_utc_now_ms`).
  6. The agent is built at open with `snprintf(agent, sizeof(agent), "%s/%s", MFD_UPDATE_AGENT_NAME, own_version)`: `"midi-fadester/" PLUGIN_VERSION` does not compile, because `PLUGIN_VERSION` is a variable.
  7. The https rule: the task calls `mfd_update_url_allowed(MFD_UPDATE_API_URL)` before the fetch; false logs `update check: refused a URL that is not https` (`LOG_WARNING`) and sends nothing; `last_check` keeps the full day.
  8. Not copied: Playlister's OBS harness changes (`tests/obs/run-harness.*`): Midi Fadester has no OBS harness in CI.
- Threads: the state lock is never held during a fetch, a file write or a queue call that waits; the save lock is held around each whole save (snapshot under the state lock, then write), so two saves never interleave and the newest state is written last. `mfd_updater_moment`, `mfd_updater_set_enabled` and `mfd_updater_close` run on OBS's UI thread (the frontend callback, the settings window, the dock, unload). `mfd_updater_close` is never called under the engine lock: the task's `on_change` takes that lock, and close waits for the task.
- The switch: in the file and in memory it is `enabled`, as Playlister's; `mfd_updater_enabled` is `open && store.enabled`. Turning it off saves at once and hides the line at once; a check already running goes on, but its answer is not kept. Turning it on starts nothing: the next moment asks if 24 h have passed.
- `last_check` is written when a check starts (the task saves first). When the check got no HTTP status (`*http_status` 0: name lookup, connect, TLS, timeout, or the stop at exit), it becomes the start `- MFD_UPDATE_DAY_S + MFD_UPDATE_RETRY_S`; any HTTP status (200, 3xx, 403, 429, 5xx, too large) keeps the full day.
- No timer and no sleep: the zero-timer audit (and after Sprint 5 the zero-sleep audit) reads `src/obs/mfd-updater.c`.

**Steps**
1. New `src/obs/mfd-updater.h`: Playlister's src/obs/updater.h, prefix swapped, includes `"obs/mfd-fetch.h"` instead of Playlister's fetch header, with differences 1, 3 and 4 above: `struct mfd_update_fetch_api`, `mfd_updater_open`, `mfd_updater_is_open`, `mfd_updater_moment(void)`, `mfd_updater_enabled`, `mfd_updater_set_enabled(bool on)`, `mfd_updater_newer(char *version, size_t size)`, `mfd_updater_close`, and under `MFD_ENGINE_TEST_HOOKS` `mfd_updater_use_fetch_api`, `mfd_updater_set_clock_for_test`, `mfd_updater_wait_for_test` (`os_task_queue_wait` on the queue when there is one, outside the state lock; at once when there is none), `mfd_updater_set_latest_for_test`.
2. New `src/obs/mfd-updater.c`: Playlister's src/obs/updater.c, prefix swapped, with differences 1 to 7: the state (`state_lock`, `save_lock`, `open`, `store`, `path`, `own`, `agent[64]`, `checking`, `queue`, `stop`, the fetch table, the clock, `on_change` and its data), `save_store`, open, moment, `check_task`, set_enabled, newer, close. In `check_task` the request is `{MFD_UPDATE_API_URL, agent, MFD_UPDATE_ACCEPT, stop, MFD_UPDATE_CONNECT_MS, MFD_UPDATE_TOTAL_MS, MFD_UPDATE_MAX_REPLY}`; the rest as Playlister's card now has it (its Sprint 2 steps 3 to 9), with the log level of each line (rules, "Building" 7):
   - `mfd_updater_open`: when `mfd_fetch_stop_create` gives NULL, `LOG_WARNING` `update check: could not start` and return false.
   - `mfd_updater_moment`, under `state_lock`, when open, on, not `checking` and due: when `queue` is NULL, `queue = os_task_queue_create()`; still NULL: `LOG_WARNING` `update check: could not start its thread`, return. Keep the old `store.last_check`, set `checking`, set `last_check` to the clock, call `os_task_queue_queue_task(queue, check_task, NULL)`; when it returns false, put the old `last_check` back, clear `checking`, and `LOG_WARNING` `update check: could not queue the check`.
   - `save_store`: a false save is `LOG_WARNING` `update check: could not write <path>`.
   - `check_task`: `save_store()` first, then `LOG_INFO` `update check: asking GitHub for the newest version`, then the fetch. The answer, under `state_lock` except the log lines: `MFD_FETCH_CANCELLED` logs nothing, whatever the status (a stop during the body comes with status 200); its `last_check` follows the next two rules like any result. Status 0: `last_check` = the start `- MFD_UPDATE_DAY_S + MFD_UPDATE_RETRY_S`, and `LOG_WARNING` `update check: no answer; trying again in an hour` (not for CANCELLED). Another result than OK with a status (not CANCELLED): `LOG_WARNING` `update check: failed (<mfd_fetch_result_name>, HTTP status <status>)`; the full day. A body `mfd_update_parse_reply` refuses: `LOG_WARNING` `update check: the reply had no usable version`. Else `LOG_INFO` `update check: the newest version is <x.y.z>`, copied to `latest_seen` only when on and the stop is not set.
   - The body is parsed only on OK, so a CANCELLED with status 200 (body NULL) never reaches "no usable version". Then clear `checking`, `save_store()`, `bfree` the body, and call `on_change` when `latest_seen` changed.
3. `CMakeLists.txt` `target_sources`: `src/obs/mfd-updater.h` and `src/obs/mfd-updater.c` after `src/obs/mfd-update-check.c`.
4. `tests/CMakeLists.txt`: `midi_fadester_add_test(test-updater test-updater.c "${CMAKE_SOURCE_DIR}/src/obs/mfd-updater.c" "${CMAKE_SOURCE_DIR}/src/obs/mfd-update-check.c" "${_core}/version.c" "${_update_fetch_backend}")`, `target_compile_definitions(test-updater PRIVATE MFD_ENGINE_TEST_HOOKS "MFD_TEST_STORE_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/updater-store\"")`, `target_link_libraries(test-updater PRIVATE plugin-support ${_update_fetch_libraries})`. And `add_test(NAME check-update-wiring COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-update-wiring.cmake")` after the check-thread-rules tests.
5. New `tests/test-updater.c` (Tests to write).
6. New `tests/check-update-wiring.cmake`: Playlister's, with Midi Fadester's checks, each failure a `FATAL_ERROR` that names what is missing: `src/plugin-main.c` has `OBS_FRONTEND_EVENT_FINISHED_LOADING`, `mfd_updater_moment();`, `OBS_FRONTEND_EVENT_EXIT` and `obs_module_config_path(MFD_UPDATE_STORE_FILE)`; in the body of `obs_module_unload`, `mfd_updater_close();` comes before `mfd_engine_shutdown();`. `src/obs/mfd-updater.c` has `os_task_queue_create(` and `os_task_queue_destroy(`, and none of `mfd_text(`, `obs_module_text(`, `os_sleep`, `Sleep(`, `pthread_create(`. Files read with CR removed.
7. Build and run `ctest ... -R "^check-update-wiring$"`: it must fail (nothing in `src/plugin-main.c` yet). Log it.
8. `src/plugin-main.c`: include `<obs-frontend-api.h>`, `"obs/mfd-updater.h"` and `"obs/mfd-update-check.h"`. Add `static bool g_updater_callback;`, a static `update_check_changed(void *data)` that does `struct mfd_engine *eng = mfd_engine_get(); mfd_engine_lock(eng); mfd_engine_mark_ui_dirty(eng, false); mfd_engine_unlock(eng);`, and `static void updater_event(enum obs_frontend_event event, void *unused)`: `OBS_FRONTEND_EVENT_FINISHED_LOADING` calls `mfd_updater_moment();`; `OBS_FRONTEND_EVENT_EXIT` calls `mfd_updater_close();`, then `obs_frontend_remove_event_callback(updater_event, NULL);` and clears the flag.
9. `obs_module_load`, after `mfd_hotkeys_register();`: `char *store = obs_module_config_path(MFD_UPDATE_STORE_FILE);`, `if (store) mfd_updater_open(store, PLUGIN_VERSION, update_check_changed, NULL);`, `bfree(store);`, then `obs_frontend_add_event_callback(updater_event, NULL);` and set the flag. `obs_module_unload`, as its first lines: remove the callback when the flag is set (clear it), then `mfd_updater_close();` (before `mfd_engine_shutdown`, because `on_change` uses the engine).
10. `TESTING.md`: add `test-updater` ("the update check against a stand-in fetch on libobs's task queue: on, off, the 24 h rule, the hour after no answer, the answer kept, a restart, the stop within 1 s") and `check-update-wiring` ("the update check is opened, asked after OBS loads and closed at exit and before the engine stops") to the "rest" sentence; 121 tests becomes 123.
11. Format (rules, "Building" 6: clang-format 17 on `src/obs/mfd-updater.h`, `src/obs/mfd-updater.c`, `src/plugin-main.c` and `tests/test-updater.c`; gersemi on both CMake files and `tests/check-update-wiring.cmake`); BOM, 0-byte, banned word; full ctest.

**New:** `src/obs/mfd-updater.h`, `src/obs/mfd-updater.c`, `tests/test-updater.c`, `tests/check-update-wiring.cmake`, `mfd_update_fetch_api`, `mfd_updater_open`, `mfd_updater_is_open`, `mfd_updater_moment`, `mfd_updater_enabled`, `mfd_updater_set_enabled`, `mfd_updater_newer`, `mfd_updater_close`, `mfd_updater_use_fetch_api`, `mfd_updater_set_clock_for_test`, `mfd_updater_wait_for_test`, `mfd_updater_set_latest_for_test`, `state_lock`, `save_lock`, `save_store`, `check_task`, `updater_event`, `g_updater_callback`, `update_check_changed`, `wait_entered`, the tests `test-updater` and `check-update-wiring`.

**Keep as is**
- The engine's own frontend callback (`on_frontend_event` in `src/obs/mfd-engine.c`): the updater has its own and does not need the engine's, the dock or the settings window.
- The rest of the shutdown order in `obs_module_unload`.
- The engine and the UI code: this card adds the module and its wiring in `src/plugin-main.c` only.

**Tests to write**
- `tests/test-updater.c`: Playlister's cases, prefix swapped, with a stand-in `struct mfd_update_fetch_api` whose `get` counts calls, keeps the last request it saw, and returns a result, a status and a body the test sets. The body it returns is a `bstrdup` copy (the task `bfree`s it), and NULL when the result is not OK. Its "hang" mode sets an "entered" flag, then looks at `mfd_fetch_stop_is_set(req->stop)` every 1 ms (`os_sleep_ms(1)`; tests are not audited) for up to 30000 ms and returns `MFD_FETCH_CANCELLED` with status 0. A clock the test sets; `on_change` a counter. Own version "1.9.0". The store file is in `MFD_TEST_STORE_DIR`; `main` first deletes what an earlier, stopped run may have left there (the file, its `.bak` and `.tmp`, the folder) and makes the folder again. Each case that opens closes before the next open (close frees the path), and each failure case moves the clock 86400 on first (or starts from a fresh file), so it is due. After each `mfd_updater_moment`, `mfd_updater_wait_for_test()` runs before the test looks. In this order:
  1. Off: a store file with `{"enabled": false}`; open; moment: 0 calls; `mfd_updater_newer` false; close.
  2. Fresh: delete the file; clock T = 1800000000; open; `mfd_updater_enabled` true; reply `{"tag_name":"1.10.0"}`; moment: 1 call, to `MFD_UPDATE_API_URL`, with user agent "midi-fadester/1.9.0", accept `MFD_UPDATE_ACCEPT`, `connect_ms` 10000, `total_ms` 15000, `max_bytes` `MFD_UPDATE_MAX_REPLY` and a stop; `mfd_updater_newer` true with "1.10.0"; `on_change` called once.
  3. Clock + 3600: moment: still 1 call. Clock + 86400 from the first: 2 calls. Clock set back below the last check: 3 calls.
  4. Each of these leaves `latest_seen` at "1.10.0", `mfd_updater_newer` true and `on_change` not called again, and the next moment (clock + 86400 each time) adds exactly one call: `MFD_FETCH_HTTP_STATUS` with status 403; status 429; status 302; `MFD_FETCH_TOO_LARGE` with status 200; `MFD_FETCH_CANCELLED` with status 200 (a stop during the body: it keeps the full day too, and adds no warning: the test counts `LOG_WARNING` lines with `base_set_log_handler` (as `tests/test-help-url.c` does; `obs_log` goes through `blogva`), and the count does not move for this one); body `{`; body `{"tag_name":"1.10"}`.
  5. No answer, retry in an hour: clock + 86400 = S, result `MFD_FETCH_NETWORK_ERROR` with status 0, moment: one call more, and `mfd_update_store_load` of the file gives `last_check` = S - 86400 + 3600. Clock S + 3599: no call. Clock S + 3600: one call more (answer 403 now). Clock S + 7200: no call (an HTTP status kept the day).
  6. Same and older: clock + 86400 before each, reply "1.9.0", then "v1.8.5": `mfd_updater_newer` false after each.
  7. Restart: reply "1.10.0", clock + 86400, moment: one call more; close; the file has `last_check` equal to the clock and `latest_seen` "1.10.0". Open again with the clock 60 s later: `mfd_updater_newer` true at once, and a moment adds no call.
  8. Switch: `mfd_updater_set_enabled(false)`: `mfd_updater_newer` false at once, and `mfd_update_store_load` of the file at once (no wait) has `enabled` false: the click saved it. A moment a day later adds no call. Close; open; `mfd_updater_enabled` false; `mfd_updater_set_enabled(true)`: `mfd_updater_newer` true again; clock + 86400, moment: exactly one call more.
  9. Deep JSON: a body of 2000 `[`, clock + 86400, moment: no crash, `mfd_updater_newer` unchanged, one call more.
  10. Stop: "hang" mode, clock + 86400 = H, moment; `wait_entered()` polls the "entered" flag every 10 ms (`os_sleep_ms(10)`) for up to 5000 ms and must be true. `mfd_updater_close` returns in under 1000 ms (`os_gettime_ns`); the stand-in saw its stop set; the file's `last_check` is H - 86400 + 3600 (a stop has no status).
  11. After that close: a moment adds no call; `mfd_updater_newer` false; a second `mfd_updater_close` does nothing.
  12. Lazy queue: write `{"enabled": false}`; open; moments; close: 0 calls, and `mfd_updater_wait_for_test()` returned at once each time (no queue was made).
  13. `bnum_allocs()` is back where it started; the files and the folder are removed, `update-check.json.bak` and `update-check.json.tmp` included.
- `check-update-wiring`: fails at step 7, before the wiring in `src/plugin-main.c` (steps 8 and 9), passes after.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^test-updater$|^check-update-wiring$|^test-update-check$"`, then the full ctest.

**Done when**
- `test-updater` passes every case above (the stop case under 1 s) and `check-update-wiring` passes.
- `Select-String -Path src/obs/mfd-updater.c -Pattern 'pthread_create','os_sleep','Sleep(','QTimer' -SimpleMatch` prints nothing; `test-shader-syntax` passes.

**If something doesn't fit:** as Playlister's card: if `os_task_queue_wait` can't be used from the test, give the test a "done" counter that `check_task` bumps under `MFD_ENGINE_TEST_HOOKS` and poll it like `wait_entered`, and log it. If `os_task_queue_*` can't be linked on one platform, keep the same design with one `pthread_create` thread per check (started by the moment, joined by the next moment and by close), log it as a difference from the design, drop `pthread_create(` from the grep and from check-update-wiring, and keep every test.

#### Sprint 9: the switch, the line and the Download button

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** when a newer Midi Fadester is out, a quiet line "Midi Fadester 1.9.0 is out." with a **Download** button, at the top of **Tools → Midi Fadester** (below the notices, above the tabs) and on the Fadester Desk dock below the controller line. **Check for updates once a day** on the **Advanced** tab turns it all off.

**Needs first:** Sprint 8.

**Read first**
- `src/ui/mfd-settings-dialog.cpp`: the constructor's banners (`no_layout_banner_`, `studio_note_widget_`, `stream_deck_companion_card_`, then `main_tabs_`), `refresh_from_engine` ("One bar at a time (U1-10)"), `open_help_page`, `btn_help` (its style), `desk_video_check_` (built, connected, synced in `refresh_advanced_tab`), `rebuilding_adv_table_`, `mfdPlainLabels`.
- `src/ui/mfd-desk-dock.cpp`: `MfdDeskDock` members, `makeButton`, `kButtonHeight` (28), `presence_` (built after the status row), `MfdDeskDock::refresh` (`setLabel(presence_, ...)`), `MfdDeskDock::showEvent`, `mfd_help_open_page_qt`.
- `tests/test-ui-dialog.cpp`: the first-run notice checks (`fr_banner`), `mfd_desk_dock_set_help_hooks_for_test`, the dock's every-language loop ("five looks", 560 and 380 px), the wrapped-label checks for `mfdDeskStatus` / `mfdDeskPresence`.
- `tests/CMakeLists.txt` the `test-ui-dialog` target; `tests/check-locale-keys.cmake` (English in code equals `data/locale/en-US.ini`).

**Know this first**
- The row is outside the one-bar chain on purpose: under the Stream Deck card or the Studio Mode note it would stay hidden for weeks.
- The line is plain text: a label and a button, no link markup (`mfdPlainLabels` turns labels to plain text).
- The every-language loop skips hidden widgets: the update line must be made visible for it (`mfd_updater_set_latest_for_test`), or the loop proves nothing.
- `mfd_updater_enabled` and `mfd_updater_newer` are false until `mfd_updater_open` (Sprint 8), so test-ui-dialog opens the updater itself, with own version "1.0.0", a store file that is not due (its `last_check` equals the test's clock) and a stand-in fetch that only counts: `mfd_updater_moment` from the window and the dock then starts nothing, and the counter must stay 0.

**Steps**
1. `data/locale/en-US.ini`, after `Dialog.DeskVideo=`: `Update.CheckDaily="Check for updates once a day"`, `Update.Available="%1 %2 is out."`, `Update.Download="Download"`.
2. The 12 other files in `data/locale`, after their `Dialog.DeskVideo=` line, in this order (CheckDaily, Available, Download): de-DE "Einmal täglich nach Updates suchen", "%1 %2 ist erschienen.", "Herunterladen"; es-ES "Buscar actualizaciones una vez al día", "Ya está disponible %1 %2.", "Descargar"; fr-FR "Rechercher les mises à jour une fois par jour", "%1 %2 est disponible.", "Télécharger"; it-IT "Cerca aggiornamenti una volta al giorno", "È disponibile %1 %2.", "Scarica"; ja-JP "1日に1回アップデートを確認する", "%1 %2 が公開されました。", "ダウンロード"; ko-KR "하루에 한 번 업데이트 확인", "%1 %2 버전이 나왔습니다.", "다운로드"; nl-NL "Eén keer per dag op updates controleren", "%1 %2 is uit.", "Downloaden"; pt-BR "Procurar atualizações uma vez por dia", "%1 %2 já está disponível.", "Baixar"; ru-RU "Проверять обновления раз в день", "Вышел %1 %2.", "Скачать"; tr-TR "Güncellemeleri günde bir kez denetle", "%1 %2 çıktı.", "İndir"; zh-CN "每天检查一次更新", "%1 %2 已发布。", "下载"; zh-TW "每天檢查一次更新", "%1 %2 已發布。", "下載". UTF-8 without BOM.
3. `src/ui/mfd-settings-dialog.cpp`: include `obs/mfd-updater.h` and `obs/mfd-update-check.h`; members `QWidget *update_row_ = nullptr;`, `QLabel *update_text_ = nullptr;`, `QCheckBox *update_check_ = nullptr;` next to `stream_deck_companion_card_` and `desk_video_check_`.
4. Constructor, after the `btn_sd_dismiss` connect and before "Main Tab Widget": `update_row_ = new QWidget(this)` named `mfdUpdateRow` with a `QHBoxLayout` (margins 12, 4, 12, 4; spacing 10); `update_text_` a `QLabel` named `mfdUpdateText`, word wrap, style `color: #94a3b8;`, stretch 1; a `QPushButton` named `mfdUpdateDownloadBtn` with `mfdText("Update.Download", "Download")`, `PointingHandCursor`, `btn_help`'s style sheet, `destinationUrl` property `MFD_UPDATE_PAGE_URL`, clicked → `open_help_page(this, QStringLiteral(MFD_UPDATE_PAGE_URL))`; `update_row_->hide(); root->addWidget(update_row_);`.
5. New member function `void refresh_update_row()`: `char v[MFD_VERSION_TEXT_SIZE]`; when `mfd_updater_newer(v, sizeof(v))`, set `update_text_` to `mfdFill(mfdText("Update.Available", "%1 %2 is out."), {QStringLiteral(MFD_UPDATE_PRODUCT), QString::fromUtf8(v)})` (only when it differs); `update_row_->setVisible(<that result>)`. Call it in `refresh_from_engine` right after `stream_deck_companion_card_->setVisible(...)`.
6. Advanced tab, right after `root->addWidget(desk_video_check_);`: `update_check_ = new QCheckBox(mfdText("Update.CheckDaily", "Check for updates once a day"), adv_tab);` named `mfdAdvUpdateCheck`, style `color: #e2e8f0;`, added to `root`.
7. After the `desk_video_check_` connect: `update_check_` toggled → when not `rebuilding_adv_table_`: `mfd_updater_set_enabled(checked); refresh_update_row(); mfd_desk_dock_refresh();` (turning it on starts nothing: the next moment asks).
8. `refresh_advanced_tab`, after the `desk_video_check_` sync: `if (update_check_) {` block signals, `setChecked(mfd_updater_enabled())`, unblock `}`.
9. Constructor end, after `refresh_from_engine();`: `mfd_updater_moment();`.
10. `src/ui/mfd-desk-dock.cpp`: include `obs/mfd-updater.h` and `obs/mfd-update-check.h`; members `QLabel *update_line_ = nullptr;` and `QPushButton *update_btn_ = nullptr;` next to `presence_`.
11. Dock constructor, right after `root->addWidget(presence_);`: a `QHBoxLayout` with `update_line_` (named `mfdDeskUpdate`, word wrap, style `color: #94a3b8;`, stretch 1) and `update_btn_ = makeButton(mfdText("Update.Download", "Download"), 80, kButtonHeight)` (named `mfdDeskUpdateBtn`, text `mfdText("Update.Download", "Download")`, `setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed)`, clicked → `mfd_help_open_page_qt(this, MFD_UPDATE_PAGE_URL)`); both hidden; `root->addLayout(<that layout>)`.
12. `MfdDeskDock::refresh`, after the presence update: the same text as step 5 through `setLabel(update_line_, ...)`, and `setVisible` on both widgets only when it changes.
13. `MfdDeskDock::showEvent`, after `refresh();`: `mfd_updater_moment();`.
14. `tests/CMakeLists.txt` `test-ui-dialog`: add `"${CMAKE_SOURCE_DIR}/src/obs/mfd-updater.c"`, `"${CMAKE_SOURCE_DIR}/src/obs/mfd-update-check.c"`, `"${_core}/version.c"` and `"${_update_fetch_backend}"` to its sources, `${_update_fetch_libraries}` to its `target_link_libraries`, and `"MFD_TEST_STORE_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/ui-updater-store\""` to its `target_compile_definitions` (beside `MFD_ENGINE_TEST_HOOKS`).
15. `tests/test-ui-dialog.cpp`: the tests below.
16. `TESTING.md` row 11 (`test-ui-dialog`): "the update line and its Download button in the settings window (outside the one-bar chain) and on the dock (all 13 languages at 380 and 560 px), and the Advanced tab's switch". Count stays 123.
17. Format (clang-format 17 on the two UI files and the test; gersemi on the CMake file); BOM, 0-byte, banned word; full ctest (check-locale-keys and check-locale-files included).

**New:** the locale keys Update.CheckDaily, Update.Available and Update.Download, `update_row_`, `update_text_`, `update_check_`, `refresh_update_row`, `mfdUpdateRow`, `mfdUpdateText`, `mfdUpdateDownloadBtn`, `mfdAdvUpdateCheck`, `update_line_`, `update_btn_`, `mfdDeskUpdate`, `mfdDeskUpdateBtn`.

**Keep as is**
- The one-bar chain (first run, no layout, Studio Mode, Stream Deck card) and its comment: the update row is not part of it.
- `desk_video_check_` and the other Advanced controls; the dock's status row, `presence_` and the Studio Mode note.
- The existing dock checks: every visible button 28 px or more; the de-DE and ru-RU screenshots (they now also show the line).

**Tests to write**
- Set-up, at the start of `main` (before any window is built): make the folder `MFD_TEST_STORE_DIR`, write `update-check.json` there with `{"enabled": true, "last_check": 1800000000}`, `mfd_updater_set_clock_for_test` with a clock that always returns 1800000000, `mfd_updater_use_fetch_api` with a stand-in whose `get` only counts and returns `MFD_FETCH_NETWORK_ERROR`, then `mfd_updater_open(<that file>, "1.0.0", NULL, NULL)`. At the end of `main`: the stand-in's counter is 0, `mfd_updater_close()`, and the file, its `.bak` and `.tmp` and the folder are removed.
- Settings window, after the first-run checks while `fr_banner` is shown: `mfd_updater_set_latest_for_test("99.0.0")`, mark the engine's UI dirty (`mfd_engine_mark_ui_dirty(&eng, false)` under the lock), `pump_ui()`. `mfdUpdateRow` is not hidden while `fr_banner` is not hidden either; `mfdUpdateText` is "Midi Fadester 99.0.0 is out."; `mfdUpdateDownloadBtn` says "Download"; clicking it with the help hook set opens exactly `https://github.com/jbrick2070/midi-fadester/releases/latest`. Latest set to "1.0.0" (the own version the test opened with): the row is hidden. Back to 99.0.0, then `mfdAdvUpdateCheck` is checked; unchecking it makes `mfd_updater_enabled()` false and hides the row; checking it shows it again. End with the latest set to NULL.
- Dock, every-language loop: call `mfd_updater_set_latest_for_test("99.0.0")` before the loop and `(nullptr)` after it. In each look: `mfdDeskUpdate` and `mfdDeskUpdateBtn` are visible, the button is 28 px high or more and its text isn't cut (the loop's button check), and `mfdDeskUpdate`'s `heightForWidth(width())` is no more than its height (add it to the wrapped-label check, for all five looks).
- Dock: clicking `mfdDeskUpdateBtn` with the help hook set opens exactly the releases URL.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^test-ui-dialog$|^check-locale"`, then the full ctest.

**Done when**
- `test-ui-dialog`, `check-locale-keys` and `check-locale-files` pass; nothing in `desk_cut` for any of the 13 languages at 380 and 560 px.
- The de-DE and ru-RU dock screenshots the test saves show the line and the button whole (a picture).

**If something doesn't fit:** if the dock's line doesn't fit at 380 px in some language, put the button on its own row under the label (same names) and keep the 28 px height.

#### Sprint 10: the docs say what is sent, and why

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections. They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has written or run this code. The steps come from reading the code at commit `485bcc1`. Expect to adjust them.

**What people will see:** the README, the requirements and the release notes say that Midi Fadester asks GitHub once a day for its newest version, what is sent, and where to turn it off; R-MIDI-2 and R-I18N-3 match the code.

**Needs first:** Sprint 9.

**Read first**
- `REQUIREMENTS.md` rows `R-ID-5`, `R-PLAT-4`, `R-MIDI-2`, `R-THR-1`, `R-I18N-3`.
- `README.md` the paragraph that starts "No internet connection, account or other software is needed." (under the install steps).
- `src/ui/mfd-settings-dialog.cpp` `on_midi_ports_changed`, `queue_midi_ports_changed` (event-driven: `WM_DEVICECHANGE` on Windows, CoreMIDI's notification on macOS, no timer); `data/locale/en-US.ini` `Midi.Missing` ("%1 not connected").
- `src/vs/obs/text.h` `vs_text_format`; `tests/check-locale-files.cmake` `_vs_keys`; `tests/vs/check-locale-files.cmake`.
- `docs/RELEASES.md` the `## Unreleased` section; `TESTING.md` the count sentence.

**Know this first**
- R-MIDI-2 today promises "Disconnected — waiting for <name>" and a 2-second rescan; the code shows "<name> not connected" and looks again when the system reports a device change, or on **Reconnect**. The doc changes, not the code (BUG-3).
- R-I18N-3 says no translated text reaches printf as a format; Visual Sidechain's `vs_text_format` keys do, on purpose, checked by their own script. The doc records the exception; moving those keys is left for later (BUG-2).
- Don't touch the README's "current release" line: check-manifest counts it.

**Steps**
1. `REQUIREMENTS.md` `R-ID-5`: append "One exception, with its own switch: once a day Midi Fadester asks GitHub for the number of its newest release (`GET https://api.github.com/repos/jbrick2070/midi-fadester/releases/latest`, nothing else sent); **Check for updates once a day** on the **Advanced** tab turns it off. That is not telemetry: no ID and no data about the user or the machine."
2. `REQUIREMENTS.md` `R-PLAT-4`: append "For the update check only: WinHTTP (`winhttp`) on Windows and the system libcurl (`CURL::libcurl`) on macOS, behind `src/obs/mfd-fetch.h`."
3. `REQUIREMENTS.md` `R-THR-1`: the title becomes "Four-Thread Safety Contract", and a 4th item: "**Update check** (`src/obs/mfd-updater.c`): one libobs task queue thread (`os_task_queue_create`), made when the first check is due; one check is one task, at most once in 24 h (an hour after a check that got no answer), asked for after `OBS_FRONTEND_EVENT_FINISHED_LOADING` and when the settings window or the dock opens. The one HTTPS request runs with no lock held; `update-check.json` is saved under its own save lock; a new version wakes the UI through the engine's UI dispatcher. At `OBS_FRONTEND_EVENT_EXIT` the request is stopped and the queue destroyed (joined) within 1 s, before the engine stops."
4. `REQUIREMENTS.md` `R-MIDI-2`: replace the text of its last column (keep the row's ID cell and its `**Phase 1**` cell) with "**Disconnect & Reconnect Resilience:** If an open MIDI controller is unplugged (`MIM_CLOSE` on Windows, CoreMIDI's notification on macOS), the plugin closes the stale handle on the UI thread and the status says *"<name> not connected"*. It looks again whenever the system reports a device change (`WM_DEVICECHANGE` on Windows, CoreMIDI's notification on macOS: `on_midi_ports_changed`), with no timer, and **Reconnect** looks again at once."
5. `REQUIREMENTS.md` `R-I18N-3`: append "Exception: Visual Sidechain's texts read through `vs_text_format` (`src/vs/obs/text.h`) are printf formats on purpose. `vs-check-locale-files` holds each translation to the English conversions, a translation that doesn't match falls back to English, and `check-locale-files` skips those key families (`_vs_keys`). Moving them to `%1`..`%9` is left for later."
6. `README.md`: replace "No internet connection, account or other software is needed. Only Fadester Help needs the internet." with "No account or other software is needed. Only Fadester Help and the update check need the internet. Once a day Midi Fadester asks GitHub for the number of its newest version. Nothing else is sent; GitHub sees your IP address, as with any web page. Turn it off with **Check for updates once a day** in **Tools → Midi Fadester → Advanced**." The rest of the paragraph stays.
7. `docs/RELEASES.md` under `## Unreleased`, first: `- **Update check:** once a day Midi Fadester asks GitHub for the number of its newest version and, when a newer one is out, shows "Midi Fadester x.y.z is out." with a **Download** button in **Tools → Midi Fadester** and on the Fadester Desk dock. Nothing else is sent; GitHub sees your IP address. Turn it off with **Check for updates once a day** on the **Advanced** tab.`
8. `TESTING.md`: confirm the count sentence says 123 and `ctest --preset windows-x64 -C RelWithDebInfo -N` minus the `vs-` tests lists 123; fix the number to what the listing says.
9. BOM, 0-byte, banned word; full ctest (check-manifest reads the README).

**New:** nothing (text only).

**Keep as is**
- The README's "current release" sentence and its version (check-manifest).
- Every other requirement row; `docs/SCRIPTING.md`.
- The code: this card changes no source file.

**Tests to write**
- None new: this card is text. `check-manifest` and its fixture cases must still pass on the new README.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^check-manifest"`, then the full ctest.

**Done when**
- `Select-String -Path README.md -Pattern 'Only Fadester Help needs the internet' -SimpleMatch` prints nothing, and the README paragraph names **Check for updates once a day**.
- `REQUIREMENTS.md` has "Four-Thread Safety Contract", no "2-second rescan", and the `vs_text_format` exception.
- The card check passes.

**If something doesn't fit:** ship the README, R-ID-5, R-PLAT-4, R-THR-1 and the release note; leave R-MIDI-2 and R-I18N-3 for a follow-up and log it.

#### Sprint 11: Version 1.9.0 and the release-notes draft

**Rules first:** find "Midi Fadester plan, Sprints 1 to 10" and "Midi Fadester rules, Sprints 1 to 10" in this file and read those two sections (they cover this card too). They set the rounds, the testing, the limits and the push for this card.

**Not built yet.** Nobody has run these steps for this release. They follow how 1.8.0 was prepared (commit `c4921c2`, "Release 1.8.0", read at `485bcc1`) and the 1.8.0 release on GitHub (read with `gh release view 1.8.0 --repo jbrick2070/midi-fadester`, read only).

**What people will see:** a build of this branch says "Midi Fadester 1.9.0" in the settings window's title, on the dock and in OBS's log; the README and docs/RELEASES.md call 1.9.0 the current release; the release notes wait in update-kit/release-1.9.0/notes.md. No tag and no release yet: after the merge, Claude tags 1.9.0 and publishes on the owner's go, and the Suite release follows.

**Needs first:** Sprints 7 to 10 committed (in full, or their "If something doesn't fit" version); this is the last card of Round 3. Any of them BLOCKED: don't do this card, log `BLOCKED Sprint 11: Sprint N is blocked` and go on with the round's end. A BLOCKED Round 1 card: go on; the fix-count rule under "Know this first" says how.

**Read first**
- `buildspec.json` `version` ("1.8.0"); `cmake/common/bootstrap.cmake` (it reads the version from `buildspec.json` and configures again when the file changes).
- `git show c4921c2 -- buildspec.json README.md docs/RELEASES.md`: the 1.8.0 version change.
- `README.md`: the line `> **Which version is this page about?** Version 1.8.0 (see ...)` under `## Install`; the `## Releases` section, whose first entry is `**1.8.0** (2026-12-03) is the current release: ...`.
- `docs/RELEASES.md`: `## Unreleased` (Sprints 1 to 10) and `## 1.8.0 — 2026-12-03, the current release` with its one-sentence intro.
- `tests/check-manifest.cmake` (the README block) and `tests/CMakeLists.txt` `check-manifest`: the README must name `Version <PLUGIN_VERSION>` and hold exactly one `**<PLUGIN_VERSION>** (YYYY-MM-DD) is the current release:`.
- `.github/workflows/push.yaml` `create-release`: a tag that differs from `buildspec.json`'s version fails.
- The 1.8.0 release notes: `gh release view 1.8.0 --repo jbrick2070/midi-fadester --json body --jq .body` (read only: never `gh release create`, `edit` or `upload`).

**Know this first**
- The version lives in one file. `buildspec.json` feeds CMake, and from there `src/plugin-support.c.in` (`PLUGIN_VERSION = "@CMAKE_PROJECT_VERSION@"`), `cmake/common/manifest.json.in`, `cmake/windows/resources/installer-Windows.iss.in`, `cmake/windows/resources/resource.rc.in` and the macOS package files. The code shows `PLUGIN_VERSION` (settings window, dock, log, the vendor API's `version`); no code or test names 1.8.0. So no source, CMake or test file changes, and TESTING.md's count stays 123.
- The README is checked against the built version by `check-manifest`: `buildspec.json` and the README change in the same commit, or the card check fails.
- History stays: older entries in the README's Releases and in docs/RELEASES.md, TESTING.md's "1.7.0" dock example and its dated runs, `docs/APC40.md`'s "Companion 1.8.0 or later" (Companion's version, not this plugin's), the comment "1.8.0:" in `tests/test-ui-dialog.cpp`, and the seven `tests/fixtures/readme-*.md` files (they say 1.8.0 on purpose: each must fail on its own README fault; a version that differs only adds faults beside the one `expect-failure.cmake` looks for).
- There is no packaging step after the tag: no `packaging/` folder, no PKGBUILD; CI builds the Windows and macOS files from the tag.
- A 1.9.0 build shows no update line until GitHub has a version newer than 1.9.0.
- The date is the run's date (`(Get-Date).ToUniversalTime().ToString('yyyy-MM-dd')`). If the release is published on another day, Claude corrects the two dates then (the README entry and the `docs/RELEASES.md` heading; notes.md has none).
- The fix-count rule: the text below says "six fixes" (README entry, `docs/RELEASES.md` sentence, notes.md's first paragraph, and the pull request title in "Pushing" 6). When RUN-LOG.md has a `BLOCKED Sprint N` line for a Round 1 card (N from 1 to 6), write the number of Round 1 cards that went in, as a word ("five"), in every one of those places, and leave the blocked card's part out of the README's **Fixes** bullet and notes.md's `### Fixed` bullets.

**Steps**
1. `buildspec.json`: `"version": "1.8.0"` becomes `"version": "1.9.0"`. Nothing else in the file.
2. `README.md`, under `## Install`: `Version 1.8.0` becomes `Version 1.9.0` in the "Which version is this page about?" line; the rest of the line stays.
3. `README.md` `## Releases`: in the 1.8.0 entry, `**1.8.0** (2026-12-03) is the current release: adds` becomes `**1.8.0** (2026-12-03): adds` (its bullet stays). Above it, after the `## Releases` heading and its blank line, put this entry and a blank line, with `<date>` the run's date:

   ```
   **1.9.0** (<date>) is the current release: Midi Fadester tells you when a newer version is out, and six fixes from a code review make OBS close and run more cleanly.

   - **Update check:** once a day Midi Fadester asks GitHub for the number of its newest version and, when a newer one is out, shows a line with a **Download** button in **Tools → Midi Fadester** and on the Fadester Desk dock. Nothing else is sent. Turn it off with **Check for updates once a day** on the **Advanced** tab.
   - **Fixes:** OBS closes cleanly while the crossfader moves; pad lights and mix requests no longer hold up OBS's video thread; the first fader move no longer loads a filter on it; a Visual Sidechain filter can no longer crash on a late audio buffer; Blackout lets its black source go at once.
   ```

   Without the fence lines and the three spaces of indent. The fix-count rule applies.
4. `docs/RELEASES.md`: `## 1.8.0 — 2026-12-03, the current release` becomes `## 1.8.0 — 2026-12-03`. `## Unreleased` becomes `## 1.9.0 — <date>, the current release`, and right under it, before its bullets, one blank line, the sentence `Midi Fadester tells you when a newer version is out, and six fixes from a code review make OBS close and run more cleanly.` (the fix-count rule applies) and a blank line. The bullets from Sprints 1 to 10 stay as they are, the update-check bullet first (Sprint 10 put it there).
5. New update-kit/release-1.9.0/notes.md, UTF-8 without a BOM, LF line ends, written with `[IO.File]::WriteAllText` (plan, "Every run starts here" 2), exactly this text between the fence lines, without the fence lines and the indent. Its shape is the 1.8.0 release's: a bold first sentence, the install line, `### New`, the docs line, the Issues line. It has no `### Checksums` section: Claude adds that from the published files. The fix-count rule applies to its first paragraph and its `### Fixed` bullets.

   ```
   **Midi Fadester tells you when a newer version is out.** Once a day, Midi Fadester 1.9.0 asks GitHub for the number of its newest version, and shows a line with a **Download** button when there is a newer one. Six fixes from a code review make OBS close and run more cleanly. Visual Sidechain is part of Midi Fadester and is 1.9.0 too.

   Close OBS before installing. Needs OBS Studio 33.0.0 or newer, on 64-bit Windows or macOS 13.0 or newer.

   ### New
   - **Update check:** when a newer version is out, one line with a **Download** button in **Tools → Midi Fadester** and on the Fadester Desk dock; nothing otherwise. It sends one request to GitHub at most once a day, for the newest version's number, and nothing else; GitHub sees your IP address, as with any web page. Turn it off with **Check for updates once a day** on the **Advanced** tab.

   ### Fixed
   - **Closing OBS:** a crossfader move that arrives while OBS closes no longer reaches OBS's main window after it is gone.
   - **APC40 mkII lights and mix requests:** sent outside the video thread's work, so a slow MIDI driver or app no longer holds up OBS's video.
   - **First fader move:** the fade filter is made when a strip is set up, not on the first move.
   - **Visual Sidechain:** removing a filter can no longer crash on a late audio buffer; a shader filter whose audio analysis can't start says so and draws without audio.
   - **Blackout:** after a fade back, the black source is let go at once, also with the dock hidden.

   The full list is in [docs/RELEASES.md](https://github.com/jbrick2070/midi-fadester/blob/main/docs/RELEASES.md). The Mac package is unsigned and not notarized; the README's Install section says how to open it.

   Found a bug? Report it on [GitHub Issues](https://github.com/jbrick2070/midi-fadester/issues).
   ```

6. Check: `git grep -n "1\.8\.0" -- README.md buildspec.json` prints only the two lines of the README's 1.8.0 entry under `## Releases` (its first line and its bullet, which names Companion 1.8.0); `Select-String -Path README.md -Pattern 'is the current release' -SimpleMatch` prints exactly one line, the 1.9.0 one.
7. Stage (`git add -A`), the card check (the build configures again; `check-manifest` checks 1.9.0 against the built manifest and the README), the review with `$n = 11` and `$ids = "R-STD-1"` (rules, "Review"), commit `Sprint 11: Version 1.9.0 and the release-notes draft` (rules, "Building" 1). Then the round-end steps ("One round" steps 3 to 7) and "Pushing", which ends with the new title and `gh pr ready` ("Pushing" 6). Then stop.

**New:** update-kit/release-1.9.0/notes.md, the `## 1.9.0` heading, the README's 1.9.0 entry, the commit `Sprint 11: Version 1.9.0 and the release-notes draft`.

**Keep as is**
- Every source, CMake, test, fixture and workflow file; TESTING.md (its count stays 123; its dated history stays).
- No tag (`git tag` is never run), no `gh release` command but `view`, no push of `main`.

**Tests to write**
- None new: `check-manifest` already checks the version in the built manifest and the README.
- Run: `ctest --preset windows-x64 -C RelWithDebInfo --output-on-failure -R "^check-manifest"` (10 tests: `check-manifest` and its 9 fixture cases, all pass), then the full ctest.

**Done when**
- `check-manifest` and its 9 fixture cases pass with `PLUGIN_VERSION` 1.9.0, and the card check passes.
- update-kit/release-1.9.0/notes.md exists, has no BOM, and has no `### Checksums` section.

**If something doesn't fit:** if `check-manifest` refuses the README in a way step 3 doesn't explain, nothing is committed yet: `git restore --staged --worktree -- buildspec.json README.md docs/RELEASES.md` (`## Unreleased` stays as Sprints 1 to 10 left it), keep update-kit/release-1.9.0/notes.md, append `BLOCKED Sprint 11: <the check's message>` to RUN-LOG.md, and finish the round: `check-manifest` green at 1.8.0 counts as green ("One round" 6), and "Pushing" 6 keeps the Round 2 title. Claude raises the version after the merge.
