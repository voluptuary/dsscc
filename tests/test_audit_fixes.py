"""Regression tests for the adversarial-audit fixes (matching, providers,
local-pack/SD behaviour, BMP transparency contract) verified with mocked
providers and generated artwork assets.
"""

import hashlib
import importlib.util
import io
import os
import struct
import sys
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

from PIL import Image

PROJECT_ROOT = Path(__file__).resolve().parents[1]
APP_PATH = PROJECT_ROOT / "DS Style Thumbnail Scraper.py"
SPEC = importlib.util.spec_from_file_location("thumbnail_scraper_audit_test", APP_PATH)
APP_MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = APP_MODULE
SPEC.loader.exec_module(APP_MODULE)

sys.path.insert(0, str(PROJECT_ROOT))
from ezflash_gba_pack_converter import ArtFile, build_art_index, find_best_art, iter_art_files  # noqa: E402
from ezflash_gba_thumbs import (  # noqa: E402
    RomInfo,
    clean_title,
    find_boxart_name,
    normalize_for_match,
    prepare_image,
    regions_conflict,
    region_tokens,
    write_ezflash_bmp,
)
from thumbnail_output_paths import mirrored_thumbnail_path  # noqa: E402


class Value:
    def __init__(self, value=""):
        self.value = value

    def get(self):
        return self.value

    def set(self, value):
        self.value = value


def png_bytes(color=(20, 80, 120), size=(120, 80)):
    stream = io.BytesIO()
    Image.new("RGB", size, color).save(stream, format="PNG")
    return stream.getvalue()


class MatchingFixTests(unittest.TestCase):
    def test_sequel_is_not_matched_to_predecessor_art(self):
        index = ["Tetris (USA).png", "Bomberman.png", "Pokemon X.png"]
        self.assertIsNone(find_boxart_name(
            RomInfo(Path("Tetris 2 (USA).gba"), "Tetris 2 (USA)", "XXXX"), index))
        self.assertIsNone(find_boxart_name(
            RomInfo(Path("Bomberman 2.gba"), "Bomberman 2", "XXXX"), index))
        self.assertIsNone(find_boxart_name(
            RomInfo(Path("Pokemon Y.gba"), "Pokemon Y", "XXXX"), index))

    def test_sequel_still_matches_its_own_art(self):
        index = ["Tetris (USA).png", "Tetris 2 (USA).png"]
        self.assertEqual(
            find_boxart_name(RomInfo(Path("Tetris 2 (USA).gba"), "Tetris 2 (USA)", "XXXX"), index),
            "Tetris 2 (USA).png",
        )

    def test_clean_title_preserves_legitimate_variant_words(self):
        self.assertEqual(clean_title("Demo Derby (USA)"), "Demo Derby")
        self.assertEqual(clean_title("The Beta Test (USA)"), "The Beta Test")
        self.assertEqual(clean_title("Beta Blockers (USA)"), "Beta Blockers")
        self.assertEqual(clean_title("Game - Beta 2"), "Game")
        self.assertEqual(clean_title("Game - Proto 1"), "Game")

    def test_non_latin_titles_do_not_collapse_to_empty_key(self):
        self.assertNotEqual(normalize_for_match("ポケモン赤"), "")
        self.assertNotEqual(
            normalize_for_match("ポケモン赤"), normalize_for_match("ゲーム"))
        index = build_art_index([
            ArtFile(Path("ポケモン赤.png"), "ポケモン赤", False),
            ArtFile(Path("ゲーム.png"), "ゲーム", False),
        ])
        found = find_best_art("ポケモン赤.png", index)
        self.assertIsNotNone(found)
        self.assertEqual(found.path.name, "ポケモン赤.png")

    def test_region_abbreviations_and_world(self):
        self.assertEqual(region_tokens("Tetris (US)"), {"usa"})
        self.assertEqual(region_tokens("Tetris (EU)"), {"europe"})
        self.assertFalse(regions_conflict("Tetris (USA)", "Tetris (World)"))
        self.assertTrue(regions_conflict("Tetris (USA)", "Tetris (Europe)"))

    def test_app_title_regions_ignore_ordinary_words(self):
        self.assertEqual(APP_MODULE.title_regions("Among Us"), {"Other"})
        self.assertEqual(APP_MODULE.title_regions("Among Us (USA)"), {"USA"})
        self.assertEqual(APP_MODULE.title_regions("World Heroes (Japan)"), {"Japan"})
        self.assertEqual(APP_MODULE.title_regions("Tetris (US)"), {"USA"})

    def test_variant_rank_ignores_legitimate_words(self):
        self.assertEqual(APP_MODULE.variant_rank("Test Drive (USA)"), 0)
        self.assertEqual(APP_MODULE.variant_rank("Internal Affairs (USA)"), 0)
        self.assertGreater(APP_MODULE.variant_rank("Game (Beta).png"), 0)
        self.assertGreater(APP_MODULE.variant_rank("Game (Test Build).png"), 0)


class ConverterRankingTests(unittest.TestCase):
    def _index(self):
        files = []
        for name in ("Tetris (USA).png", "Tetris (Japan).png", "Tetris (Europe).png",
                     "Tetris (USA) (Beta).png"):
            region = name.split("(")[1].split(")")[0]
            files.append(ArtFile(Path(name), "Tetris", region == "Europe"))
        return build_art_index(files)

    def test_exact_bucket_prefers_matching_retail_over_beta(self):
        index = self._index()
        self.assertEqual(find_best_art("Tetris (Japan)", index).path.name, "Tetris (Japan).png")
        self.assertEqual(find_best_art("Tetris (Europe)", index).path.name, "Tetris (Europe).png")
        self.assertEqual(find_best_art("Tetris", index).path.name, "Tetris (USA).png")

    def test_europe_folder_tokens(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for rel in ("EUR/Game.png", "Europe (USA)/Other.png", "Misc/Game.png"):
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(png_bytes())
            primary, europe = iter_art_files(root)
            self.assertEqual(
                sorted(art.path.name for art in europe), ["Game.png", "Other.png"])
            self.assertEqual([art.path.name for art in primary], ["Game.png"])


class ProviderGuardTests(unittest.TestCase):
    def _providers(self, app=None):
        return APP_MODULE.Providers(app or SimpleNamespace())

    def test_igdb_rejects_wrong_game(self):
        providers = self._providers()
        providers._igdb_auth_headers = lambda *a, **k: {"Authorization": "Bearer x"}
        providers._igdb_platform_id = lambda system, headers: 42
        games = [{"name": "Tetris Worlds", "cover": {"image_id": "cov1"}, "artworks": []}]
        with patch.object(APP_MODULE, "post_json", return_value=games), patch.object(
            APP_MODULE, "fetch_bytes", return_value=png_bytes()
        ) as fetch:
            with self.assertRaises(LookupError):
                providers.search_igdb_many("Tetris", max_results=1, system="Game Boy")
        fetch.assert_not_called()

    def test_igdb_cover_first_and_deduped(self):
        providers = self._providers()
        providers._igdb_auth_headers = lambda *a, **k: {"Authorization": "Bearer x"}
        providers._igdb_platform_id = lambda system, headers: 42
        game = {
            "name": "Tetris",
            "cover": {"image_id": "cover1"},
            "artworks": [{"image_id": f"art{i}"} for i in range(6)] + [{"image_id": "cover1"}],
        }
        fetched = []

        def fake_fetch(url, provider=None, headers=None):
            fetched.append(url)
            if "cover1" in url:
                return png_bytes()
            return b"not an image"

        with patch.object(APP_MODULE, "post_json", return_value=[game]), patch.object(
            APP_MODULE, "fetch_bytes", side_effect=fake_fetch
        ):
            results = providers.search_igdb_many("Tetris", max_results=1, system="Game Boy")
        self.assertEqual(len(results), 1)
        self.assertIn("cover1", results[0].label)
        self.assertEqual(sum("cover1" in url for url in fetched), 1)
        self.assertLess(fetched.index([u for u in fetched if "cover1" in u][0]), 1)

    def test_screenscraper_rejects_wrong_game(self):
        providers = self._providers()
        providers._screenscraper_credentials = lambda: {
            "devid": "d", "devpassword": "p", "softname": "x", "output": "json"}
        providers.screenscraper_system_id = lambda system: "9"
        payload = {"response": {"jeux": {"jeu": [{
            "nom": "Tetris Worlds",
            "medias": {"media": [{"type": "box-2D", "url": "https://www.screenscraper.fr/x.png"}]},
        }]}}}
        with patch.object(APP_MODULE, "request_json", return_value=payload), patch.object(
            APP_MODULE, "fetch_bytes", return_value=png_bytes()
        ) as fetch:
            with self.assertRaises(LookupError):
                providers.search_screenscraper_many("Tetris", max_results=1, system="Game Boy")
        fetch.assert_not_called()

    def test_screenscraper_hash_tolerates_missing_rom_with_size(self):
        providers = self._providers()
        providers._screenscraper_credentials = lambda: {
            "devid": "d", "devpassword": "p", "softname": "x", "output": "json"}
        providers.screenscraper_system_id = lambda system: "9"
        seen_urls = []

        def fake_request(url, headers=None):
            seen_urls.append(url)
            return {"response": {"jeu": {"nom": "Flicky", "medias": {"media": []}}}}

        with patch.object(APP_MODULE, "request_json", side_effect=fake_request):
            with self.assertRaises(LookupError):
                providers.search_screenscraper_hash_many(
                    Path("/nonexistent/Flicky.sg"),
                    {"crc": "ABC", "size": 1234},
                    "Flicky",
                    system="SG-1000",
                )
        self.assertIn("romtaille=1234", seen_urls[0])
        self.assertIn("crc=ABC", seen_urls[0])
        self.assertNotIn("md5=", seen_urls[0])


class LocalPackFixTests(unittest.TestCase):
    def _providers(self, pack_root, priority_map=None):
        def region_priority(text):
            for marker, rank in (priority_map or {}).items():
                if marker in text:
                    return rank
            return 99

        app = SimpleNamespace(
            local_pack_var=Value(str(pack_root)),
            local_pack_priority_var=Value(True),
            region_allowed=lambda _title: True,
            region_priority=region_priority,
        )
        return APP_MODULE.Providers(app)

    def _write_art(self, root, name, data=None):
        path = root / "Box Art" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(png_bytes((30, 160, 60)) if data is None else data)
        return path

    def test_corrupt_top_candidate_falls_through_to_next(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "pack"
            self._write_art(root, "Tetris (USA).png", data=b"corrupt-not-png")
            self._write_art(root, "Tetris (Europe).png")
            providers = self._providers(root)
            results = providers.search_local_pack_many(
                "Tetris (USA)", max_results=1, system="Game Boy", respect_regions=False)
            self.assertEqual(len(results), 1)
            self.assertIn("Europe", results[0].label)

    def test_sd_plain_title_uses_region_priority_not_alphabet(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "pack"
            self._write_art(root, "Tetris (Europe).png")
            self._write_art(root, "Tetris (USA).png")
            providers = self._providers(root, {"(USA)": 0, "(Europe)": 1})
            results = providers.search_local_pack_many(
                "Tetris", max_results=1, system="Game Boy", respect_regions=False)
            self.assertIn("(USA)", results[0].label)

    def test_sd_explicit_region_prefers_unlabeled_over_conflicting(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "pack"
            self._write_art(root, "Tetris.png")
            self._write_art(root, "Tetris (Europe).png")
            providers = self._providers(root)
            results = providers.search_local_pack_many(
                "Tetris (USA)", max_results=1, system="Game Boy", respect_regions=False)
            self.assertTrue(results[0].label.endswith("Tetris.png"))


class LibretroIndexCacheTests(unittest.TestCase):
    def test_failed_index_load_is_negative_cached(self):
        calls = []

        def failing(url):
            calls.append(url)
            raise OSError("simulated outage")

        with tempfile.TemporaryDirectory() as temp:
            app = SimpleNamespace(
                base_dir=Path(temp),
                ordered_regions=lambda: ["USA", "Europe", "Japan", "Other"],
            )
            providers = APP_MODULE.Providers(app)
            with patch.object(APP_MODULE, "http_get", side_effect=failing):
                for query in ("Game One", "Game Two", "Game Three"):
                    with self.assertRaises(OSError):
                        providers.find_libretro_art_name(query, "SG-1000", "Named_Boxarts")
            self.assertEqual(len(calls), 1)

    def test_stale_index_refreshes_and_truncated_is_not_cached(self):
        import json as _json

        with tempfile.TemporaryDirectory() as temp:
            cache = Path(temp) / "index.json"
            cache.write_text(_json.dumps(["Old.png"]), encoding="utf-8")
            old = time.time() - 40 * 24 * 60 * 60
            os.utime(cache, (old, old))
            payload = {"tree": [{"path": "Named_Boxarts/New.png"}]}
            with patch.object(APP_MODULE, "http_get", return_value=_json.dumps(payload).encode()):
                self.assertEqual(
                    APP_MODULE.load_libretro_source_index(cache, "Named_Boxarts", "Game Boy"),
                    ["New.png"],
                )
            cache2 = Path(temp) / "index2.json"
            truncated = {"truncated": True, "tree": [{"path": "Named_Boxarts/X.png"}]}
            with patch.object(APP_MODULE, "http_get", return_value=_json.dumps(truncated).encode()):
                with self.assertRaises(ValueError):
                    APP_MODULE.load_libretro_source_index(cache2, "Named_Boxarts", "Game Boy")
            self.assertFalse(cache2.exists())


class MiscFixTests(unittest.TestCase):
    def test_mirrored_path_rejects_device_names_and_colons(self):
        with self.assertRaises(ValueError):
            mirrored_thumbnail_path(Path("IMGS"), "Game Boy/CON.gb")
        with self.assertRaises(ValueError):
            mirrored_thumbnail_path(Path("IMGS"), "Game Boy/a:b/Game.gb")

    def test_read_gba_header_seeks(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "big.gba"
            with path.open("wb") as handle:
                handle.truncate(300 * 1024 * 1024)
                handle.seek(0xA0)
                handle.write(b"TESTTITLE\x00\x00\x00AGSE")
            self.assertEqual(APP_MODULE.read_gba_header(path), ("TESTTITLE", "AGSE"))
            small = Path(temp) / "small.gba"
            small.write_bytes(b"tiny")
            with self.assertRaises(ValueError):
                APP_MODULE.read_gba_header(small)


class BmpContractTests(unittest.TestCase):
    def _expected_payload(self, image):
        rgba = image.convert("RGBA")
        width, height = rgba.size
        row_bytes = width * 2
        padding = (4 - row_bytes % 4) % 4
        out = bytearray()
        for y in range(height):
            for x in range(width):
                r, g, b, a = rgba.getpixel((x, y))
                if a < 128:
                    word = 0
                else:
                    r5, g5, b5 = r >> 3, g >> 3, b >> 3
                    if r5 == 0 and g5 == 0 and b5 == 0:
                        r5 = g5 = b5 = 1
                    word = (b5 << 10) | (g5 << 5) | r5
                out.extend(struct.pack("<H", word))
            out.extend(b"\0" * padding)
        return bytes(out)

    def test_writer_matches_reference_packing(self):
        import random

        random.seed(7)
        for width, height in ((120, 80), (80, 80), (37, 23)):
            image = Image.new("RGBA", (width, height))
            image.putdata([
                (
                    random.randrange(256), random.randrange(256), random.randrange(256),
                    random.choice([0, 64, 127, 128, 255]),
                )
                for _ in range(width * height)
            ])
            with tempfile.TemporaryDirectory() as temp:
                target = Path(temp) / "out.bmp"
                write_ezflash_bmp(image, target)
                raw = target.read_bytes()
            self.assertEqual(raw[:2], b"BM")
            self.assertEqual(raw[54:], self._expected_payload(image))

    def test_writer_accepts_grayscale_and_marks_transparency(self):
        with tempfile.TemporaryDirectory() as temp:
            gray = Path(temp) / "gray.bmp"
            write_ezflash_bmp(Image.new("L", (80, 80), 128), gray)
            self.assertNotEqual(gray.read_bytes()[6:10], b"DST1")

            rgba = Image.new("RGBA", (80, 80), (200, 30, 30, 255))
            rgba.putpixel((0, 0), (0, 0, 0, 0))
            rgba.putpixel((10, 10), (3, 3, 3, 255))
            target = Path(temp) / "rgba.bmp"
            write_ezflash_bmp(rgba, target)
            raw = target.read_bytes()
            self.assertEqual(raw[6:10], b"DST1")
            words = struct.unpack_from("<3H", raw, 54)
            self.assertEqual(words[0], 0x0000)  # transparent sentinel source
            # Near-black opaque pixel is lifted, not keyed transparent.
            offset = 54 + (10 * 80 + 10) * 2
            self.assertEqual(struct.unpack_from("<H", raw, offset)[0], 0x0421)

    def test_prepare_image_preserves_alpha(self):
        stream = io.BytesIO()
        Image.new("RGBA", (100, 100), (255, 255, 255, 0)).save(stream, format="PNG")
        prepared = prepare_image(stream.getvalue(), 80, 80, "contain", (0.5, 0.5))
        self.assertEqual(prepared.mode, "RGBA")
        self.assertEqual(prepared.getpixel((0, 0))[3], 0)

    def test_crop_image_preserves_alpha(self):
        image = Image.new("RGBA", (200, 100), (255, 255, 255, 0))
        thumb = APP_MODULE.crop_image(image, (120, 80), APP_MODULE.CropSettings())
        self.assertEqual(thumb.mode, "RGBA")
        self.assertLess(thumb.getpixel((0, 0))[3], 128)


class FakeStatus:
    def set(self, _value):
        pass


def _transparent_tetris_png() -> bytes:
    image = Image.new("RGBA", (80, 80), (200, 30, 30, 255))
    for y in range(10):
        for x in range(10):
            image.putpixel((x, y), (0, 0, 0, 0))
    for y in range(40, 50):
        for x in range(40, 50):
            image.putpixel((x, y), (3, 3, 3, 255))
    stream = io.BytesIO()
    image.save(stream, format="PNG")
    return stream.getvalue()


class MockScrapingRunTests(unittest.TestCase):
    """End-to-end mock SD scan over generated ROMs/art, then BMP rendering
    with the same crop/write primitives the Custom Art build uses."""

    def test_sd_scan_excluded_folders_only_at_root(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "sd"
            nested = root / "Game Boy" / "Backup"
            nested.mkdir(parents=True)
            (nested / "Hidden.gb").write_bytes(b"rom")
            system_dir = root / "SYSTEM"
            system_dir.mkdir()
            (system_dir / "KernelGame.gb").write_bytes(b"rom")
            nested_imgs = root / "Game Boy" / "IMGS"
            nested_imgs.mkdir()
            (nested_imgs / "Art.gb").write_bytes(b"rom")
            app = object.__new__(APP_MODULE.ThumbnailScraperApp)
            found = {
                path.relative_to(root).as_posix()
                for path, _system in app.iter_supported_files_on_sd(root, True)
            }
            self.assertEqual(found, {"Game Boy/Backup/Hidden.gb"})

    def test_mock_scrape_sg_sc_coleco_and_local_then_render_bmps(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            sd_root = base / "sd"
            roms = {
                "SG-1000/Flicky.sg": "SG-1000",
                "SC-3000/Flicky.sc": "SC-3000",
                "ColecoVision/Donkey Kong.col": "ColecoVision",
                "Game Boy/Tetris (USA).gb": "Game Boy",
            }
            for relative in roms:
                path = sd_root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"synthetic rom")

            pack_root = base / "pack"
            pack_root.mkdir(parents=True)
            (pack_root / "Tetris (USA).png").write_bytes(_transparent_tetris_png())

            app = object.__new__(APP_MODULE.ThumbnailScraperApp)
            app.base_dir = base / "app"
            app.custom_roms = []
            app.local_pack_priority_var = Value(False)
            app.local_pack_var = Value(str(pack_root))
            app.region_allowed = lambda _title: True
            app.region_priority = lambda _title: 0
            app.after = lambda _delay, callback: callback()
            app.status_var = FakeStatus()
            app.ask_sd_download_fallback_skip = lambda *_args: "skip"
            providers = APP_MODULE.Providers(app)
            app.providers = providers

            fake_indexes = {
                "SG-1000": ["Flicky (Japan).png"],
                "SC-3000": ["Flicky (Japan).png"],
                "ColecoVision": ["Donkey Kong (USA).png"],
                "Game Boy": ["Tetris (USA).png"],
            }
            providers.get_libretro_index = lambda system, folder: list(fake_indexes[system])

            def fake_http_get(url):
                return png_bytes((40, 120, 200), size=(200, 200))

            with patch.object(APP_MODULE, "http_get", side_effect=fake_http_get):
                result = app._scan_sd_worker(
                    sd_root, "Box Art", ["80x80", "120x80"], True)

            self.assertEqual(result["files"], 4)
            self.assertEqual(result["download_errors"], [])
            systems_seen = {item.system for item in result["additions"]}
            self.assertEqual(systems_seen, set(roms.values()))
            self.assertEqual(len(result["additions"]), 8)

            # Render BMPs exactly like the Custom Art build worker does.
            rendered = {}
            for item in result["additions"]:
                width, height = (120, 80) if item.size == "120x80" else (80, 80)
                target = base / "out" / item.system / f"{Path(item.rom_path).stem}-{item.size}.bmp"
                target.parent.mkdir(parents=True, exist_ok=True)
                with Image.open(item.image_path) as source:
                    thumb = APP_MODULE.crop_image(
                        source, (width, height), APP_MODULE.CropSettings())
                write_ezflash_bmp(thumb, target)
                rendered[(item.system, item.size)] = target.read_bytes()

            # Kernel contract: 54-byte header, top-down 16bpp, exact size.
            for (system, size), raw in rendered.items():
                width = 120 if size == "120x80" else 80
                self.assertEqual(raw[:2], b"BM")
                self.assertEqual(struct.unpack_from("<I", raw, 10)[0], 54)
                self.assertEqual(struct.unpack_from("<I", raw, 14)[0], 40)
                self.assertEqual(struct.unpack_from("<i", raw, 18)[0], width)
                self.assertEqual(struct.unpack_from("<i", raw, 22)[0], -80)
                self.assertEqual(struct.unpack_from("<H", raw, 28)[0], 16)
                self.assertEqual(len(raw), 54 + width * 80 * 2)
                if system == "Game Boy" and width == 80:
                    # Transparent local art must be DST1-marked, with key
                    # pixels 0x0000 and lifted near-black 0x0421. (At 120x80
                    # the cover crop removes the transparent corner, so that
                    # rendition is legitimately unmarked.)
                    self.assertEqual(raw[6:10], b"DST1")
                    self.assertEqual(struct.unpack_from("<H", raw, 54)[0], 0x0000)
                    offset = 54 + (45 * 80 + 45) * 2
                    self.assertEqual(struct.unpack_from("<H", raw, offset)[0], 0x0421)
                else:
                    # Opaque remote art stays unmarked (legacy behaviour).
                    self.assertNotEqual(raw[6:10], b"DST1")

    def test_sd_scan_can_be_cancelled_midway(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            sd_root = base / "sd"
            for name in ("Alpha", "Beta", "Gamma"):
                rom = sd_root / "Game Boy" / name[0] / f"{name}.gb"
                rom.parent.mkdir(parents=True, exist_ok=True)
                rom.touch()
            app = object.__new__(APP_MODULE.ThumbnailScraperApp)
            app.base_dir = base / "app"
            app.custom_roms = []
            app.after = lambda _delay, callback: callback()
            app.status_var = FakeStatus()

            class CancellingProviders:
                def find_libretro_art_name(self, query, system, folder):
                    vars(app)["_sd_scan_cancel_requested"] = True
                    return f"{query}.png"

            app.providers = CancellingProviders()
            with patch.object(APP_MODULE, "http_get", return_value=png_bytes()):
                result = app._scan_sd_worker(sd_root, "Box Art", ["80x80"], False)
            self.assertTrue(result["cancelled"])
            self.assertEqual(result["files"], 3)
            self.assertEqual(result["additions"], [])

    def test_download_fallback_does_not_poison_libretro_cache(self):
        class FakeProviders:
            def find_libretro_art_name(self, query, system, folder):
                return f"{query}.png"

            def search_fallback_many(self, *args, **kwargs):
                return [APP_MODULE.ProviderResult(
                    "TheGamesDB", "Retry Game - front.png", png_bytes((1, 2, 3)), "Game Boy")]

        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            sd_root = base / "sd"
            rom = sd_root / "Game Boy" / "R" / "Retry Game.gb"
            rom.parent.mkdir(parents=True)
            rom.touch()
            app = object.__new__(APP_MODULE.ThumbnailScraperApp)
            app.base_dir = base / "app"
            app.custom_roms = []
            app.providers = FakeProviders()
            app.after = lambda _delay, callback: callback()
            app.status_var = FakeStatus()
            app.ask_sd_download_fallback_skip = lambda *_args: "fallback"
            with patch.object(APP_MODULE, "http_get", return_value=b"<html>broken</html>"):
                result = app._scan_sd_worker(sd_root, "Box Art", ["80x80"], False)
            self.assertEqual(len(result["additions"]), 1)
            libretro_cache = app.sd_scan_cache_path(
                "Named_Boxarts", "Game Boy", "Retry Game.png")
            self.assertFalse(
                libretro_cache.exists(),
                "fallback bytes must not be stored under the Libretro cache key",
            )


if __name__ == "__main__":
    unittest.main()
