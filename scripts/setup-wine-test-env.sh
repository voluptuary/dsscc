#!/usr/bin/env bash
# Set up a verified Windows-Python-under-Wine GUI test environment for DSCC.
# Full explanation, rationale and troubleshooting: docs/wine-verification.md
#
# Idempotent: safe to re-run. Downloads are pinned and SHA-256 verified.
# Everything lives outside the repo: $DSSCC_WINE_DIR (default
# /tmp/opencode/dsscc-wine-test) plus the Wine prefix ($WINEPREFIX or ~/.wine).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKDIR="${DSSCC_WINE_DIR:-/tmp/opencode/dsscc-wine-test}"
WINEPREFIX_DIR="${WINEPREFIX:-$HOME/.wine}"
export WINEPREFIX="$WINEPREFIX_DIR"
export WINEDEBUG="${WINEDEBUG:--all}"

# Pinned downloads (verified working 2026-12-13; see docs/wine-verification.md).
PY_TARBALL="cpython-3.12.7+20241008-x86_64-pc-windows-msvc-install_only.tar.gz"
PY_URL="https://github.com/astral-sh/python-build-standalone/releases/download/20241008/$PY_TARBALL"
PY_SHA256="4ed1a146c66c7dbd85b87df69b17afc166ea7d70056aaf59a49c3d987a030d3b"
PILLOW_WHL="pillow-11.0.0-cp312-cp312-win_amd64.whl"
PILLOW_URL="https://files.pythonhosted.org/packages/57/97/73f756c338c1d86bb802ee88c3cab015ad7ce4b838f8a24f16b676b1ac7c/$PILLOW_WHL"
PILLOW_SHA256="8ec4a89295cd6cd4d1058a5e6aec6bf51e0eaaf9714774e1bfac7cfc9051db47"

die() { echo "ERROR: $*" >&2; exit 1; }

# --- 1. Locate wine64 ---------------------------------------------------------
# The `wine` command may not exist (Ubuntu wine64-only installs put the binary
# at /usr/lib/wine/wine64, off PATH). Never assume bare `wine`.
if command -v wine64 >/dev/null 2>&1; then
  WINE64="$(command -v wine64)"
elif [ -x /usr/lib/wine/wine64 ]; then
  WINE64=/usr/lib/wine/wine64
elif command -v wine >/dev/null 2>&1; then
  WINE64="$(command -v wine)"
else
  die "no wine64 found. Install it first, e.g.: sudo apt-get install -y wine64 xvfb imagemagick curl"
fi
echo "wine64: $WINE64 ($("$WINE64" --version 2>/dev/null || echo unknown version))"

for tool in curl tar Xvfb import python3; do
  command -v "$tool" >/dev/null 2>&1 || die "missing prerequisite '$tool' (see docs/wine-verification.md)"
done
python3 -c "import PIL" 2>/dev/null \
  || die "host python3 needs Pillow for the pixel check (requirements.txt); the test suite needs it too"

winpath() { # /tmp/x/y -> Z:\tmp\x\y  (Wine's Z: drive is the host root)
  printf 'Z:%s' "$(printf '%s' "$1" | tr '/' '\\')"
}

verify_sha256() { # file expected
  echo "$2  $1" | sha256sum -c - >/dev/null || die "SHA-256 mismatch for $1"
}

mkdir -p "$WORKDIR"
PYDIR="$WORKDIR/python312"

# --- 2. Windows CPython (standalone build WITH tkinter) ----------------------
# Do NOT use the official installer (32-bit bootstrapper; fails on wine64-only
# installs with syswow64/c0000135) or the embeddable zip (no _tkinter/tcl).
if [ ! -x "$PYDIR/python.exe" ]; then
  if [ ! -f "$WORKDIR/$PY_TARBALL" ]; then
    echo "downloading $PY_TARBALL ..."
    curl -sSL -o "$WORKDIR/$PY_TARBALL" "$PY_URL"
  fi
  verify_sha256 "$WORKDIR/$PY_TARBALL" "$PY_SHA256"
  echo "extracting standalone CPython ..."
  tar -xzf "$WORKDIR/$PY_TARBALL" -C "$WORKDIR"
  mv "$WORKDIR/python" "$PYDIR"
fi

# --- 3. Pillow for the Windows python (direct wheel, no pip needed) ----------
if [ ! -d "$PYDIR/Lib/site-packages/PIL" ]; then
  if [ ! -f "$WORKDIR/$PILLOW_WHL" ]; then
    echo "downloading $PILLOW_WHL ..."
    curl -sSL -o "$WORKDIR/$PILLOW_WHL" "$PILLOW_URL"
  fi
  verify_sha256 "$WORKDIR/$PILLOW_WHL" "$PILLOW_SHA256"
  echo "installing Pillow wheel into site-packages ..."
  python3 -m zipfile -e "$WORKDIR/$PILLOW_WHL" "$PYDIR/Lib/site-packages"
fi

# --- 4. Wine prefix + font substitute -----------------------------------------
# A fresh prefix must be win64. If the Fonts dir does not exist yet, init it.
FONTS_DIR="$WINEPREFIX_DIR/drive_c/windows/Fonts"
if [ ! -d "$FONTS_DIR" ]; then
  echo "initialising win64 Wine prefix at $WINEPREFIX_DIR ..."
  WINEARCH=win64 timeout 180 "$WINE64" wineboot --init >/dev/null 2>&1 || true
fi
mkdir -p "$FONTS_DIR"
# The app asks for "Segoe UI"; real Segoe UI is not present on Linux. Wine's
# fontconfig already substitutes DejaVu Sans for it; make the substitution
# explicit on the GDI side too (font files + FontSubstitutes registry entry)
# so rendering does not silently depend on host fontconfig state.
for f in DejaVuSans.ttf DejaVuSans-Bold.ttf; do
  src="/usr/share/fonts/truetype/dejavu/$f"
  [ -f "$src" ] || src="$(find /usr/share/fonts -name "$f" 2>/dev/null | head -1)"
  [ -n "${src:-}" ] && [ -f "$src" ] && cp "$src" "$FONTS_DIR/"
done
timeout 60 "$WINE64" reg add 'HKLM\Software\Microsoft\Windows NT\CurrentVersion\FontSubstitutes' \
  /v 'Segoe UI' /t REG_SZ /d 'DejaVu Sans' /f >/dev/null 2>&1 || true
# Restart the wineserver so it re-reads fonts/registry. NOTE: `wine64
# wineserver -k` fails (ShellExecuteEx); use the wineserver64 binary directly.
if [ -x /usr/lib/wine/wineserver64 ]; then /usr/lib/wine/wineserver64 -k >/dev/null 2>&1 || true; fi

# --- 5. Smoke test: Windows python + tkinter + Pillow under Wine -------------
echo "smoke test (windows python under wine) ..."
timeout 90 xvfb-run -a "$WINE64" "$(winpath "$PYDIR/python.exe")" -c \
  "import sys, tkinter, PIL; from PIL import Image, ImageTk; print('python', sys.version.split()[0]); print('tk', tkinter.TkVersion); print('Pillow', PIL.__version__)" \
  || die "smoke test failed (see docs/wine-verification.md troubleshooting)"

# --- 6. App copy + driver + test images ---------------------------------------
# Run a COPY of the app outside the repo so GUI runs can never write settings
# caches into the working tree (app_dir() is next to the .py files).
APP_DIR="$WORKDIR/wineapp"
mkdir -p "$APP_DIR"
cp "$REPO_ROOT"/*.py "$APP_DIR/"
cp "$REPO_ROOT/scripts/wine-gui-driver.py" "$APP_DIR/"
timeout 60 xvfb-run -a "$WINE64" "$(winpath "$PYDIR/python.exe")" -c \
  "from PIL import Image; Image.new('RGB',(80,80),(220,40,40)).save(r'$(winpath "$APP_DIR/red_80x80.png")'); Image.new('RGB',(120,80),(220,40,40)).save(r'$(winpath "$APP_DIR/red_120x80.png")')" \
  || die "failed to generate test images"

echo
echo "Wine test environment ready."
echo "  workdir : $WORKDIR"
echo "  wine64  : $WINE64"
echo "  prefix  : $WINEPREFIX_DIR"
echo "Next: scripts/wine-capture.sh   (or follow docs/wine-verification.md)"
