# Wine GUI verification setup

How to run the real DS Style Card Companion GUI under Wine, drive the
affected workflow, screenshot it, and verify the rendered result — as
required by the bug fixing policy in [`AGENTS.md`](../AGENTS.md) step 3
("verify … as a user in Wine"). A Linux-only run or code reading alone does
not count as Wine verification.

This document records the exact procedure that was used and verified
end-to-end from scratch on 2026-12-13 (fresh work directory **and** fresh
Wine prefix), every Wine problem hit along the way, and how each was fixed.
The two scripts automate the procedure; the manual steps below are the same
commands the scripts run, so either path works.

## TL;DR

```bash
./scripts/setup-wine-test-env.sh   # one-time: downloads, fonts, smoke test
./scripts/wine-capture.sh          # per check: run GUI, screenshot, pixel-check
```

`wine-capture.sh` currently verifies the Image Converter preview regression
(both `80x80` and `120x80`): it must print `RESULT: PASS`. For other bugs,
adapt `scripts/wine-gui-driver.py` (see "Running a check" below).

Everything lives outside the repo:

| Thing | Default location | Override |
|---|---|---|
| Work dir (Windows Python, app copy, shots) | `/tmp/opencode/dsscc-wine-test` | `DSSCC_WINE_DIR` |
| Wine prefix | `~/.wine` | `WINEPREFIX` |
| Wine binary | auto-detected (see step 1) | `WINE64` via `wine-capture.sh` PATH lookup |

## Prerequisites (host)

```bash
sudo apt-get install -y wine64 xvfb imagemagick curl fonts-dejavu-core
python3 -c "import PIL"   # host Pillow (same requirement as the test suite)
```

## Step-by-step procedure (from scratch)

### 1. Find the Wine binary — there may be no `wine` command

Symptom: `wine: command not found`. On Ubuntu `wine64`-only installs the
binary is not on `PATH`; it lives at `/usr/lib/wine/wine64`:

```bash
command -v wine64 || ls -l /usr/lib/wine/wine64
/usr/lib/wine/wine64 --version     # e.g. wine-9.0 (Ubuntu 9.0~repack-4build3)
```

The scripts auto-detect in this order: `wine64` on PATH →
`/usr/lib/wine/wine64` → `wine`. Never hard-code bare `wine`.

### 2. Wine prefix must be win64

```bash
head -3 ~/.wine/system.reg         # must say "#arch=win64"
```

If the prefix does not exist yet, create a win64 one:

```bash
WINEARCH=win64 /usr/lib/wine/wine64 wineboot --init
```

### 3. Get a Windows CPython **with Tkinter** — two dead ends first

The app is Tkinter, so the Windows Python needs `tkinter`, `_tkinter.pyd`
and the Tcl/Tk DLLs. Two obvious choices do **not** work here:

- **Official installer** (`python-3.12.7-amd64.exe /quiet …`) fails:
  its bootstrapper is 32-bit and this is a wine64-only install with no
  wow64 support:
  ```
  wine: failed to load L"\\??\\C:\\windows\\syswow64\\ntdll.dll" error c0000135
  ShellExecuteEx failed: Internal error.
  ```
- **Embeddable zip** (`python-3.12.7-embed-amd64.zip`) runs, but contains
  no `tkinter` package, no `_tkinter.pyd`, and no `tcl86t.dll`/`tk86t.dll`
  (Tk is deliberately excluded from the embeddable package).

**Fix — Astral standalone CPython build** (relocatable, includes Tk 8.6):

```bash
mkdir -p /tmp/opencode/dsscc-wine-test && cd /tmp/opencode/dsscc-wine-test
curl -sSL -o cpython-3.12.7+20241008-x86_64-pc-windows-msvc-install_only.tar.gz \
  https://github.com/astral-sh/python-build-standalone/releases/download/20241008/cpython-3.12.7+20241008-x86_64-pc-windows-msvc-install_only.tar.gz
echo "4ed1a146c66c7dbd85b87df69b17afc166ea7d70056aaf59a49c3d987a030d3b  cpython-3.12.7+20241008-x86_64-pc-windows-msvc-install_only.tar.gz" | sha256sum -c -
tar -xzf cpython-3.12.7+20241008-x86_64-pc-windows-msvc-install_only.tar.gz
mv python python312        # now python312/python.exe, python312/Lib/tkinter, ...
```

### 4. Pillow for the Windows Python — direct wheel, no pip

The host `python3` may have no `pip` module (`No module named pip`), and
you do not need it: download the pinned `win_amd64` wheel from PyPI and
unzip it into `site-packages` with the stdlib `zipfile` module (the wheel
layout already matches):

```bash
curl -sSL -o pillow-11.0.0-cp312-cp312-win_amd64.whl \
  https://files.pythonhosted.org/packages/57/97/73f756c338c1d86bb802ee88c3cab015ad7ce4b838f8a24f16b676b1ac7c/pillow-11.0.0-cp312-cp312-win_amd64.whl
echo "8ec4a89295cd6cd4d1058a5e6aec6bf51e0eaaf9714774e1bfac7cfc9051db47  pillow-11.0.0-cp312-cp312-win_amd64.whl" | sha256sum -c -
python3 -m zipfile -e pillow-11.0.0-cp312-cp312-win_amd64.whl python312/Lib/site-packages
```

(The wheel URL can be re-derived from `https://pypi.org/pypi/Pillow/<version>/json`;
pin version + hash if you change it.)

### 5. Fonts: register an explicit Segoe UI substitute

The app requests **Segoe UI**; a fresh Wine prefix has an *empty*
`drive_c/windows/Fonts` directory and no Segoe UI. Two layers then matter:

- Wine's fontconfig backend already substitutes DejaVu Sans
  (`fc-match "Segoe UI"` → `DejaVuSans.ttf`), which is why screenshots are
  readable — but that depends on host fontconfig state.
- The GDI side should not depend on that. Fix (what the setup script does):

```bash
cp /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf \
   /usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf \
   ~/.wine/drive_c/windows/Fonts/
WINEDEBUG=-all /usr/lib/wine/wine64 reg add \
  'HKLM\Software\Microsoft\Windows NT\CurrentVersion\FontSubstitutes' \
  /v 'Segoe UI' /t REG_SZ /d 'DejaVu Sans' /f
WINEDEBUG=-all /usr/lib/wine/wine64 reg query \
  'HKLM\Software\Microsoft\Windows NT\CurrentVersion\FontSubstitutes' /v 'Segoe UI'
# Restart wineserver so it re-reads fonts/registry. NOTE below.
/usr/lib/wine/wineserver64 -k
```

Verified effect: screenshots are pixel-identical before/after in this
environment (fontconfig was already substituting the same font); the fix
makes the substitution explicit and stable. Text metrics/subpixel
rendering in screenshots therefore match a DejaVu-substituted Windows,
not genuine Segoe UI — do not assert absolute text/layout pixel positions
in Wine checks (see "Interpreting results").

Other Wine-command quirks hit during setup:

- `wine64 wineserver -k` **fails** (`ShellExecuteEx failed: File not
  found`). Use the server binary directly: `/usr/lib/wine/wineserver64 -k`.
- `LogPixels` should be 96 (`dword:00000060` in `user.reg`); a fresh
  `wineboot` prefix already has this. Non-96 values rescale every widget.

### 6. Smoke test the Windows Python under Wine

```bash
WINEDEBUG=-all xvfb-run -a /usr/lib/wine/wine64 \
  'Z:\tmp\opencode\dsscc-wine-test\python312\python.exe' -c \
  "import sys, tkinter, PIL; from PIL import Image, ImageTk; print(sys.version.split()[0], tkinter.TkVersion, PIL.__version__)"
# -> 3.12.7 8.6 11.0.0
```

Notes: Wine maps `Z:` to the host root `/`, so host `/tmp/…` paths are
`Z:\tmp\…`. `WINEDEBUG=-all` silences Wine's debug chatter. `xvfb-run -a`
supplies a throwaway display (the devcontainer's ambient `DISPLAY=:3`
is not reliable for this; the capture script uses a dedicated `:99`).

### 7. Copy the app out of the repo and add test assets

`app_dir()` in the app resolves next to its `.py` files, so running the app
in-place could write `thumbnail_scraper_settings.json` into the repo.
Always run a **copy** in the work dir:

```bash
mkdir -p /tmp/opencode/dsscc-wine-test/wineapp
cp /path/to/repo/*.py /tmp/opencode/dsscc-wine-test/wineapp/
cp /path/to/repo/scripts/wine-gui-driver.py /tmp/opencode/dsscc-wine-test/wineapp/
```

Generate solid-colour test images with the Windows Python (exact target
sizes so the converter's contain-fit fills the whole canvas):

```bash
WINEDEBUG=-all xvfb-run -a /usr/lib/wine/wine64 'Z:\...\python312\python.exe' -c \
  "from PIL import Image; Image.new('RGB',(80,80),(220,40,40)).save(r'Z:\...\wineapp\red_80x80.png'); Image.new('RGB',(120,80),(220,40,40)).save(r'Z:\...\wineapp\red_120x80.png')"
```

`scripts/wine-capture.sh` re-copies the repo's current `*.py` files on every
run, so the code under test is always the current checkout.

### 8. Run the GUI, screenshot it, and measure (one check)

`scripts/wine-capture.sh` does, per size (`80x80`, `120x80`):

1. Starts `Xvfb :99 -screen 0 1400x1000x24` (log to `xvfb.log`; the
   `xkbcomp` XF86 keysym warnings in that log are harmless noise).
2. Launches the driver in the background:
   `wine64 Z:\...\python.exe Z:\...\wineapp\wine-gui-driver.py <size>`.
   The driver builds the real `ThumbnailScraperApp`, selects the Image
   Converter tab, loads the test image via the same post-dialog code path
   as `choose_converter_image()` (`converter_source_image`/`path` set, then
   `update_converter_preview()`), writes `geometry_<size>.json`
   (label root position/size, requested size, PhotoImage size), and stays
   open (`app.after(25000, app.destroy)`).
3. Polls up to 30 s for the geometry file, waits 3 s, then screenshots the
   whole X display: `import -window root wine_shot_<size>.png`
   (ImageMagick). Kills the driver. Cleans up Xvfb via `trap`.
4. Runs `scripts/wine-pixel-check.py` on the host.

Manual equivalent:

```bash
Xvfb :99 -screen 0 1400x1000x24 &
DISPLAY=:99 WINEDEBUG=-all timeout 40 /usr/lib/wine/wine64 \
  'Z:\tmp\opencode\dsscc-wine-test\python312\python.exe' \
  'Z:\tmp\opencode\dsscc-wine-test\wineapp\wine-gui-driver.py' 120x80 &
# wait for geometry_120x80.json, then:
DISPLAY=:99 import -window root /tmp/opencode/dsscc-wine-test/wine_shot_120x80.png
```

Pitfall caught the hard way: delete per-run outputs by exact filename,
never a broad glob — an early `rm -f wine_shot_*.png` deleted the saved
"before" screenshot needed for comparison.

### 9. Interpreting results

The pixel check (`scripts/wine-pixel-check.py`) asserts, per size:

- PhotoImage size == label's requested size (image exactly fits the label);
- **zero** samples of the label background (`#101a29`) in the label interior
  (stepping 3 px past the widget frame) — i.e. no dark border ring;
- interior corners/centre are the test image colour.

Widget width/height are PhotoImage + the Tk frame (≈2–4 px); compare
*requested vs photo* and interior pixels, not absolute window positions
(Wine/TkWin metrics differ slightly from Linux Tk and from real Windows).
Expected passing output (verified 2026-12-13):

```
80x80:  label rect=(262,256,244x244) photo=240x240 dark-bg interior samples=0/3600 ... -> PASS
120x80: label rect=(262,256,364x244) photo=360x240 dark-bg interior samples=0/5400 ... -> PASS
RESULT: PASS - image fills preview, no dark border
```

For a different bug, keep the pattern — real app + drive the affected
workflow + geometry JSON + screenshot + pixel/value assertions — and adapt
the driver steps and the pixel check. State honestly what was not driven
(e.g. the native file-open dialog itself, which the driver bypasses by
using the post-dialog code path).

### Non-issues diagnosed along the way (do not "fix" in Wine)

- **Tk Scale thumbs look like tiny split boxes** in Wine screenshots.
  Verified *identical* under native Linux Tk with the same app/driver —
  it is the app's `tk.Scale` styling (`width=10, sliderlength=14`, dark
  trough) on any Tk, not a Wine or font defect. Earlier speculation that
  it was a Wine font problem was wrong; the Linux comparison disproved it.
- **Dim header subtitle / subpixel text fringing** also reproduce under
  Linux Tk with host fontconfig. Not Wine-specific.
- `xkbcomp` XF86 keysym warnings from Xvfb: harmless.

## Troubleshooting table

| Symptom | Cause | Fix |
|---|---|---|
| `wine: command not found` | wine64-only install; binary off PATH | Use `/usr/lib/wine/wine64` (scripts auto-detect) |
| Installer: `syswow64\ntdll.dll … c0000135`, `ShellExecuteEx failed` | 32-bit bootstrapper, no wow64 | Use Astral standalone tarball (step 3) |
| `ModuleNotFoundError: tkinter` / no `_tkinter.pyd` | Embeddable zip excludes Tk | Standalone build includes Tk 8.6 (step 3) |
| `No module named pip` (host) | Host python3 without pip | Download wheel directly, unzip into `site-packages` (step 4) |
| SHA-256 mismatch on download | Corrupt/changed file | Re-download; pinned hashes are in the script |
| Garbled/missing text everywhere | Empty prefix Fonts, no substitute | Copy DejaVu into Fonts + `FontSubstitutes` entry (step 5) |
| `wine64 wineserver -k` → `ShellExecuteEx failed` | wine64 can't exec the server that way | `/usr/lib/wine/wineserver64 -k` directly |
| Everything scaled wrong | `LogPixels` ≠ 96 | Fresh win64 `wineboot` prefix, or set `LogPixels=0x60` |
| `DISPLAY` errors / blank screenshot | Ambient devcontainer display unreliable | Dedicated `Xvfb :99` (capture script) |
| No screenshot file | Driver died before geometry | Read driver stdout; poll is 30 s in the script |
| "Before" screenshot vanished | Broad `rm wine_shot_*.png` glob | Remove exact per-size filenames only |
| Stale settings in repo | Running app in-place | Always run the copy in `wineapp/` (step 7) |
| `Fatal Python error: init_sys_streams … WinError 6` at startup | Windows Python under Wine cannot use a regular **file** as stdout/stderr | Launch with stdout as a pipe/terminal (e.g. capture via a reader thread, or `| tee log`); never `> logfile` directly. This also means do not redirect `wine-capture.sh` itself to a file |

## Reset / cleanup

```bash
/usr/lib/wine/wineserver64 -k            # stop any lingering wineserver
rm -rf /tmp/opencode/dsscc-wine-test     # work dir only; repo untouched
# Wine prefix (~/.wine) is shared developer state; leave it unless broken.
git -C /path/to/repo status --short      # confirm no settings/cache leaked in
```

## Provenance

Built and verified during the Image Converter preview-border fix
(×2 resize vs ×3 label): first under an ad-hoc `/tmp/opencode/pywine`
setup, then re-verified from scratch with these scripts in a fresh work
dir (`/tmp/opencode/dsscc-wine-test-fresh`) and a fresh win64 prefix
(`/tmp/opencode/wineprefix-fresh`): setup downloaded and hash-verified
both artifacts, initialised the prefix, registered the font substitute,
passed the smoke test (`3.12.7`, Tk `8.6`, Pillow `11.0.0`), and
`wine-capture.sh` printed `RESULT: PASS` with 0/3600 and 0/5400 dark-bg
interior samples for `80x80` and `120x80`.
