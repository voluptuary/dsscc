"""Wine GUI driver template (see docs/wine-verification.md).

Copied into the throwaway app copy by scripts/setup-wine-test-env.sh and
scripts/wine-capture.sh. Runs the real application, selects the Image
Converter tab, loads a generated test image through the same post-dialog
code path as choose_converter_image() (set source image/path, then
update_converter_preview()), records the preview label geometry as JSON,
then stays open briefly so the host can take a screenshot.

Usage (under Wine):  python.exe wine-gui-driver.py [80x80|120x80]
Writes:              geometry_<size>.json next to this file.
Adapt the tab/image steps for other GUI checks, keeping the geometry +
screenshot + pixel-inspection pattern.
"""
import importlib.util
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
APP_FILE = HERE / "DS Style Thumbnail Scraper.py"
if not APP_FILE.exists():  # run directly from scripts/: app lives in repo root
    APP_FILE = HERE.parent / "DS Style Thumbnail Scraper.py"
sys.path.insert(0, str(APP_FILE.parent))

size = sys.argv[1] if len(sys.argv) > 1 else "120x80"
img_name = f"red_{size}.png"
img_path = HERE / img_name
if not img_path.exists():
    img_path = APP_FILE.parent / "wineapp" / img_name

spec = importlib.util.spec_from_file_location("dsscc_app", APP_FILE)
mod = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = mod
spec.loader.exec_module(mod)
from PIL import Image

app = mod.ThumbnailScraperApp()
app.notebook.select(app.image_converter_tab)
app.converter_size_var.set(size)
with Image.open(img_path) as image:
    app.converter_source_image = image.copy()
app.converter_source_path = img_path
app.converter_source_var.set(app.converter_source_path.name)
app.update_converter_preview()
app.update_idletasks()
app.update()

lbl = app.converter_preview_label
geo = {
    "size": size,
    "rootx": lbl.winfo_rootx(),
    "rooty": lbl.winfo_rooty(),
    "width": lbl.winfo_width(),
    "height": lbl.winfo_height(),
    "req_width": lbl.cget("width"),
    "req_height": lbl.cget("height"),
    "photo_width": app.converter_preview_photo.width(),
    "photo_height": app.converter_preview_photo.height(),
    "info": app.converter_preview_info_var.get(),
}
(HERE / f"geometry_{size}.json").write_text(json.dumps(geo), encoding="utf-8")
print("GEOMETRY", json.dumps(geo), flush=True)
app.after(25000, app.destroy)
app.mainloop()
