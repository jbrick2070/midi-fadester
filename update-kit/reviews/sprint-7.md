Midi Fadester's staged Sprint 7 diff has no real bugs that I could find. I reviewed it by reading only. I did not build it, run `ctest`, or run `clang-format` or `gersemi`. I could not check the macOS libcurl backend on a Mac, so it has only been read.

**Requirement rows**
- **R-ID-5 and R-PLAT-4:** both are waived until Sprint 10, so the update check's network calls and the new WinHTTP and libcurl links are not bugs. The https rule lives in `mfd_update_url_allowed`, as the plan says.
- **R-TST-1:** the version code is in `src/core`, uses only `stdio`, `stdint`, `stdbool` and `stddef`, and has no OBS include. All three tests are registered in `tests/CMakeLists.txt`.
- **R-STD-1:**
  - **File checks:** none of the 14 staged files has a BOM, is empty, or contains CR characters. The banned word is absent from them.
  - **Sleep and wait tokens:** `Sleep(`, `wait_for(` and `os_sleep_ms(` appear only in `tests/test-fetch.c`. `test-shader-syntax` audits `src/` only, so it is not affected. The WinHTTP wait is named `await_callback`, as the card requires.

**Sprint 7 steps**
- **Argument checks:** both fetch backends apply them in the order the plan gives, before any network call.
- **No redirects, no cookies:** a 3xx comes back as `MFD_FETCH_HTTP_STATUS`.
- **Status beats too-large:** a non-2xx status wins over the too-large flag. On libcurl this works because the write callback fails and the `code` check runs first.
- **Stop and timeout:** both keep `*http_status` set once a status was read.
- **Body limit:** a body of exactly `max_bytes` is accepted on both backends and one byte more is too large.

**Threading and ownership**
- **WinHTTP handles:** all asynchronous work runs on the calling thread, and handles are closed only there.
- **WinHTTP teardown:** `fetch` and its 16 KiB buffer are freed only after every `HANDLE_CLOSING` callback has fired. That callback copies the event handle before it decrements, and it never touches `fetch` after `SetEvent`.
- **WinHTTP unwinding:** every `goto done` path frees `host`, `object`, `agent` and `accept_hdr`. The URL parts are copied before `wide_url` is freed.
- **libcurl:** one easy handle on one multi handle, polled in 100 ms slices. It is cleaned up in the right order, and the header list outlives the easy handle. `curl_global_init` runs once through `pthread_once`.
- **Parsing and files:** `mfd_update_parse_reply` rejects a short output buffer before writing. It rejects a size of zero, an oversized reply, an embedded NUL and deep nesting. It parses from a NUL-ended copy that is freed on every path. The store load, save and due logic are correct, including a backwards clock and a negative `last_check`.

**Tests**
- **Plan coverage:** the 12 `test-fetch` cases match the card, and the extra cases in `test-update-check` and `test-version` match it too.
- **Server cleanup:** the loopback server asserts that every connection has closed.
- **Allocations:** each test checks that `bnum_allocs()` is back where it started.
- **CMake order:** `_update_fetch_backend` and `_update_fetch_libraries` are set before `add_subdirectory(tests)`, so the test targets see them.

VERDICT: PASS — no real bugs found in the staged diff.
