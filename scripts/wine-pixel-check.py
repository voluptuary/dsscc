"""Host-side pixel check for Wine screenshots (see docs/wine-verification.md).

For each captured size, verifies inside the Image Converter preview label:
  * requested label size == PhotoImage size (image exactly fits the label), and
  * no samples of the label background colour (#101a29) in the interior
    (past the widget frame) -- i.e. no dark border around the imported image,
    and the interior corners/centre are the test image colour.

Usage: python3 scripts/wine-pixel-check.py [WORKDIR]
       WORKDIR defaults to $DSSCC_WINE_DIR or /tmp/opencode/dsscc-wine-test
Exit code 0 = PASS for every size with a screenshot present.
"""
import json
import os
import sys
from pathlib import Path

from PIL import Image

WORKDIR = Path(sys.argv[1] if len(sys.argv) > 1 else os.environ.get(
    "DSSCC_WINE_DIR", "/tmp/opencode/dsscc-wine-test"))
APP_DIR = WORKDIR / "wineapp"
DARK_BG = (0x10, 0x1A, 0x29)
TEST_RED = (220, 40, 40)


def close(colour, target, tol=12):
    return all(abs(a - b) <= tol for a, b in zip(colour[:3], target))


def main():
    ok = True
    checked = 0
    for size in ("80x80", "120x80"):
        geo_file = APP_DIR / f"geometry_{size}.json"
        shot_file = WORKDIR / f"wine_shot_{size}.png"
        if not geo_file.exists() or not shot_file.exists():
            print(f"{size}: no geometry/screenshot found, skipping "
                  f"(run scripts/wine-capture.sh first)")
            continue
        checked += 1
        geo = json.loads(geo_file.read_text(encoding="utf-8"))
        shot = Image.open(shot_file).convert("RGB")
        x, y, w, h = geo["rootx"], geo["rooty"], geo["width"], geo["height"]
        fits = (geo["photo_width"], geo["photo_height"]) == (geo["req_width"], geo["req_height"])
        dark = total = 0
        for py in range(y + 3, y + h - 3, 4):
            for px in range(x + 3, x + w - 3, 4):
                total += 1
                if close(shot.getpixel((px, py)), DARK_BG):
                    dark += 1
        corners = {
            "TL": shot.getpixel((x + 6, y + 6)),
            "TR": shot.getpixel((x + w - 7, y + 6)),
            "BL": shot.getpixel((x + 6, y + h - 7)),
            "BR": shot.getpixel((x + w - 7, y + h - 7)),
            "center": shot.getpixel((x + w // 2, y + h // 2)),
        }
        corners_ok = all(close(c, TEST_RED, tol=20) for c in corners.values())
        status = "PASS" if (fits and dark == 0 and corners_ok) else "FAIL"
        ok = ok and status == "PASS"
        print(f"{size}: label rect=({x},{y},{w}x{h}) photo={geo['photo_width']}x{geo['photo_height']} "
              f"dark-bg interior samples={dark}/{total} corners+center={corners} -> {status}")
    if checked == 0:
        print("RESULT: FAIL - no screenshots checked")
        return 1
    print("RESULT:", "PASS - image fills preview, no dark border" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
