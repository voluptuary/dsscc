"""Regression tests for the Other Media tab and media metadata parsing."""

import base64
import importlib.util
import io
import json
import struct
import sys
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from PIL import Image

PROJECT_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT_ROOT))
APP_PATH = PROJECT_ROOT / "DS Style Thumbnail Scraper.py"
SPEC = importlib.util.spec_from_file_location("thumbnail_scraper_media_test", APP_PATH)
APP_MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = APP_MODULE
SPEC.loader.exec_module(APP_MODULE)

import media_metadata as mm


class Value:
    def __init__(self, value=""):
        self.value = value

    def get(self):
        return self.value

    def set(self, value):
        self.value = value


def png_bytes(colour=(220, 40, 40), alpha=255):
    buffer = io.BytesIO()
    Image.new("RGBA", (16, 16), colour + (alpha,)).save(buffer, "PNG")
    return buffer.getvalue()


def _id3_mp3(frames, trailer=b""):
    body = b""
    for frame_id, payload in frames:
        body += frame_id.encode() + struct.pack(">I", len(payload)) + b"\x00\x00" + payload
    header = b"ID3" + bytes([3, 0, 0]) + bytes([
        (len(body) >> 21) & 127, (len(body) >> 14) & 127,
        (len(body) >> 7) & 127, len(body) & 127,
    ])
    return header + body + b"\xff\xfb\x90\x00" * 32 + trailer


def _text(text, encoding=3):
    if encoding == 3:
        return b"\x03" + text.encode("utf-8")
    return b"\x01" + text.encode("utf-16")


def _apic(picture):
    return b"\x03image/png\x00\x03\x00" + picture


def _flac_picture_block(picture):
    return (
        struct.pack(">I", 3) + struct.pack(">I", 9) + b"image/png"
        + struct.pack(">I", 0) + struct.pack(">IIII", 16, 16, 24, 0)
        + struct.pack(">I", len(picture)) + picture
    )


def make_mp3(path, picture=None, title=None, artist=None, album=None):
    frames = []
    if title:
        frames.append(("TIT2", _text(title)))
    if artist:
        frames.append(("TPE1", _text(artist, encoding=1)))
    if album:
        frames.append(("TALB", _text(album)))
    if picture:
        frames.append(("APIC", _apic(picture)))
    path.write_bytes(_id3_mp3(frames))
    return path


def media_app(base_dir):
    app = object.__new__(APP_MODULE.ThumbnailScraperApp)
    app.base_dir = Path(base_dir)
    app.local_pack_var = Value("")
    app.media_items = []
    app.media_size_var = Value("80x80")
    app.media_output_layout_var = Value("Mirrored")
    app.media_code_var = Value("")
    app.media_zoom_var = Value(1.0)
    app.media_crop_x_var = Value(0.0)
    app.media_crop_y_var = Value(0.0)
    app.loading_media_crop = False
    app.status_var = Value("")
    return app


class MediaMetadataTests(unittest.TestCase):
    def test_mp3_id3v23_text_and_apic(self):
        with tempfile.TemporaryDirectory() as temp:
            picture = png_bytes()
            path = make_mp3(Path(temp) / "song.mp3", picture, "Blue Sky", "The Reds", "Crimson")
            meta = mm.read_media_metadata(path)
            self.assertEqual(meta.title, "Blue Sky")
            self.assertEqual(meta.artist, "The Reds")
            self.assertEqual(meta.album, "Crimson")
            self.assertEqual(meta.picture, picture)

    def test_mp3_id3v1_trailer(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "old.mp3"
            trailer = (
                b"TAG" + b"Old Title".ljust(30, b"\x00")
                + b"Old Artist".ljust(30, b"\x00") + b"Old Album".ljust(30, b"\x00")
                + b"\x00" * 34 + b"\x0d"
            )
            self.assertEqual(len(trailer), 128)
            path.write_bytes(b"\xff\xfb" + b"\x00" * 200 + trailer)
            meta = mm.read_media_metadata(path)
            self.assertEqual((meta.title, meta.artist, meta.album), ("Old Title", "Old Artist", "Old Album"))

    def test_flac_picture_and_comment(self):
        with tempfile.TemporaryDirectory() as temp:
            picture = png_bytes()
            block = _flac_picture_block(picture)
            vendor = b"test"
            entries = [
                b"TITLE=Flac Song", b"ARTIST=Flac Artist", b"ALBUM=Flac Album",
                b"METADATA_BLOCK_PICTURE=" + base64.b64encode(block),
            ]
            comment = (
                b"\x03vorbis" + struct.pack("<I", len(vendor)) + vendor
                + struct.pack("<I", len(entries))
                + b"".join(struct.pack("<I", len(e)) + e for e in entries)
            )
            data = (
                b"fLaC" + bytes([4]) + len(comment).to_bytes(3, "big") + comment
                + bytes([0x80 | 6]) + len(block).to_bytes(3, "big") + block
            )
            path = Path(temp) / "x.flac"
            path.write_bytes(data)
            meta = mm.read_media_metadata(path)
            self.assertEqual(meta.title, "Flac Song")
            self.assertEqual(meta.picture, picture)

    def test_mp4_covr_and_text(self):
        with tempfile.TemporaryDirectory() as temp:
            picture = png_bytes()

            def atom(kind, payload):
                return struct.pack(">I", len(payload) + 8) + kind + payload

            def data_atom(payload, kind=13):
                return atom(b"data", struct.pack(">II", kind, 0) + payload)

            ilst = atom(b"ilst", atom(b"covr", data_atom(picture))
                        + atom(b"\xa9nam", data_atom(b"Mp4 Title", 1))
                        + atom(b"\xa9ART", data_atom(b"Mp4 Artist", 1)))
            moov = atom(b"moov", atom(b"udta", atom(b"meta", b"\x00\x00\x00\x00" + ilst)))
            path = Path(temp) / "x.m4a"
            path.write_bytes(atom(b"ftyp", b"isom\x00\x00\x00\x00isom") + moov)
            meta = mm.read_media_metadata(path)
            self.assertEqual((meta.title, meta.artist), ("Mp4 Title", "Mp4 Artist"))
            self.assertEqual(meta.picture, picture)

    def test_wav_list_info(self):
        with tempfile.TemporaryDirectory() as temp:
            def chunk(cid, payload):
                return cid + struct.pack("<I", len(payload)) + payload + (b"\x00" if len(payload) % 2 else b"")

            info = b"INFO" + chunk(b"INAM", b"Wav Title\x00") + chunk(b"IART", b"Wav Artist\x00")
            path = Path(temp) / "x.wav"
            path.write_bytes(b"RIFF" + struct.pack("<I", 4 + 8 + len(info)) + b"WAVE" + chunk(b"LIST", info))
            meta = mm.read_media_metadata(path)
            self.assertEqual((meta.title, meta.artist), ("Wav Title", "Wav Artist"))

    def test_garbage_and_truncated_files_do_not_raise(self):
        with tempfile.TemporaryDirectory() as temp:
            for name, data in [
                ("junk.mp3", b"not a real mp3 at all" * 4),
                ("trunc.mp3", b"ID3\x03\x00\x00\x00\x00\x00\x05\x01"),
                ("empty.mp4", b""),
                ("junk.flac", b"fLaC\xff\xff"),
                ("junk.wav", b"RIFF\x04\x00\x00\x00WAVEjunk"),
            ]:
                path = Path(temp) / name
                path.write_bytes(data)
                meta = mm.read_media_metadata(path)  # must not raise
                self.assertIsInstance(meta, mm.MediaMetadata)

    def test_supported_extensions_include_dssmm_and_requested_formats(self):
        dssmm = {
            ".wav", ".mod", ".mid", ".nsf", ".vgm", ".vga", ".vgl", ".k3m",
            ".sb", ".bgf", ".mda", ".cwz", ".jpg", ".jpeg", ".bmp", ".pcx",
            ".lz", ".ap", ".txt", ".markdown",
        }
        requested = {".mp3", ".mp4", ".avi", ".agv", ".gbv"}
        self.assertTrue(dssmm <= mm.MEDIA_EXTENSIONS)
        self.assertTrue(requested <= mm.MEDIA_EXTENSIONS)
        # Game types take priority: dual-use .md (Mega Drive ROMs) and .raw
        # (raw ROM dumps) are game files here, never media.
        self.assertNotIn(".md", mm.MEDIA_EXTENSIONS)
        self.assertNotIn(".raw", mm.MEDIA_EXTENSIONS)
        self.assertIn(".md", APP_MODULE.GAME_FILE_EXTENSIONS)
        self.assertIn(".raw", APP_MODULE.GAME_FILE_EXTENSIONS)
        for ext in (".smc", ".sfc", ".iso", ".cue", ".nds", ".z64", ".gb", ".gba", ".rom", ".bin", ".c8"):
            self.assertIn(ext, APP_MODULE.GAME_FILE_EXTENSIONS)
        self.assertEqual(mm.MEDIA_EXTENSIONS & APP_MODULE.GAME_FILE_EXTENSIONS, set())

    def test_match_candidates_order_and_dedupe(self):
        meta = mm.MediaMetadata(title="Song", artist="Artist", album="Album")
        candidates = mm.media_match_candidates(Path("/music/track01.mp3"), meta)
        self.assertEqual(candidates[0], "track01")
        self.assertIn("Artist - Song", candidates)
        self.assertIn("Album", candidates)
        self.assertIn("Artist - Album", candidates)
        self.assertIn("music", candidates)  # parent folder, last
        self.assertEqual(len(candidates), len({c.casefold() for c in candidates}))


class MediaScanTests(unittest.TestCase):
    def test_iterator_never_scans_system(self):
        app = object.__new__(APP_MODULE.ThumbnailScraperApp)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "SD"
            (root / "SYSTEM").mkdir(parents=True)
            (root / "SYSTEM" / "hidden.mp3").touch()
            (root / "system").mkdir(exist_ok=True)
            (root / "Music" / "SYSTEM").mkdir(parents=True)
            (root / "Music" / "SYSTEM" / "deep.mp3").touch()
            (root / "Music").mkdir(exist_ok=True)
            (root / "Music" / "keep.mp3").touch()
            (root / "Music" / "clip.AVI").touch()
            (root / "Music" / "notes.txt").touch()
            (root / "Music" / "notes.markdown").touch()
            (root / "Music" / "game.gba").touch()
            # Known game types (incl. dual-use .md/.raw) stay with the
            # GBA Pack/Custom Pack scans and are blocked from Media.
            for game_name in ("sonic.md", "dump.raw", "disc.iso", "rom.smc", "chip.c8", "homebrew.rom"):
                (root / "Music" / game_name).touch()
            (root / "IMGS").mkdir()
            (root / "IMGS" / "art.mp3").touch()
            found = {p.name for p in app.iter_media_files_on_sd(root)}
            self.assertEqual(found, {"keep.mp3", "clip.AVI", "notes.txt", "notes.markdown"})
            # A root that IS the SYSTEM folder scans nothing.
            self.assertEqual(list(app.iter_media_files_on_sd(root / "SYSTEM")), [])

    def test_scan_worker_excludes_system_and_uses_embedded_art(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            root = base / "SD"
            (root / "SYSTEM").mkdir(parents=True)
            make_mp3(root / "SYSTEM" / "secret.mp3", png_bytes((1, 2, 3)), "Secret")
            (root / "Music").mkdir()
            make_mp3(root / "Music" / "good.mp3", png_bytes(), "Good", "Band", "Record")
            result = app._media_scan_worker(root, "80x80", None)
            names = [item.new_code for item in result["items"]]
            self.assertEqual(names, ["good"])
            self.assertEqual(result["items"][0].source_kind, "Embedded Art")
            self.assertEqual(result["items"][0].relative_path, "Music/good.mp3")
            self.assertTrue(Path(result["items"][0].image_path).is_file())


class MediaMatchingTests(unittest.TestCase):
    def test_local_pack_takes_priority_over_embedded(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            pack = base / "pack"
            pack.mkdir()
            local_art = pack / "My Song.png"
            local_art.write_bytes(png_bytes((10, 20, 30)))
            media = make_mp3(base / "My Song.mp3", png_bytes((200, 0, 0)), "My Song")
            index = app._media_local_index(pack)
            image_path, kind, _meta = app.media_art_for_path(media, local_index=index)
            self.assertEqual(kind, "Local Pack")
            self.assertEqual(Path(image_path), local_art)

    def test_local_pack_match_by_metadata_album(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            pack = base / "pack"
            pack.mkdir()
            local_art = pack / "Crimson.png"
            local_art.write_bytes(png_bytes())
            media = make_mp3(base / "track01.mp3", None, "Blue Sky", "The Reds", "Crimson")
            index = app._media_local_index(pack)
            image_path, kind, _meta = app.media_art_for_path(media, local_index=index)
            self.assertEqual(kind, "Local Pack")
            self.assertEqual(Path(image_path), local_art)

    def test_embedded_art_cached_with_alpha_preserved(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            media = make_mp3(base / "alpha.mp3", png_bytes((255, 0, 0), alpha=0), "Alpha")
            image_path, kind, _meta = app.media_art_for_path(media)
            self.assertEqual(kind, "Embedded Art")
            with Image.open(image_path) as cached:
                self.assertIn("A", cached.getbands())
                self.assertLess(cached.getchannel("A").getextrema()[0], 128)

    def test_image_file_uses_itself_and_plain_audio_has_no_art(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            photo = base / "photo.jpg"
            Image.new("RGB", (32, 32), (0, 128, 255)).save(photo)
            image_path, kind, _meta = app.media_art_for_path(photo)
            self.assertEqual((Path(image_path), kind), (photo, "Image File"))
            silent = base / "silent.mod"
            silent.write_bytes(b"\x00" * 64)
            # No embedded/local art: generated title-card artwork is used
            # instead of leaving the entry without an image.
            image_path, kind, _meta = app.media_art_for_path(silent)
            self.assertEqual(kind, "Generated Art")
            self.assertTrue(Path(image_path).is_file())

    def test_generated_art_can_be_disabled(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            silent = base / "silent.mod"
            silent.write_bytes(b"\x00" * 64)
            image_path, kind, _meta = app.media_art_for_path(silent, generate_art=False)
            self.assertEqual((image_path, kind), ("", ""))
            result = app._media_scan_worker(base, "80x80", None, generate_art=False)
            self.assertEqual([item.new_code for item in result["items"]], ["silent"])
            self.assertEqual(result["items"][0].image_path, "")


class MediaPreviewAndBuildTests(unittest.TestCase):
    def _preview_app(self, base, media_file, size):
        app = media_app(base)
        item = APP_MODULE.MediaItem(
            str(media_file), media_file.stem, media_file.stem,
            image_path=str(media_file), size=size,
        )
        app.media_items = [item]

        class FakeTree:
            def selection(self):
                return ["0"]

        class FakeLabel:
            def __init__(self):
                self.configured = {}

            def configure(self, **kwargs):
                self.configured.update(kwargs)

        app.media_tree = FakeTree()
        app.media_preview_label = FakeLabel()
        app.media_preview_info = FakeLabel()
        app.media_preview_photo = None
        return app

    def test_preview_image_exactly_fits_label(self):
        with tempfile.TemporaryDirectory() as temp:
            image_path = Path(temp) / "art.png"
            image_path.write_bytes(png_bytes())
            for size, expected in (("80x80", (240, 240)), ("120x80", (360, 240))):
                app = self._preview_app(temp, image_path, size)
                captured = {}

                class FakePhoto:
                    def __init__(self, image):
                        captured["image_size"] = image.size

                with patch.object(APP_MODULE.ImageTk, "PhotoImage", FakePhoto):
                    app.update_media_preview()
                self.assertEqual(captured["image_size"], expected)
                self.assertEqual(
                    (app.media_preview_label.configured["width"],
                     app.media_preview_label.configured["height"]),
                    expected,
                )

    def test_build_writes_transparency_marked_bmp(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            transparent = base / "cover.png"
            buffer = io.BytesIO()
            image = Image.new("RGBA", (40, 40), (255, 0, 0, 255))
            image.putpixel((0, 0), (0, 0, 0, 0))
            image.save(buffer, "PNG")
            transparent.write_bytes(buffer.getvalue())
            app.media_items = [
                APP_MODULE.MediaItem(
                    str(base / "song.mp3"), "song", "song",
                    image_path=str(transparent), size="80x80",
                    relative_path="Music/song.mp3", source_kind="Embedded Art",
                )
            ]
            app.media_build_running = False

            class FakeButton:
                def configure(self, **_kwargs):
                    pass

            class FakeProgress:
                def __init__(self, *args, **kwargs):
                    pass

                def update_progress(self, *args):
                    pass

                def close(self):
                    pass

            app.build_media_art_button = FakeButton()
            app.media_art_progress_window = None
            app.after = lambda _delay, callback: callback()
            app.queue_operation_progress = lambda *args: None
            with patch.object(APP_MODULE, "OperationProgressWindow", FakeProgress), \
                    patch.object(APP_MODULE.messagebox, "showinfo"), \
                    patch.object(APP_MODULE.messagebox, "showwarning") as warning:
                app.build_media_output()
            target = base / APP_MODULE.OUTPUT_FOLDER_NAME / APP_MODULE.THUMBNAIL_PACKS_FOLDER_NAME
            deadline = time.time() + 10
            bmp = None
            while time.time() < deadline:
                found = list(target.rglob("song.bmp"))
                if found:
                    bmp = found[0]
                    break
                time.sleep(0.05)
            self.assertIsNotNone(bmp, f"build warnings: {warning.call_args}")
            self.assertIn("IMGS2", bmp.parts)
            self.assertEqual(bmp.read_bytes()[6:10], b"DST1")

    def test_build_filters_by_media_format(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            app.media_items = [
                APP_MODULE.MediaItem(
                    str(base / "song.mp3"), "song", "song",
                    image_path=str(base / "song.png"), size="80x80",
                    relative_path="Music/song.mp3", source_kind="Embedded Art",
                )
            ]
            app.media_build_running = False
            app.media_build_format_var = Value("Video")
            with patch.object(APP_MODULE.messagebox, "showinfo") as info:
                app.build_media_output()
            info.assert_called_once()
            self.assertIn("Video", info.call_args[0][1])


class MediaHardeningTests(unittest.TestCase):
    def test_id3v22_pic_picture_type_and_data(self):
        with tempfile.TemporaryDirectory() as temp:
            picture = png_bytes()
            body = b""
            frame = b"\x00PNG\x03front\x00" + picture
            body += b"PIC" + len(frame).to_bytes(3, "big") + frame
            title = b"\x03V22 Song"
            body += b"TT2" + len(title).to_bytes(3, "big") + title
            header = b"ID3" + bytes([2, 0, 0]) + bytes([
                (len(body) >> 21) & 127, (len(body) >> 14) & 127,
                (len(body) >> 7) & 127, len(body) & 127,
            ])
            path = Path(temp) / "v22.mp3"
            path.write_bytes(header + body + b"\x00" * 32)
            meta = mm.read_media_metadata(path)
            self.assertEqual(meta.title, "V22 Song")
            self.assertEqual(meta.picture, picture)

    def test_huge_dimension_header_rejected_before_decode(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            # PNG IHDR claiming 13000x13000 (169MP: under PIL's own 179MP
            # open limit, over the app's 16MP limit) with correct CRC, no data.
            ihdr_data = struct.pack(">IIBBBBB", 13000, 13000, 8, 2, 0, 0, 0)
            ihdr = struct.pack(">I", 13) + b"IHDR" + ihdr_data + struct.pack(
                ">I", __import__("zlib").crc32(b"IHDR" + ihdr_data) & 0xFFFFFFFF
            )
            import zlib as _zlib

            idat_data = _zlib.compress(b"")
            idat = struct.pack(">I", len(idat_data)) + b"IDAT" + idat_data + struct.pack(
                ">I", _zlib.crc32(b"IDAT" + idat_data) & 0xFFFFFFFF
            )
            iend = struct.pack(">I", 0) + b"IEND" + struct.pack(
                ">I", _zlib.crc32(b"IEND") & 0xFFFFFFFF
            )
            bomb = b"\x89PNG\r\n\x1a\n" + ihdr + idat + iend
            self.assertIsNone(app._cache_media_picture(base / "x.mp3", bomb))
            image_path = base / "bomb.png"
            image_path.write_bytes(bomb)
            with Image.open(image_path) as opened:
                with self.assertRaises(ValueError):
                    APP_MODULE.crop_image(
                        opened, (80, 80), APP_MODULE.CropSettings()
                    )

    def test_scan_worker_survives_per_file_failure_and_dedupes(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            root = base / "SD" / "Music"
            root.mkdir(parents=True)
            make_mp3(root / "song.mp3", png_bytes(), "Song")
            make_mp3(root / "song.flac", png_bytes(), "Song (FLAC)")
            (root / "broken.mp3").write_bytes(b"junk")
            (root / "other.mp3").write_bytes(b"junk")
            original = app.media_art_for_path

            def flaky(path, local_index=None, local_pack_path=None, **kwargs):
                if Path(path).name == "broken.mp3":
                    raise RuntimeError("simulated read failure")
                return original(
                    path, local_index=local_index,
                    local_pack_path=local_pack_path, **kwargs,
                )

            app.media_art_for_path = flaky
            result = app._media_scan_worker(base / "SD", "80x80", None)
            names = [item.new_code for item in result["items"]]
            # Walk order is alphabetical: broken.mp3 (listed without art
            # after its simulated failure), other.mp3, song.mp3 kept;
            # song.flac is a same-basename duplicate and is skipped.
            self.assertEqual(names, ["broken", "other", "song"])
            self.assertEqual(result["duplicate_names"], 1)
            self.assertEqual(result["failed_files"], 1)
            self.assertEqual(result["files"], 4)
            self.assertEqual(len(result["failed_paths"]), 1)

    def test_preview_placeholder_and_detail_text(self):
        with tempfile.TemporaryDirectory() as temp:
            helper = MediaPreviewAndBuildTests()
            image_path = Path(temp) / "art.png"
            image_path.write_bytes(png_bytes())
            # No image: placeholder must use text units, not a 300-char box.
            app = helper._preview_app(temp, image_path, "80x80")
            app.media_items[0].image_path = ""
            app.update_media_preview()
            self.assertEqual(app.media_preview_label.configured["width"], 42)
            self.assertEqual(app.media_preview_label.configured["height"], 2)
            # With tags: detail separates sections with spaces/dashes.
            app = helper._preview_app(temp, image_path, "80x80")
            app.media_items[0].artist = "Band"
            app.media_items[0].album = "Record"
            app.media_items[0].source_kind = "Embedded Art"

            class FakePhoto:
                def __init__(self, image):
                    pass

            with patch.object(APP_MODULE.ImageTk, "PhotoImage", FakePhoto):
                app.update_media_preview()
            self.assertIn(" — Embedded Art — Band / Record", app.media_preview_info.configured["text"])

    def test_save_settings_failure_warns_plainly_and_does_not_raise(self):
        stub = SimpleNamespace()
        with tempfile.TemporaryDirectory() as temp:
            blocker = Path(temp) / "blocker"
            blocker.write_text("not a directory", encoding="utf-8")
            for name in (
                "local_pack_var", "build_provider_var", "preview_provider_var",
                "preview_system_var", "build_libretro_source_var",
                "preview_libretro_source_var", "igdb_client_var", "igdb_secret_var",
                "igdb_token_var", "tgdb_key_var", "ss_dev_id_var", "ss_dev_pass_var",
                "ss_user_var", "ss_pass_var",
            ):
                setattr(stub, name, Value(""))
            stub.config_path = blocker / "settings.json"  # parent is a file: mkdir must fail
            stub.region_order = list(APP_MODULE.REGION_ORDER)
            stub.region_enabled = {region: True for region in APP_MODULE.REGION_ORDER}
            stub.rom_region_vars = {region: Value(True) for region in APP_MODULE.REGION_ORDER}
            stub.exceptions = []
            stub.custom_roms = []
            stub.custom_output_layout_var = Value("Mirrored")
            stub.media_items = []
            stub.media_output_layout_var = Value("Mirrored")
            stub.status_var = Value("")
            stub.providers = None
            stub._saved_provider_credentials = None
            stub._provider_credentials_snapshot = lambda: ()
            with patch.object(APP_MODULE.messagebox, "showwarning") as warning:
                APP_MODULE.ThumbnailScraperApp.save_settings(stub)  # must not raise
            warning.assert_called_once()
            self.assertIn("could not be saved", warning.call_args.args[1])


class MediaTitleArt120Tests(unittest.TestCase):
    def test_square_art_centred_transparently_in_120x80(self):
        app = object.__new__(APP_MODULE.ThumbnailScraperApp)
        square = Image.new("RGBA", (100, 100), (220, 40, 40, 255))
        thumb = app._media_render_thumb(square, (120, 80), APP_MODULE.CropSettings())
        self.assertEqual(thumb.size, (120, 80))
        # Visible art is 80px wide, centred: x=20..99 opaque, sides transparent.
        self.assertEqual(thumb.getpixel((0, 40))[3], 0)
        self.assertEqual(thumb.getpixel((19, 40))[3], 0)
        self.assertEqual(thumb.getpixel((20, 40)), (220, 40, 40, 255))
        self.assertEqual(thumb.getpixel((99, 40)), (220, 40, 40, 255))
        self.assertEqual(thumb.getpixel((100, 40))[3], 0)
        self.assertEqual(thumb.getpixel((119, 40))[3], 0)

    def test_wide_art_still_crop_fills_120x80(self):
        app = object.__new__(APP_MODULE.ThumbnailScraperApp)
        wide = Image.new("RGBA", (300, 100), (40, 40, 220, 255))
        thumb = app._media_render_thumb(wide, (120, 80), APP_MODULE.CropSettings())
        self.assertEqual(thumb.size, (120, 80))
        self.assertEqual(thumb.getpixel((0, 0))[3], 255)
        self.assertEqual(thumb.getpixel((119, 79))[3], 255)

    def test_build_120_writes_imgs_bmp_with_transparent_margins(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            cover = base / "cover.png"
            Image.new("RGB", (100, 100), (220, 40, 40)).save(cover)
            app.media_items = [
                APP_MODULE.MediaItem(
                    str(base / "song.mp3"), "song", "song",
                    image_path=str(cover), size="120x80",
                    relative_path="Music/song.mp3", source_kind="Embedded Art",
                )
            ]
            app.media_build_running = False

            class FakeButton:
                def configure(self, **_kwargs):
                    pass

            class FakeProgress:
                def __init__(self, *args, **kwargs):
                    pass

                def update_progress(self, *args):
                    pass

                def close(self):
                    pass

            app.build_media_art_button = FakeButton()
            app.media_art_progress_window = None
            app.after = lambda _delay, callback: callback()
            app.queue_operation_progress = lambda *args: None
            with patch.object(APP_MODULE, "OperationProgressWindow", FakeProgress), \
                    patch.object(APP_MODULE.messagebox, "showinfo"), \
                    patch.object(APP_MODULE.messagebox, "showwarning"):
                app.build_media_output()
            root = base / APP_MODULE.OUTPUT_FOLDER_NAME / APP_MODULE.THUMBNAIL_PACKS_FOLDER_NAME
            deadline = time.time() + 10
            bmp = None
            while time.time() < deadline:
                found = list(root.rglob("song.bmp"))
                if found:
                    bmp = found[0]
                    break
                time.sleep(0.05)
            self.assertIsNotNone(bmp)
            self.assertIn("IMGS", bmp.parts)
            self.assertNotIn("IMGS2", bmp.parts)
            data = bmp.read_bytes()
            self.assertEqual((int.from_bytes(data[18:22], "little"),
                              abs(int.from_bytes(data[22:26], "little", signed=True))), (120, 80))
            # Transparent margins make this DST1-marked; corner word 0, centre non-zero.
            self.assertEqual(data[6:10], b"DST1")
            self.assertEqual(data[54:56], b"\x00\x00")
            centre = 54 + (40 * 240) + 60 * 2  # row 40, column 60 (top-down BMP)
            self.assertNotEqual(data[centre:centre + 2], b"\x00\x00")


def _avi_chunk(chunk_id, payload):
    return chunk_id + struct.pack("<I", len(payload)) + payload + (b"\x00" if len(payload) % 2 else b"")


def _avi_bytes(frame_id, frame_data, compression=b"MJPG", width=2, height=2, bitcount=24):
    strh = b"vids" + compression + b"\x00" * 48
    strf = (
        struct.pack("<IiiHH", 40, width, height, 1, bitcount) + compression
        + struct.pack("<I", len(frame_data)) + b"\x00" * 16
    )
    strl = b"LIST" + struct.pack("<I", 4 + 8 + len(strh) + 8 + len(strf)) + b"strl" \
        + _avi_chunk(b"strh", strh) + _avi_chunk(b"strf", strf)
    avih = _avi_chunk(b"avih", b"\x00" * 56)
    hdrl = b"LIST" + struct.pack("<I", 4 + len(avih) + len(strl)) + b"hdrl" + avih + strl
    movi = b"LIST" + struct.pack("<I", 4 + 8 + len(frame_data)) + b"movi" + _avi_chunk(frame_id, frame_data)
    body = b"AVI " + hdrl + movi
    return b"RIFF" + struct.pack("<I", len(body)) + body


class MediaFrameAndGeneratedTests(unittest.TestCase):
    def test_avi_mjpeg_frame_extraction(self):
        import media_artwork

        with tempfile.TemporaryDirectory() as temp:
            buffer = io.BytesIO()
            Image.new("RGB", (8, 8), (255, 0, 0)).save(buffer, "JPEG")
            jpeg = buffer.getvalue()
            path = Path(temp) / "clip.avi"
            path.write_bytes(_avi_bytes(b"00db", jpeg))
            frame = media_artwork.extract_avi_frame(path)
            self.assertEqual(frame, jpeg)

    def test_avi_uncompressed_bgr_frame_extraction(self):
        import media_artwork

        with tempfile.TemporaryDirectory() as temp:
            # 2x2, 24bpp BGR bottom-up: bottom row blue/green, top row red/white.
            def bgr(r, g, b):
                return bytes([b, g, r])

            rows = bgr(0, 0, 255) + bgr(0, 255, 0) + b"\x00\x00" \
                + bgr(255, 0, 0) + bgr(255, 255, 255) + b"\x00\x00"
            path = Path(temp) / "raw.avi"
            path.write_bytes(_avi_bytes(b"00dc", rows, compression=b"\x00\x00\x00\x00"))
            frame = media_artwork.extract_avi_frame(path)
            self.assertIsNotNone(frame)
            with Image.open(io.BytesIO(frame)) as extracted:
                self.assertEqual(extracted.size, (2, 2))
                self.assertEqual(extracted.getpixel((0, 0)), (255, 0, 0))
                self.assertEqual(extracted.getpixel((1, 0)), (255, 255, 255))
                self.assertEqual(extracted.getpixel((0, 1)), (0, 0, 255))
                self.assertEqual(extracted.getpixel((1, 1)), (0, 255, 0))

    def test_ffmpeg_frame_extraction_and_priority(self):
        import os

        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            png = base / "frame.png"
            png.write_bytes(png_bytes((0, 200, 0)))
            calls = base / "calls.txt"
            fake = base / "ffmpeg"
            fake.write_text(
                "#!/usr/bin/env python3\n"
                "import sys\n"
                f"open({str(calls)!r}, 'a').write(' '.join(sys.argv[1:]) + '\\n')\n"
                "args = sys.argv[1:]\n"
                "if 'image2pipe' in args:\n"
                f"    sys.stdout.buffer.write(open({str(png)!r}, 'rb').read())\n"
                "else:\n"
                "    sys.stderr.write('  Duration: 00:00:10.00, start: 0.000000\\n')\n"
                "    sys.exit(1)\n",
                encoding="utf-8",
            )
            fake.chmod(0o755)
            video = base / "movie.mp4"
            video.write_bytes(b"\x00\x00\x00\x18ftypisomgarbage")
            app = media_app(base)
            app._ffmpeg_checked = True
            app._ffmpeg_path = str(fake)
            image_path, kind, _meta = app.media_art_for_path(video)
            self.assertEqual(kind, "Video Frame")
            self.assertTrue(Path(image_path).is_file())
            call_lines = calls.read_text(encoding="utf-8").splitlines()
            self.assertTrue(any("-ss 1.00" in line for line in call_lines), call_lines)

    def test_video_without_ffmpeg_falls_back_to_generated_art(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            app = media_app(base)
            app._ffmpeg_checked = True
            app._ffmpeg_path = None
            video = base / "movie.mp4"
            video.write_bytes(b"\x00\x00\x00\x18ftypisomgarbage")
            # AVI pure-Python path also fails on garbage mp4 -> generated art.
            image_path, kind, _meta = app.media_art_for_path(video)
            self.assertEqual(kind, "Generated Art")
            self.assertTrue(Path(image_path).is_file())

    def test_generated_artwork_is_deterministic(self):
        import media_artwork

        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "My_Track.mp3"
            meta = mm.MediaMetadata(title="Blue Sky", artist="The Reds", album="Crimson")
            first = media_artwork.generate_media_artwork(path, meta)
            second = media_artwork.generate_media_artwork(path, meta)
            self.assertEqual(first, second)
            other = media_artwork.generate_media_artwork(Path(temp) / "Other.mp3", meta)
            with Image.open(io.BytesIO(first)) as opened:
                self.assertEqual(opened.size, (480, 480))
                colours = opened.convert("RGB").getcolors(maxcolors=100000) or []
                self.assertGreater(len(colours), 20)

    def test_mod_and_nsf_titles(self):
        with tempfile.TemporaryDirectory() as temp:
            mod = Path(temp) / "tune.mod"
            data = bytearray(2000)
            data[0:5] = b"Tune1"
            data[1080:1084] = b"M.K."
            mod.write_bytes(bytes(data))
            self.assertEqual(mm.read_media_metadata(mod).title, "Tune1")
            nsf = Path(temp) / "game.nsf"
            data = bytearray(128)
            data[0:5] = b"NESM\x1a"
            data[0x0E:0x13] = b"GameX"
            data[0x2E:0x35] = b"Maker"
            nsf.write_bytes(bytes(data))
            meta = mm.read_media_metadata(nsf)
            self.assertEqual((meta.title, meta.artist), ("GameX", "Maker"))

    def test_media_scan_report_lines_match_sd_scan_format(self):
        items = [
            APP_MODULE.MediaItem("C:\\Music\\a.mp3", "a", "a", image_path="x.png", source_kind="Local Pack"),
            APP_MODULE.MediaItem("C:\\Music\\b.mp3", "b", "b", image_path="x.png", source_kind="Local Pack"),
        ]
        items += [
            APP_MODULE.MediaItem(
                f"C:\\Music\\g{i}.mod", f"g{i}", f"g{i}",
                image_path="x.png", source_kind="Generated Art",
            )
            for i in range(6)
        ]
        result = {
            "items": items,
            "files": 10,
            "matched_files": 8,
            "additions": items,
            "failed_paths": ["C:\\Music\\bad.mp3"],
            "invalid_names": 1,
            "duplicate_names": 2,
            "local_pack_error": "",
            "cancelled": False,
        }
        lines = APP_MODULE.ThumbnailScraperApp._media_scan_report_lines(result)
        self.assertEqual(lines[0], "Local Pack matched 2 files:")
        self.assertEqual(lines[1], "  - C:\\Music\\a.mp3")
        self.assertIn("6 files were found with Generated Art artwork.", lines)
        self.assertIn("", lines)
        self.assertIn("No artwork could be read for bad.mp3.", lines)
        self.assertIn("Skipped 1 file whose names cannot be used as artwork names.", lines)
        self.assertIn(
            "Skipped 2 duplicate files that share an artwork name with a file already listed (for example song.mp3 and song.flac).",
            lines,
        )


    def test_token_index_fuzzy_match_without_full_pack_scan(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            pack = base / "pack"
            pack.mkdir()
            (pack / "Tetris Edition.png").touch()
            for i in range(300):
                (pack / f"Filer Game {i}.png").touch()
            app = media_app(base)
            index = app._media_local_index(pack)
            token_index = app._media_local_token_index(index, pack)
            with patch.object(
                APP_MODULE, "find_best_art", side_effect=AssertionError("full pack scan used")
            ):
                found = app._media_find_local_art(
                    ["Tetris"], index, token_index=token_index, pack_path=pack
                )
                self.assertIsNotNone(found)
                self.assertEqual(found.name, "Tetris Edition.png")
                self.assertIsNone(
                    app._media_find_local_art(
                        ["README"], index, token_index=token_index, pack_path=pack
                    )
                )


class MediaTabAndSettingsTests(unittest.TestCase):
    def test_ffmpeg_settings_status_text(self):
        app = object.__new__(APP_MODULE.ThumbnailScraperApp)
        app.ffmpeg_status_var = Value("")
        app._ffmpeg_checked = True
        app._ffmpeg_path = r"C:\DSCC\ffmpeg.exe"
        app.refresh_ffmpeg_status()
        self.assertEqual(app.ffmpeg_status_var.get(), r"ffmpeg: found (C:\DSCC\ffmpeg.exe)")
        app._ffmpeg_path = None
        app.refresh_ffmpeg_status()
        self.assertIn("not found", app.ffmpeg_status_var.get())

    def test_settings_tab_has_ffmpeg_note(self):
        source = APP_PATH.read_text(encoding="utf-8")
        self.assertIn('text="Other Media"', source)
        self.assertIn("https://ffmpeg.org/download.html", source)
        self.assertIn("put ffmpeg.exe beside the app", source)
    def test_tab_order_places_exceptions_after_search(self):
        source = APP_PATH.read_text(encoding="utf-8")
        search_at = source.index('notebook.add(self.preview_tab, text="Search")')
        exceptions_at = source.index('notebook.add(self.exceptions_tab, text="Exceptions")')
        custom_at = source.index('notebook.add(self.custom_tab, text="Custom Pack")')
        media_at = source.index('notebook.add(self.media_tab, text="Other Media")')
        self.assertLess(search_at, exceptions_at)
        self.assertLess(exceptions_at, custom_at)
        self.assertLess(custom_at, media_at)
        self.assertIn("self._build_media_tab()", source)

    def test_media_items_round_trip_through_settings(self):
        stub = SimpleNamespace()
        with tempfile.TemporaryDirectory() as temp:
            for name in (
                "local_pack_var", "build_provider_var", "preview_provider_var",
                "preview_system_var", "build_libretro_source_var",
                "preview_libretro_source_var", "igdb_client_var", "igdb_secret_var",
                "igdb_token_var", "tgdb_key_var", "ss_dev_id_var", "ss_dev_pass_var",
                "ss_user_var", "ss_pass_var",
            ):
                setattr(stub, name, Value(""))
            stub.config_path = Path(temp) / "settings.json"
            stub.region_order = list(APP_MODULE.REGION_ORDER)
            stub.region_enabled = {region: True for region in APP_MODULE.REGION_ORDER}
            stub.rom_region_vars = {region: Value(True) for region in APP_MODULE.REGION_ORDER}
            stub.exceptions = []
            stub.custom_roms = []
            stub.custom_output_layout_var = Value("Mirrored")
            stub.media_items = [
                APP_MODULE.MediaItem(
                    "Music/song.mp3", "Band - Song", "song",
                    image_path="cover.png", size="120x80",
                    relative_path="Music/song.mp3", source_kind="Embedded Art",
                    artist="Band", album="Record",
                )
            ]
            stub.media_output_layout_var = Value("Custom")
            stub.status_var = Value("")
            stub.providers = None
            stub._saved_provider_credentials = None
            stub._provider_credentials_snapshot = lambda: ()
            APP_MODULE.ThumbnailScraperApp.save_settings(stub)
            data = json.loads(stub.config_path.read_text(encoding="utf-8"))
            self.assertEqual(data["media_output_layout"], "Custom")
            self.assertEqual(data["media_art"][0]["new_code"], "song")
            self.assertEqual(data["media_art"][0]["source_kind"], "Embedded Art")


if __name__ == "__main__":
    unittest.main()
