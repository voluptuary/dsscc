# Native (C / Win32) port — status and remaining work

_Last updated: 2026-12-13. The native conversion is **tabled** by the
owner's decision: it did not translate to the end-user experience as
hoped. The Python app (`DS Style Thumbnail Scraper.py`) remains the
shipped product; nothing native has been tagged or released. This
document records what was built, how it was verified, and what is
left if the port is ever resumed._

## Architecture

- `native/src/` — portable C11 core library (`dsscc_core`), no OS
  dependencies: matching (`matching.c`, `rom_matching.c`), kernel BMP
  writer (`bmp.c`), JSON (`json.c`), hashes (`hash.c`), portable image
  ops (`image_ops.c`), providers (`providers.c`: Libretro, TheGamesDB,
  ScreenScraper, IGDB + fallback chain), local pack indexing
  (`local_pack.c`), SD-card scan (`sd_scan.c`), Goomba ESV/SAV
  conversion (`goomba.c`), filesystem walk (`fs_walk.c`).
- `native/win32/` — thin Win32 layer: `main.c` (all panes, dialogs,
  owner-drawn theme), `http_winhttp.c` (WinHTTP transport),
  `image_wic.c` (WIC decode/validate), `app.rc` plus the embedded app
  icon (`LogoSquareThumbnailScraper.ico`) and header logo
  (`LogoBig.png`).
- `native/CMakeLists.txt` — MSVC primary; MinGW cross-build via
  `native/tools/mingw-w64.cmake`.
- CI: `.github/workflows/native.yml` ("Build and test native port")
  builds with MSVC on `windows-latest` and runs the test suite on
  every `native/**` change to `main`.

## History (all on `main`, no other branches remain)

| Commit | What |
| --- | --- |
| `16b3644` | Step 1: portable core (matching, BMP, JSON, hashes) |
| `4c2c348` | Step 2: portable image operations |
| `7990fee` | Step 3: providers (Libretro/TGDB/ScreenScraper/IGDB) |
| `6ad4ac2` | Step 4: local pack indexing + SD scan engine |
| `3b1c42c` | MSVC `/utf-8` source reading fix |
| `c37da72` | Step 5: WinHTTP transport, WIC images, Win32 GUI |
| `f132c71` | Step 6: Goomba ESV/SAV converter + GUI conversion |
| `c435b15` | Wine-found GUI defects fixed (pane message forwarding, atomic writes, BMP parent dirs, error clearing, preview/scan wiring, Reset Crop, leaks) |
| `bc31ba2` | Workers stopped on window close; settings save failures reported |
| `bb9ac82` | Visual match to the Python app (see below) |
| `4e25cd7` | Small-screen responsive layout (1024×768 / 960×620), Search region checkboxes, region persistence |
| `38a3a86` | Scroll ghosting fix (deferred batched moves + pane redraw) |

## What the native app does today

Feature-parity with the Python app, verified function by function:

- **GBA Pack**: provider/source/size selection, local pack, ROM region
  checkboxes, artwork priority ordering, exceptions-only builds,
  preview with crop (zoom/move), build progress/cancel.
  (ROM-region checkboxes deliberately keep the *native* checkbox look
  — the one owner-requested exception to visual parity.)
- **Search**: all providers + fallback chain with per-provider error
  reporting, gallery results with owner-drawn cards, preview + crop,
  artwork priority list, Game Regions checkboxes (added at owner
  request; Python's Search tab has only the priority list),
  unmatched-games import (JSON and `.txt` scan reports), local-image
  loading, add-to-custom, add-exception.
- **Custom Pack**: mirrored/custom output layouts, SD scan (with
  options dialog), add ROMs by file picker, add-by-name dialog,
  set-image, rename (with Mirrored-layout guard), remove/clear,
  entry preview + crop, per-entry size/layout persistence.
- **GBA Exceptions**: ListView (Game/Size/Source/Artwork) + remove.
- **ESV ↔ SAV**: scans `SYSTEM\SAVER`, converts both ways with the
  data-loss confirmation, merge semantics, no-overwrite protection —
  archive-compatible with the Python converter in both directions.
- **Image Converter**: import, crop, 80×80/120×80 export of
  kernel-exact BMPs (54-byte header, `DST1` transparency tagging).
- **Settings**: all credentials, Show/Hide password toggles, per-
  provider Test buttons, API-key link buttons, local-pack priority,
  green ✓ saved indicator; region order/enabled persisted under the
  same JSON keys the Python app uses, so settings files round-trip.
- **Visual match** (`bb9ac82`): Python clam palette/fonts/header/logo/
  tabs replicated in owner-draw Win32; dark title bar; panes rebuilt
  to Python layouts including previews that fill-then-shrink once
  artwork loads (Python parity) and scrollable left panels.
- **Small screens** (`4e25cd7`): window clamps to the work area like
  Python (960×688 initial on 1024×768, 960×620 minimum); responsive
  layout repositions/scales every pane; vertical compression tiers
  keep controls reachable at minimum height.

## Verification performed

- Python suite: **238 tests OK** (unchanged by native work).
- Native core/engine suites: **95 + 188 checks pass** on Linux
  (`ctest`) and on Windows in CI.
- Kernel BMP compatibility: dssmm ASan/UBSan harness, all three
  kernel lanes × sample BMPs, exact transparency tagging.
- ESV archives written by each implementation read by the other.
- Full GUI exercise under Wine (MinGW cross-build): every pane,
  dialog (incl. validation and cancel paths), file pickers, live
  Search fallback chain, GBA build + mid-build cancel, ESV
  conversions, converter import/export, Settings save/test/link
  buttons, huge-input handling (10,000-char credential field),
  tab/scroll/resize thrashing.
- Scroll round-trips pixel-verified: after the deferred-move fix,
  scroll down → up and rapid thrash return to the *exact* initial
  frame (ImageMagick AE = 0) on GBA, Search, and Custom panes, at
  1180×830, 960×688, and 960×620.

## Known divergences from the Python app

1. **Resize algorithm**: portable bilinear vs Pillow Lanczos.
   BMP *packing* is byte-identical; resized pixels differ except for
   1:1 and solid-color cases.
2. **SD cache** stores original image bytes (sniffed/validated on
   read) instead of Python's PNG transcodes.
3. **SD downloads are sequential** (Python implementation is also
   effectively serial per game; no parallelism either way).
4. **Search suggestion box** (type-ahead list) is not implemented.
5. **Region model conflation**: native uses one `region_enabled`
   array for both ROM-region checkboxes and artwork-priority lists,
   and writes it to both `region_enabled` and `rom_region_enabled`.
   Python keeps `rom_region_enabled` separate from `region_enabled`.
6. **Departures added on request**: Search-tab Game Regions
   checkboxes; Custom middle column is scrollable (Python's simply
   overflows the pane at short heights).
7. **Selection colors** on plain listboxes use the system highlight
   instead of Python's `#263e5d`; dialogs use standard window title
   bars (as Tk dialogs do on Windows).
8. **ASCII-only case-folding** in a few matching paths.

## Remaining work (priority order if resumed)

### Before any native release

1. **Real-Windows visual QA.** Everything was verified under Wine,
   which ignores or breaks several theming paths. Blocks here are
   expected-but-unconfirmed on Windows: tab strip borders, combo
   field darkness (`DarkMode_CFD`), ListView header/row colors
   (custom-draw + `DarkMode_ItemsView`), progress-bar trough
   (unthemed so `PBM_SETBKCOLOR` applies), scrollbar darkness
   (`DarkMode_Explorer`), and the dark title bar. MSVC compile +
   tests pass in CI, but nobody has run the GUI on Windows.
2. **Live provider success paths on a networked Windows machine.**
   This environment's Wine networking is broken (host curl works;
   WinHTTP hangs/fails), so Libretro/TGDB/ScreenScraper/IGDB
   *success* flows and credential tests could only be verified as
   graceful failures here. Earlier (pre-restart) Wine sessions did
   complete a live Libretro search successfully.
3. **Release packaging decisions**: executable name
   (`dsscc_win32.exe` today), version sync (`APP_VERSION_STR` in
   `main.c` mirrors the Python `APP_VERSION`), a native job in
   `.github/workflows/release.yml` (or a separate workflow),
   signing (if desired), and `CHANGELOG.md` / user-guide updates.
4. **DPI behaviour**: test at 125%/150% scaling; confirm per-monitor
   DPI awareness (no manifest is shipped today, so the app likely
   bitmap-scales on scaled displays).
5. **Keyboard-only audit**: Tab navigation in the main (non-dialog)
   window and inside the themed modal dialogs is unverified —
   dialogs deliberately avoid `IsDialogMessageW`, so focus movement
   is mouse-first today. Focus visibility while scrolling and
   scroll-into-view on focus need attention.
6. **Performance sanity on Windows**: full-library GBA build and
   SD scan timings vs the Python app on the same hardware.

### Polish / parity gaps

7. Search type-ahead suggestion box.
8. Split `rom_region_enabled` from `region_enabled` to match Python
   semantics exactly (and decide whether Search-tab checkboxes stay).
9. Owner-drawn listbox selection colours (`#263e5d`) for the region
   priority lists.
10. Libretro error accuracy: when the index fetch fails but a stale
    empty cache exists, the message reads "no match found" rather
    than "network request failed".
11. Minor cosmetic overlaps at 960×620: Custom layout description
    last line can sit a few pixels behind Apply Name at max scroll;
    Converter Move-Y thumb grazes the Export button top edge;
    GBA preview shrinks to 100px tall at minimum height.
12. Accessibility pass: accessible names for owner-drawn controls
    are text-based already; verify with a screen reader on Windows.

## Resuming (build & test quickstart)

```powershell
# Windows (primary): MSVC
cmake -S native -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

```bash
# Linux (core tests only; the GUI is Win32-only)
cmake -S native -B build-linux && cmake --build build-linux
ctest --test-dir build-linux

# MinGW cross-build for Wine smoke tests
cmake -S native -B build-mingw --toolchain native/tools/mingw-w64.cmake
cmake --build build-mingw
```

Wine GUI testing used Xvfb (screen sizes 1400×1000, 1024×768, and
1024×650 for the 960×620 minimum window), a throwaway Wine prefix,
and `xdotool` + ImageMagick `import` for screenshots/pixel diffs.
Reference screenshots of the Python app were captured the same way
at 1180×830 and the GBA/Search/Custom panes were compared against them.

## Repository state when parked

- Single branch `main` (local and remote); all feature work was
  committed directly to `main`. No other branches, worktrees, or
  stashes remain.
- Latest published release is still the Python **v2.0.10**; no native
  tag or release exists. `APP_VERSION` (Python) and
  `APP_VERSION_STR` (native) both read `2.0.10`.
- Working tree clean; ignored build artifacts removed.
