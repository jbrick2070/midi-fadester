I found no real bugs in `git diff --cached`. I did not run a build, `ctest` or `check-manifest`. This review was read-only, and the card check belongs to the committing run.

**What the diff does.** It touches four files: `buildspec.json`, `README.md`, `docs/RELEASES.md` and the new `update-kit/release-1.9.0/notes.md`. No source, CMake or test file changes, so threading, locking and ownership don't come into it.

**Sprint 11 coverage.** I compared each file against steps 1–5 of the card:
- `buildspec.json` changes only the version line, from 1.8.0 to 1.9.0.
- `README.md` changes the "Which version is this page about?" line to 1.9.0. The old entry becomes `**1.8.0** (2026-12-03): adds…`, with its bullet kept. The new 1.9.0 entry sits above it, worded as the card gives.
- `docs/RELEASES.md` renames `## Unreleased` to `## 1.9.0 — 2026-12-19, the current release` and adds the one-sentence summary. It drops "the current release" from the 1.8.0 heading and leaves the existing bullets in place.
- `notes.md` matches the card's text and has no `### Checksums` section.
- The date 2026-12-19 matches `date -u`, which the card says to use.
- `RUN-LOG.md` has no `BLOCKED` line, so "six fixes" is right.

**Version and README check.** The card's step 6 `1.8.0` grep over README and `buildspec.json` would print only the two lines of the 1.8.0 entry. Old-version mentions that remain (`docs/APC40.md`, the test comment, the fixtures) are the ones the card says to keep. `buildspec.json` and the README change together in the same staged commit, as the card requires.

**R-STD-1.**
- All four staged files are UTF-8 with no BOM, no CR bytes and no 0-byte file.
- The banned word doesn't appear in the diff, and I saw no profanity.
- The staged copies end with a single LF.
- I did not run `clang-format` or `gersemi`; no code or CMake file is touched.
- The diff changes no code, so there is no code change to trigger the "run `ctest` after every change" rule, though the card still asks for the full run.
- `update-kit/RUN-LOG.md` is modified but unstaged, which is fine for a log.
- The push rule (one attempt, `HEAD == origin/main`) applies at push time, not to this diff.

VERDICT: PASS — no bugs found; the staged Sprint 11 diff matches its card and meets the R-STD-1 hygiene rules I could check by reading.
