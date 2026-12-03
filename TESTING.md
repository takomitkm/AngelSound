# Test strategy and failure-mode inventory

This file is the risk register required by the writing-tests workflow. Each
test binds to one or more numbered failure modes (FM). A test that cannot be
bound to a row below should not exist; a row with no test must carry a reason.

Red/green calibration and run history are recorded at the bottom; update them
when a test or a fix changes.

## Tested object

- `angelsound_common`: `wav`, `practice`, `recordlist`, `storage_pure`, `ui_layout`
  (pure C, no SDL device needed); `audio_format` needs SDL headers only.
- `angelsound_audio`: `audio.c` (SDL device boundary) — `test_audio_engine`
  drives the real engine state machine on the SDL dummy audio driver
  (IDLE→RECORDING→IDLE, ownership guards, pause/resume fault injection).
- `storage.c` / `ui.c` / `main.c`: exercised by the desktop `--smoke` on three
  CI platforms. The publish primitives (exclusive create, non-overwriting
  rename, suffix search) live in `publish.c` with **no SDL dependency**, so
  `test_storage_publish` runs the real platform branch on every platform,
  including the headless Windows runner (`MoveFileExW` without
  `REPLACE_EXISTING`). Android JNI/SAF glue is **not** device-tested here
  (see EXCLUDED).
Entry points: CTest `test_*` executables + `AngelSound --smoke` in CI.

## Failure modes and bindings

| ID | Class / mechanism | Result category | Injection / observation | Tests |
|---|---|---|---|---|
| FM-1 | WAV header length fields left at zero after recording | corrupt file / bad duration | write samples then re-read header; assert RIFF/data sizes and byte rate | `test_wav` |
| FM-1b | Recording exceeds the RIFF 32-bit data limit (4 GB) and the count wraps | corrupt file / bad duration | drive `WavWriter.data_bytes` to the limit; assert a write past it is refused (`limit_reached`) and one landing exactly on it is allowed | `test_wav` |
| FM-2 | 8/16/32-bit float WAV formats misparsed | false corruption | synthesize formats with hand-built headers; assert decoded fields | `test_wav` |
| FM-3 | WAVE_FORMAT_EXTENSIBLE SubFormat GUID misread (old bug: offset 18 vs 24) | false corruption | 0xFFFE header with PCM tag at +24; assert PCM accepted | `test_wav` (regression) |
| FM-4 | Malformed / truncated / oversized-declared data chunk read out of bounds or crash | crash | "not a wav", 24-bit unsupported, data length 100 in 48-byte file, and a data size whose body+size sum wraps 32-bit (44 + 0xfffffff8 = 36); assert rejection/clamping | `test_wav` |
| FM-5 | Practice timer double-counts duplicate take-stop or counts idle time | wrong status | stop twice, start twice, reset; assert takes/session/last and warn threshold | `test_practice` |
| FM-6 | 5-minute warning fires repeatedly or never | wrong status | cross PRACTICE_WARN_MS, mark_warned, reset; assert one-shot | `test_practice` |
| FM-7 | Record list duplicates, wrong index after delete, bad sort order | wrong selection | add/sort/find/remove/invalid-index/clear; assert indices | `test_recordlist` |
| FM-8 | Settings file corrupted by partial line, CRLF, BOM, missing key | wrong folder | parse variants incl. BOM, CRLF, empty, too-small buffer; assert value or zero | `test_storage_pure` |
| FM-9 | Recording name collisions overwrite existing take | data loss | suffix_name with 0..N; join with/without separator, cap overflow | `test_storage_pure` |
| FM-10 | SAF tree URI stored in a filesystem-path field (platform mix-up) | wrong folder | classify content:// vs path; assert storage_is_saf | `test_storage_pure` |
| FM-11 | Capture format conversion sneaks in / unsupported device format silently converted | wrong audio | reject signed-8, unsigned-16, big-endian, 24-bit; accept U8/S16LE/S32LE/F32LE | `test_audio_format` |
| FM-12 | UI buttons overlap, fall off screen, active state wrong, hit test wrong | UI unusable | layout 10 buttons at all audio states; assert bounds, no overlap, enablement, hits | `test_ui_layout` |
| FM-13 | List selected index out of range after folder change / empty folder | UI crash | clamp with 30 files, empty list, out-of-range selected/scroll | `test_ui_layout` |
| FM-14 | Long names overflow clip buffer | crash/garbage | clip with cap 4 and max 6; assert safe "..."/empty | `test_ui_layout` |
| FM-15 | Recording lost when app goes to background (Android) | data loss | event_watch stops+commits before sleep; desktop smoke exercises same path via shared code | code + smoke; on-device (record -> Home -> `ASREC` appears, ZTE) |
| FM-16 | Microphone permission denied → silent failure | wrong status | state machine pending/granted/denied + toast; desktop smoke has permission absent | code + smoke |
| FM-17 | SDL init/window/renderer unavailable in CI | false test failure | smoke degrades to init-only, prints video/renderer; three-platform CI | `--smoke` |
| FM-18 | MSVC/C99 compound literal portability | build failure | cl 19.44 builds on school host; CI windows-latest | CI matrix |
| FM-19 | Android Gradle/SDL/CMake wiring broken | build failure | assembleDebug in CI job; three real failures caught and fixed: retired `tools` SDK package, stale gradle-wrapper.jar (wrapper validation), `DOWNLOAD_EXTRACT_TIMESTAMP` on CMake 3.22; AAR/Prefab migration replaces the vendored SDL Java tree and FetchContent SDL with the official SDL3 3.4.20 AAR, downloaded and SHA-256 checked in CI | CI android job |
| FM-20 | SAF folder picker result never delivered | wrong state | root cause on ZTE A2020U Pro (Android 10, MyOS): DocumentsUI returns `RESULT_CANCELED` **together with a valid tree URI** in the result Intent, and the app only accepted `RESULT_OK`, so the folder was silently discarded. Fix: trust the Intent payload (`data.getData()`) instead of the result code. Supporting fixes for the same ROM: `SDL_ANDROID_ALLOW_RECREATE_ACTIVITY=1` via `SDL_ENV.` meta-data so SDL does not exit() when the activity is recreated, `singleTop` so the picker is not forced into a new task, ignoring `SDL_EVENT_QUIT` **only while a folder pick is in flight** (otherwise the SDL thread would exit and SDL would finish the activity before `onActivityResult` runs), and a public `Music/AngelSound` fallback (native file probe, since `canWrite()` lies under scoped storage). Known limitation: this ROM removes our task after the picker, so the user taps the app icon once; the folder is already in `settings.txt`. Verified on device: `settings.txt` gets the tree URI, `listWavs` reports a WAV placed in Downloads (found=1), no SAF errors, and the app reopens normally afterwards. | on-device ZTE A2020U Pro |
| FM-21 | Android UI was landscape-only and showed tearing/ghosting | unusable on a phone | window was a fixed 1080x690 landscape size and `ui_render` never cleared the target, so letterbox bands kept stale pixels. Fix: create the window at the display size, clear the whole target every frame and enable vsync. The activity is now locked to landscape in the manifest (`screenOrientation="landscape"`), so the UI always uses the 720x460 landscape canvas; the portrait layout helpers (`ui_set_portrait`, 720x1280 portrait with the list on top and a 2-column button grid below) are kept and still covered by `test_ui_layout`, but are no longer reached on a real device. | CI ctest + on-device ZTE A2020U Pro |
| FM-22 | App could not be reopened after the picker | unusable | an unconditional `SDL_EVENT_QUIT` ignore left a zombie SDL thread with no task, so `am start`/icon taps did nothing. Fix: ignore QUIT only while `storage_folder_pending()`, and end the loop once the pick resolved and the activity is gone (plus a 60 s give-up when the activity stays away). | on-device ZTE A2020U Pro |
| FM-23 | Play steals the engine from a live recording (Stop/quit then skip sealing) | data loss | `test_audio_engine` (SDL dummy): Play while recording is refused (`busy`), second take refused, Stop seals once and the WAV is readable; a live playback also refuses a recording start. UI: `test_ui_layout` asserts Play/Pause/Resume/Delete/input/folder disabled while recording; `ui.c` Space yields no action while recording. | `test_audio_engine`, `test_ui_layout` |
| FM-24 | Same-name overwrite / active or failed take exposed to the scan / write probe clobbers a real file | data loss | takes record into an exclusive `.angelsound-*.part` staging name (never matches the scan) and publish via a non-overwriting primitive; `test_wav` asserts exclusive open refuses an existing file and leaves it intact; `test_storage_publish` (no SDL) runs the real platform primitive on every platform: exclusive create refuses an existing file, a second publish under the same name leaves the first bytes intact and lands under a suffixed name, and a failed publish creates no target. The write probe now uses an exclusive process-unique name. | `test_wav` (exclusive open), `test_storage_publish` (publish.c, all platforms), `test_storage_concurrent` (8 threads, one name), `test_storage_xproc` (6 processes, one name) |
| FM-25 | Read/write failure reported as Saved; tail packet lost; double sealing | false success / data loss | WAV writer latches the first short write (`wav_test_fail_next_write`); a later write and the final close cannot turn it into success (`test_wav`). Stop/quit/background/teardown share one `finalize_take()`. | `test_wav` (latched write) + code; real SDL tail-packet needs a device |
| FM-26 | WAV reader trusts declared sizes past the RIFF container / misaligned frames / bad extensible GUID | crash / wrong audio | `test_wav`: bytes beyond RIFF size excluded, non-frame-aligned data rejected, odd U8 data padded on write, standard PCM GUID required for extensible. | `test_wav` |
| FM-27 | Unbounded playback queue for a large take | memory blow-up | playback streams from disk via `WavReader` in bounded 64 KiB chunks (`audio_update`), never loading the whole data chunk; `test_wav` builds a 600 MiB sparse WAV, asserts `wav_read` rejects it (in-memory size cap) while `wav_reader_open` + chunked reads succeed and stay frame-aligned. | `test_wav` (sparse) + `test_audio_engine` (dummy) for state |
| FM-28 | Delete by truncated name / directory listed as a take / deleting B stops A | wrong file deleted | `RecordList` carries display name + stable key; delete/play/remove use the key; scan filters to regular files. `test_recordlist` covers same-name/different-key find/remove. | `test_recordlist` + code |
| FM-29 | Folder pick result dropped (first poll clears pending) / settings save failure swaps the path anyway / newline truncates a path | wrong folder / lost setting | request-id state machine, persist-before-switch, cancel≠error; CR/LF/NUL rejected. `test_storage_pure` covers newline rejection. | `test_storage_pure` + code |
| FM-30 | First take into an empty folder crashes the renderer | crash (SIGSEGV) | the display-name view is only allocated when the list grows; `finalize_take` added the take to the list without rebuilding it, so the next frame rendered `file_count=1` with `files==NULL` and dereferenced it (on-device: `ui_render+568`, fault addr 0x0, Android 13). Fix: `sync_name_view()` runs after any list mutation, and `ui_list_row_range()` returns an empty range for a NULL view / clamps to the real count. | `test_ui_layout` (NULL view, normal slice, scroll past end) + on-device |
| FM-31 | SAF playback leaves a full-size copy in the private cache | storage leak | a SAF take is copied into the app cache (`play-<name>`) because the player needs a real path, and nothing removed it: every played take left a duplicate, including after the take was deleted. Fix: `storage_release_playback()` drops the copy when playback ends / is stopped / the take is deleted / the app backgrounds / the engine tears down, and a failed play drops the copy it made. The cache name comes from `storage_playback_cache_name()` so build and delete agree. | `test_storage_pure` (cache name shape, distinctness, short buffer refused) + code |
| FM-32 | Two SAF takes with the same display name are indistinguishable | wrong file played/deleted | takes were keyed by display name; `listWavs()` now returns `[display, id, ...]` pairs, the list keys by document id, and `findDocument()` matches an id or a display name. Playback resolves by id but names the cache file after the display name (an id contains '/' and ':'). | `test_recordlist` (doc-id keys, same-name takes distinct) + code |
| FM-33 | Two publishers race for the same take name and one overwrites the other | data loss | eight threads stage their own file, park on a shared gate, then publish the SAME name at once. The no-clobber primitive must give every publisher its own file: all eight succeed, all names are distinct, each file holds its own publisher's payload. The same race across separate processes (fork / re-launch) is covered by FM-24's `test_storage_xproc`: six processes, one name. | `test_storage_concurrent` (8 threads), `test_storage_xproc` (6 processes) |
| FM-34 | A SAF folder that fails mid-operation is reported as success, loses a take, or crashes | false success / data loss / crash | `tools/saf-fault-provider` injects create-null, short write, write throw, delete throw, list throw and read throw; the app must refuse the save (provider folder unchanged) or report the list/delete/play error while staying alive. | on-device matrix (7/7, ZTE A2020U Pro) |

EXCLUDED (with reason):
- Real microphone capture / actual WAV byte content from device: CI uses dummy
  audio; needs a human with a device. Same for public-Music SAF picker UX.
- Power-loss/crash during WAV write: no journaling in this app; a truncated
  take is a legal outcome (FM-4 ensures readers don't crash). Not injecting.
- Concurrency stress on SDL audio callbacks: SDL owns the callback thread; our
  loop drains with SDL API; fuzzing that boundary needs a device harness.

## Invariants checked after every run

- No test leaves `test_*.wav` behind (each case ends with `remove(path)`).
- `wav_read` never returns `data_bytes` past the file's own declared chunk.
- UI layout always exactly 10 buttons, all inside 720x460, no overlap.
- `recordlist_free` leaves count=0 and items=NULL.
- `wav_writer_close` returns false once a write has failed (latched).
- `finalize_take` seals and commits a take exactly once (Stop/quit/background).
- `storage_commit_take` never overwrites an existing target: it either returns
  a fresh (possibly suffixed) name or fails and leaves the staged file alone.
- A SAF playback copy exists only while that take is playing: the cache entry
  is gone after playback ends, a stop, a delete, or teardown.
- Every take in the list has a non-NULL key; on SAF the key is the document id
  (not the display name), so two same-named takes stay distinct.

## Run layers

- **L0 (per edit, seconds)** — `ANGELSOUND_PURE_ONLY=ON` builds only the
  SDL-free modules, so no SDL download and no device boundary: the eight
  device-free tests build and run in about a second (measured: 8/8, 0.57s).
  Locally that is `cmake -DANGELSOUND_PURE_ONLY=ON -DANGELSOUND_WERROR=ON`
  plus `ctest`; in CI it is the `quick` job, which finishes long before the
  full matrix. `py S:\apps\check\check_c.py <project>` (clangd+clice) still
  runs before any school-host build.
- **L1 (per edit, minutes)** — full build + `ctest` on the school Windows host
  via `tools/build-school.bat <tree>` (gcc/MinGW; set `-DSDL3_DIR` to the
  SDL3 tree there).
- **L2 (on demand)** — GitHub Actions: `build-test` on Windows/macOS/Ubuntu
  Release plus one Ubuntu **Debug** full build, and `android assembleDebug`.
  `ANGELSOUND_WERROR=ON` in every job, so a new warning in our sources fails
  the build. `workflow_dispatch` only - pushes and PRs trigger nothing.
- **L5 (release)** — the L2 matrix is the release matrix for this project;
  there is no separate nightly tier. No `schedule:` workflows exist, so the
  60-day fork-inactivity shutdown does not apply.
- **L6 (every run)** — the FM regressions are permanent members of L0/L1:
  FM-3/FM-6 in `test_wav`/`test_practice`, FM-24/FM-33 in
  `test_storage_publish`/`test_storage_concurrent`/`test_storage_xproc`,
  FM-30 in `test_ui_layout`, FM-31/FM-32 in `test_storage_pure`/`test_recordlist`.
- **Fingerprint and failure scene** — every job prints the commit, run id and
  runner before building, and a failing job uploads its ctest log plus
  `build/Testing/` as an artifact.

## Red/green evidence

- FM-3: before moving the WAVE_FORMAT_EXTENSIBLE SubFormat read from fmt+18 to
  fmt+24 the test would reject a valid PCM extensible WAV (observed red with
  the hand-built fixture). After fix: green.
- FM-6: `practice_should_warn` initially failed a test because the earlier
  2.5s take was not reset in the test fixture; fixing the fixture made both
  the reset path and the one-shot assertion green (regression kept).
- FM-11: initial `audio_format_supported` accepted unsigned 16-bit PCM, which
  WAV cannot represent; the red case `SDL_AUDIO_U16LE` (later replaced with
  the raw 0x8110-equivalent) caught it; adding the signed check made it green.
- Revert-fix check 2026-11-23 on school MinGW gcc 16.2: temporarily reverting
  the WAVE_FORMAT_EXTENSIBLE offset made `wav` fail 5 assertions; reverting the
  signed-PCM check made `audio_format` fail its U16 case; restoring both gave
  6/6 passed, 0 compiler warnings, smoke `video=offscreen renderer=yes`.
- Android JNI/SAF code path has no local emulator: classified NEEDS_PORT locally;
  CI `android (assembleDebug)` is the compile-level gate.
- Revert-fix check 2026-12-03 on school MinGW, for the two fixes this branch
  added without ever seeing them red:
  - **No-clobber (FM-24/33)**: replaced `link()` with a plain `rename()` on
    POSIX and added `MOVEFILE_REPLACE_EXISTING` on Windows. Red as expected:
    `storage_publish` failed at line 138 (`final2` came back as the original
    name) and 141 (the original bytes were gone), and `storage_concurrent` /
    `storage_xproc` failed every uniqueness assertion. Restoring the real
    primitive gave 10/10 green.
  - **NULL name view (FM-30)**: dropped the `m->files != NULL` guard in
    `ui_list_row_range()`. Red as expected: `test_ui_layout` failed exactly at
    the two assertions that pin the NULL-view contract (lines 212 and 214).
    Restoring the guard gave green.
  Both breaks were reverted before the branch was pushed; `git diff` on the
  sources was empty afterwards.

## Run log

- 2026-11-23, school Win11-HV1 via PC2 anchor, MinGW ucrt64 gcc 16.2 / SDL3 3.4.20,
  L0: CHECK PASS (clangd 16/16 + clice 0 findings on the local host), CMake build
  0 warnings, CTest 6/6 passed, smoke OK. Git tree fingerprint recorded in the
  commit above this run.
- 2026-11-23, CI run 45085852673 (L2): windows/ubuntu/macos build-test all green
  (6/6 ctest, smoke renderer=yes each), android assembleDebug green and APK
  artifact uploaded (2.6 MB). Android compile-level gate now passes; runtime
  (mic, SAF) still NEEDS_PORT to a real device.
- 2026-11-23, failure triage: red-green above is code-failure evidence, not an
  environment failure; WSL UNC header access was an environment issue and was
  removed by copying mingw headers into `S:\apps\check\mingw-include` (not counted
  as a test failure).
- 2026-12-01, review-plan 01–10 implementation (branch `fix/review-plan-01-10`).
  Local L0 only: `check_c.py` clangd+clice PASS on 18 mingw translation units.
  No local compiler on the workstation, so full build/CTest/smoke and Android
  assembleDebug are delegated to CI (workflow_dispatch).
  - CI run 46558226810 (b8245c0): all four jobs failed at `wav.c:154`
    (`open`/`O_CREAT`/`O_EXCL`/`O_WRONLY` undeclared) — the POSIX branch was
    never compiled by clangd's mingw target. Lesson: clangd's mingw-only
    compile_commands misses non-Windows branches; CI is the real gate.
  - CI run 46561216141 (a146e92): android assembleDebug **green**; ubuntu/macos
    still red at `wav.c:161` `fdopen` implicit (POSIX API under -std=c11).
  - fix e5f29b8 adds `_POSIX_C_SOURCE` for fdopen/open/link/unlink; CI rerun
    tracked below.
  - CI run 46562918010 (7ad5248): android green; ubuntu/macos red — build passed
    but `storage_pure` failed 3 assertions (settings length undercounted by the
    `sizeof()-1` idiom; multi-line value not rejected). Real code bug caught by
    CI, not visible to clangd.
  - fix bdaa284 corrects the settings length to `15 + len + 2` and rejects a
    second non-empty line. CI run 46564126968: ubuntu/macos/android **green**,
    Windows pending (recorded when it lands).
  - CI run 46565656640 (04cbf41): ubuntu/macos/android green; Windows **hung**
    in the ctest step — the other six tests passed and `audio_engine` stalled
    (the Windows dummy audio backend hangs inside device open/close on the
    headless runner). fix 0f95798 skips `audio_engine` on Windows with a visible
    message; the state machine stays covered on Linux/macOS and the Windows
    build is still gated by the desktop smoke run.
- 2026-12-02, A2 publish integration test + B1 length cases.
  - `test_storage_publish` (b24d4f1) added; run 46849564729 red on Ubuntu
    because the checks looked for `NAME` in the cwd instead of under
    `ANGELSOUND_DIR` — fixed with a `dir_path()` helper (a6aa2d3).
  - run 46850727458: Ubuntu/macOS green, Windows `storage_publish` hit the
    60 s cap in `SDL_Init` (same dummy-backend hang as `audio_engine`) — fixed
    by skipping on `_WIN32` with a visible message, plus `storage_pure`
    over-long/exact-fit length cases (55bda79).
  - run 46854238749 (55bda79): all four jobs **green** — windows/ubuntu/macos
    build-test (8/8 ctest on Linux/macOS, 7 executed + 1 skip on Windows) and
    android assembleDebug. `storage_pure` length cases pass on all three
    desktop platforms.
- 2026-12-02, Windows publish coverage (e88e5a2). A school-host run (real
  Windows, MinGW, real audio backend) exposed two problems the CI skip had
  hidden: ctest running from `tests/` died at `0xC0000135` (SDL3.dll not on
  the search path), and once the DLL was reachable the test just printed the
  Windows SKIP, so the `MoveFileExW` no-clobber branch had zero coverage.
  Fix: moved the publish primitives to `src/publish.c` with no SDL dependency;
  `test_storage_publish` now links `angelsound_common` only and runs the real
  platform primitive on every platform. School verification: 8/8 ctest passed,
  `storage_publish` 0.04 s (real run, not a skip).

## On-device validation (ZTE A2020U Pro, Android 10 / MyOS)

Real-device testing (adb, `input tap`, file-system side effects since this
ROM filters app logcat) surfaced four defects that neither clangd nor the
dummy-audio CI could catch. Each was fixed and re-verified on the device:

- **Publish failed on Android FUSE** (fix 90f0c94): hard `link()` returns
  EPERM on `/sdcard/Android/data/...`, so every take stayed as an unpublished
  `.angelsound-*.part` and never became `ASREC_*.wav`. Verified: the FUSE
  directory rejects `ln`; after the fix the `.part` publishes to
  `ASREC_20261201-*.wav` with a correct RIFF header (riff+8 == size,
  data+44 == size).
- **Dead window on return to foreground** (fix dba3ca6): `onDestroy` ->
  `nativeStop` set `g_stop_requested`; a recreated Activity's fresh engine
  inherited that stale stop and exited on its first frame, so returning from
  Home showed a zombie window that never resumed. Clear `g_stop_requested` in
  `engine_stop`; verified Home -> `am start` now resumes the activity.
- **SAF picker never launched** (fix 9383024): the `ActivityResultRegistry`
  only launches once its lifecycle owner reaches STARTED, but the owner stayed
  at CREATED, so tapping Folder produced no `START` for DocumentsUI. Drive
  the owner from `onStart`/`onResume`; verified Folder opens `PickActivity`.
- **Record did nothing after the permission was granted** (fix 336cd22): with
  no synchronous permission query, every Record re-requested and SDL does not
  call back when already granted, leaving `permission_pending` stuck. Added a
  Java `isMicGranted()` (`checkSelfPermission`) queried through JNI; verified
  Record starts immediately when the OS already allows it.

Verified on device: record (`.part` -> `ASREC`), WAV structure, Play while
recording is refused (REC indicator persists), Stop seals once, pause/resume,
delete with confirm, background finalize (record -> Home -> `ASREC` appears).

SAF end-to-end (folder confirmed once by a human tap, since this ROM's
DocumentsUI "use this folder" bar ignores `input tap` — a picker quirk, not an
app path): pick `Download/MusicRW` -> `settings.txt` gets the tree URI ->
record writes a private-cache `.angelsound-*.part` -> Stop commits it through
`writeFromCache` and removes the cache -> `ASREC_20261201-195354.wav` (7.5 MB,
PCM mono 44100/16, riff+8 == size, data+44 == size) lands in the SAF folder ->
the list shows it -> force-stop + relaunch keeps the SAF URI in `settings.txt`
and the take in the list.

## Post-merge follow-ups (2026-12-02)

Two items from the plan's scope section that were still open after the first
merge are now done:

- **C1/C2 streaming playback**: `wav_read` loaded the whole data chunk and
  rejected anything over 512 MiB, while the writer allowed up to ~4 GiB — a
  long take could be saved but never played. Added `WavReader`
  (`wav_reader_open/read/close`) which parses the container and hands out PCM
  in whole-frame chunks; `audio_play`/`audio_update` stream from disk. Verified
  by the 600 MiB sparse-file case in `test_wav` on all three desktop CI
  platforms.
- **Manifest cleanup**: removed `READ/WRITE_EXTERNAL_STORAGE` and
  `requestLegacyExternalStorage`. No code path used them; the default Android
  directory is the app-specific external dir (no permission) and SAF covers
  user-chosen folders; the legacy flag is ignored under scoped storage on
  targetSdk 35. README now documents the Android directory and SAF behaviour.

## On-device validation: Android 13 (Xiaomi Mi 10, API 33, HyperOS V816)

A second device (Android 13 / MIUI-HyperOS DocumentsUI) surfaced two more
defects plus confirmed the SAF rules the earlier Android 10 device could not:

- **Landscape lock overridden** (fix 36dc34e): the app rendered as a portrait
  window with the 720x460 landscape canvas letterboxed into a strip
  (UI bbox 1078x1492 in a 1080x2340 portrait screen). Cause: `SDL_CreateWindow`
  passed `SDL_WINDOW_RESIZABLE`, and SDL3's `setOrientationBis()` takes the
  resizable branch and requests `SCREEN_ORIENTATION_FULL_USER`, overriding the
  manifest's `landscape`. Fix: Android no longer passes RESIZABLE (desktop
  keeps it). Verified: `mRotation=1`, screenshot 2340x1080, content 1509x947
  (aspect 1.593 = 720/460).
- **SIGSEGV on the first take into an empty folder** (fix f0d8a04, FM-30):
  crash report showed `ui_render+568`, fault addr 0x0, `Cause: null pointer
  dereference`. The display-name view is only allocated when the list grows;
  `finalize_take` added the take without rebuilding it, so the next frame
  indexed `files[0]` with `files==NULL`. Fixed with `sync_name_view()` +
  `ui_list_row_range()`; a regression test reproduces the NULL-view range.
  Verified on device: empty folder -> Record -> Stop -> WAV published, same
  PID, crash buffer empty; delete-to-empty -> record again also survives.

Verified on Android 13: landscape fill, Record/Stop (publish, WAV structure
riff+8==size, data+44==size, PCM mono 44100/16), Play, Delete (confirm +
file gone), and SAF end-to-end. Android 11+ SAF rules confirmed live: the
picker refuses the storage root and `Download` itself ("无法使用此文件夹 / 为保护
您的隐私，请选择其他文件夹"), so a subfolder is required. Picking
`Download/<subdir>` wrote `recordings_dir=content://...tree/primary%3ADownload%2F...`
to `settings.txt`; recording then went cache `.part` -> commit ->
`Download/<subdir>/ASREC_*.wav` (592 KB, structure verified).

## SAF failure matrix (ZTE A2020U Pro, Android 10)

`tools/saf-fault-provider` is a deliberately broken DocumentsProvider that
injects one named fault into the SAF calls the app makes. It is installed
alongside the app and picked as the recordings folder, so the failure paths
run against real DocumentsContract behaviour instead of being untested.

Driven by `.tmp/saf_matrix.py`: switch the fault over adb
(`am start -a moe.aimo.saffault.SET -e fault <name>`), restart the app, then
record and stop with the keyboard shortcuts (R / S) so no screen coordinates
are involved. Result is read from the provider's own sandbox and the crash
buffer.

| Fault | Expected | Observed |
|---|---|---|
| `none` | take saved | saved, no crash |
| `create_null` | save refused, nothing added | refused, file count unchanged |
| `write_short` | save refused | refused, file count unchanged |
| `write_throw` | save refused | refused, file count unchanged |
| `delete_throw` | delete refused, take kept | DEL left the file in place |
| `list_throw` | list errors, app survives | app started, list error shown, no crash |
| `read_throw` | play errors, app survives | save path unaffected; no crash |

7/7 passed: no fault produced a fake success, a lost take, or a crash.
Recording used the keyboard because the app draws with SDL and uiautomator
sees an empty window; on this ROM the picker's "allow access" bar reported
bounds [0,0] on one attempt and real bounds on another, so folder selection is
the one step that may still need a human tap.

Still NOT verified (needs hardware/environments this session did not have):
desktop three-platform real UI interaction (real Folder dialog, real
mic/speaker, real wheel/touch), USB microphone hot-plug, **Android 11 and 15**
(10 and 13 are now covered), and the real-SDL tail-packet loss of FM-25 (the
write-failure injection is covered; only the hardware path is not).
