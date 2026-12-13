#!/usr/bin/env bash
# Run the app under Wine on a dedicated Xvfb display, screenshot the Image
# Converter preview for each size, then pixel-check the screenshots.
# See docs/wine-verification.md. Run scripts/setup-wine-test-env.sh first.
#
# Usage: scripts/wine-capture.sh [size ...]     (default: 80x80 120x80)
# Env:   DSSCC_WINE_DIR, WINEPREFIX, WINE64 (all optional, auto-detected)
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKDIR="${DSSCC_WINE_DIR:-/tmp/opencode/dsscc-wine-test}"
export WINEPREFIX="${WINEPREFIX:-$HOME/.wine}"
export WINEDEBUG="${WINEDEBUG:--all}"
DISPLAY_NUM=99
export DISPLAY=":$DISPLAY_NUM"

if command -v wine64 >/dev/null 2>&1; then WINE64="$(command -v wine64)"
elif [ -x /usr/lib/wine/wine64 ]; then WINE64=/usr/lib/wine/wine64
elif command -v wine >/dev/null 2>&1; then WINE64="$(command -v wine)"
else echo "ERROR: no wine64 found (see docs/wine-verification.md)" >&2; exit 1; fi

PYEXE="$WORKDIR/python312/python.exe"
[ -f "$PYEXE" ] || { echo "ERROR: $PYEXE not found; run scripts/setup-wine-test-env.sh first" >&2; exit 1; }
command -v import >/dev/null 2>&1 || { echo "ERROR: ImageMagick 'import' not found" >&2; exit 1; }
python3 -c "import PIL" 2>/dev/null || { echo "ERROR: host python3 needs Pillow (requirements.txt)" >&2; exit 1; }

winpath() { printf 'Z:%s' "$(printf '%s' "$1" | tr '/' '\\')"; }

APP_DIR="$WORKDIR/wineapp"
mkdir -p "$APP_DIR"
# Refresh the app copy so the CURRENT repo code is what gets tested.
cp "$REPO_ROOT"/*.py "$APP_DIR/"
cp "$REPO_ROOT/scripts/wine-gui-driver.py" "$APP_DIR/"

XVFB_PID=""
DRIVER_PID=""
cleanup() {
  [ -n "$DRIVER_PID" ] && kill "$DRIVER_PID" 2>/dev/null || true
  [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null || true
}
trap cleanup EXIT

Xvfb "$DISPLAY" -screen 0 1400x1000x24 >"$WORKDIR/xvfb.log" 2>&1 &
XVFB_PID=$!
sleep 2

SIZES=("$@")
[ "${#SIZES[@]}" -eq 0 ] && SIZES=(80x80 120x80)
for SIZE in "${SIZES[@]}"; do
  # Remove exactly this run's outputs. Never glob: a broad rm pattern once
  # deleted a saved "before" screenshot (see docs/wine-verification.md).
  rm -f "$APP_DIR/geometry_${SIZE}.json" "$WORKDIR/wine_shot_${SIZE}.png"
  timeout 40 "$WINE64" "$(winpath "$PYEXE")" "$(winpath "$APP_DIR/wine-gui-driver.py")" "$SIZE" &
  DRIVER_PID=$!
  for _ in $(seq 1 30); do
    [ -f "$APP_DIR/geometry_${SIZE}.json" ] && break
    kill -0 "$DRIVER_PID" 2>/dev/null || break
    sleep 1
  done
  sleep 3
  import -window root "$WORKDIR/wine_shot_${SIZE}.png" \
    && echo "screenshot: $WORKDIR/wine_shot_${SIZE}.png"
  cat "$APP_DIR/geometry_${SIZE}.json" 2>/dev/null || echo "ERROR: no geometry for $SIZE" >&2
  kill "$DRIVER_PID" 2>/dev/null || true
  wait "$DRIVER_PID" 2>/dev/null || true
  DRIVER_PID=""
  sleep 2
done

echo
python3 "$REPO_ROOT/scripts/wine-pixel-check.py" "$WORKDIR"
