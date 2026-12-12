"""Regression tests for Atari 2600 and SG-1000/SC-3000/ColecoVision support
and look-alike artwork matching."""

import importlib.util
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

PROJECT_ROOT = Path(__file__).resolve().parents[1]
APP_PATH = PROJECT_ROOT / "DS Style Thumbnail Scraper.py"
SPEC = importlib.util.spec_from_file_location("thumbnail_scraper_similar_title_test", APP_PATH)
APP_MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = APP_MODULE
SPEC.loader.exec_module(APP_MODULE)

NES = "Nintendo Entertainment System"
FOLDER = "Named_Boxarts"


def providers_for(index):
    providers = APP_MODULE.Providers(SimpleNamespace())
    providers.get_libretro_index = lambda _system, _folder: list(index)
    return providers


class Atari2600SupportTests(unittest.TestCase):
    def test_a26_extension_resolves_to_atari_2600(self):
        self.assertEqual(APP_MODULE.system_for_path(Path("Combat.a26")), "Atari 2600")

    def test_atari_2600_uses_the_libretro_2600_thumbnail_repository(self):
        self.assertEqual(
            APP_MODULE.LIBRETRO_SYSTEMS["Atari 2600"]["repo"], "Atari_-_2600"
        )

    def test_atari_2600_is_a_supported_local_pack_console(self):
        self.assertNotIn("Atari 2600", APP_MODULE.LOCAL_PACK_OTHER_CONSOLE_FOLDERS)
        owners, _broad = APP_MODULE.local_pack_folder_owners("Atari 2600")
        self.assertIn("Atari 2600", owners)


class Sg1000Sc3000ColecoVisionSupportTests(unittest.TestCase):
    def test_sg_extension_resolves_to_sg_1000(self):
        self.assertEqual(APP_MODULE.system_for_path(Path("Flicky.sg")), "SG-1000")

    def test_sc_extension_resolves_to_sc_3000(self):
        # .sc is the SC-3000 extension. SC-3000 is its own dropdown system
        # scoped to .sc files, sharing the SG-1000 repository/platforms.
        self.assertEqual(APP_MODULE.system_for_path(Path("Flicky.sc")), "SC-3000")

    def test_sg_1000_and_sc_3000_are_separate_dropdown_options(self):
        self.assertIn("SG-1000", APP_MODULE.LIBRETRO_SYSTEMS)
        self.assertIn("SC-3000", APP_MODULE.LIBRETRO_SYSTEMS)
        self.assertNotIn("SG-1000/SC-3000", APP_MODULE.LIBRETRO_SYSTEMS)

    def test_legacy_combined_name_is_canonicalized(self):
        # Settings/reports saved under the combined name map to SG-1000;
        # current names (including plain "SG-1000") pass through unchanged.
        self.assertEqual(
            APP_MODULE.canonical_system_name("SG-1000/SC-3000"), "SG-1000"
        )
        self.assertEqual(APP_MODULE.canonical_system_name("SG-1000"), "SG-1000")
        self.assertEqual(APP_MODULE.canonical_system_name("SC-3000"), "SC-3000")
        self.assertEqual(APP_MODULE.canonical_system_name("Game Boy"), "Game Boy")

    def test_col_extension_resolves_to_colecovision(self):
        self.assertEqual(
            APP_MODULE.system_for_path(Path("Donkey Kong.col")), "ColecoVision"
        )

    def test_sg_1000_and_sc_3000_share_the_libretro_sg_1000_repository(self):
        # The SG-1000 repository also holds the SC-3000 (Program) titles, and
        # each system stays scoped to its own extension.
        for system, extension in (("SG-1000", ".sg"), ("SC-3000", ".sc")):
            with self.subTest(system=system):
                self.assertEqual(
                    APP_MODULE.LIBRETRO_SYSTEMS[system]["repo"], "Sega_-_SG-1000"
                )
                self.assertEqual(
                    APP_MODULE.LIBRETRO_SYSTEMS[system]["extensions"], (extension,)
                )

    def test_colecovision_uses_the_libretro_colecovision_repository(self):
        self.assertEqual(
            APP_MODULE.LIBRETRO_SYSTEMS["ColecoVision"]["repo"],
            "Coleco_-_ColecoVision",
        )

    def test_sg_1000_and_colecovision_are_supported_local_pack_consoles(self):
        for system in ("SG-1000", "SC-3000", "ColecoVision"):
            with self.subTest(system=system):
                self.assertNotIn(
                    system, APP_MODULE.LOCAL_PACK_OTHER_CONSOLE_FOLDERS
                )
                owners, _broad = APP_MODULE.local_pack_folder_owners(system)
                self.assertIn(system, owners)

    def test_sc_3000_folder_names_resolve_to_sc_3000(self):
        for folder in ("SC-3000", "Sega SC-3000"):
            with self.subTest(folder=folder):
                owners, _broad = APP_MODULE.local_pack_folder_owners(folder)
                self.assertEqual(owners, frozenset({"SC-3000"}))

    def test_sg_1000_folder_name_resolves_to_sg_1000(self):
        owners, _broad = APP_MODULE.local_pack_folder_owners("Sega Game 1000")
        self.assertEqual(owners, frozenset({"SG-1000"}))

    def test_shared_sg_1000_folder_names_serve_both_systems(self):
        # SG-1000 and SC-3000 share one artwork library, so folders named
        # after the shared repo/platform ("SG-1000", "Sega - SG-1000") serve
        # lookups for either system.
        for folder in ("SG-1000", "Sega SG-1000", "Sega - SG-1000"):
            with self.subTest(folder=folder):
                owners, _broad = APP_MODULE.local_pack_folder_owners(folder)
                self.assertEqual(owners, frozenset({"SG-1000", "SC-3000"}))

    def test_sc_extension_is_no_longer_super_cassette_vision(self):
        # .sc was reassigned to SC-3000; Super Cassette Vision keeps
        # its own unique .scv scan extension and remains selectable.
        self.assertEqual(
            APP_MODULE.system_for_path(Path("Wai Wai Monster Land.scv")),
            "Super Cassette Vision",
        )
        self.assertNotEqual(
            APP_MODULE.system_for_path(Path("Wai Wai Monster Land.sc")),
            "Super Cassette Vision",
        )

    def test_every_scan_extension_belongs_to_exactly_one_system(self):
        extensions = [
            extension
            for details in APP_MODULE.LIBRETRO_SYSTEMS.values()
            for extension in details["extensions"]
        ]
        self.assertEqual(len(extensions), len(set(extensions)))


class SimilarTitleMatchingTests(unittest.TestCase):
    def test_region_variant_does_not_supply_art_for_the_plain_title(self):
        providers = providers_for(["Tetris (USA) (Tengen) (Unl).png"])
        selected = providers.find_libretro_art_name("Tetris (USA)", NES, FOLDER)
        self.assertIsNone(selected)

    def test_plain_title_does_not_supply_art_for_a_different_variant(self):
        providers = providers_for(["Tetris (USA).png"])
        selected = providers.find_libretro_art_name(
            "Tetris (USA) (Tengen) (Unl)", NES, FOLDER
        )
        self.assertIsNone(selected)

    def test_similar_titles_each_keep_their_own_artwork(self):
        providers = providers_for([
            "Tetris (USA).png",
            "Tetris (USA) (Tengen) (Unl).png",
        ])
        self.assertEqual(
            providers.find_libretro_art_name(
                "Tetris (USA) (Tengen) (Unl)", NES, FOLDER
            ),
            "Tetris (USA) (Tengen) (Unl).png",
        )
        self.assertEqual(
            providers.find_libretro_art_name("Tetris (USA)", NES, FOLDER),
            "Tetris (USA).png",
        )

    def test_region_is_not_ignored_when_picking_an_exact_title_match(self):
        providers = providers_for(["Tetris (Europe).png", "Tetris (USA).png"])
        selected = providers.find_libretro_art_name("Tetris (USA) (Rev 1)", NES, FOLDER)
        self.assertEqual(selected, "Tetris (USA).png")

    def test_naming_differences_still_match(self):
        providers = providers_for(["Pokemon - FireRed Version (USA).png"])
        selected = providers.find_libretro_art_name("Pokemon FireRed (USA)", NES, FOLDER)
        self.assertEqual(selected, "Pokemon - FireRed Version (USA).png")

    def test_period_numbered_arcade_classics_do_not_collapse_to_first_match(self):
        titles = (
            "Arcade Classic No. 1 - Asteroids & Missile Command (USA, Europe) (SGB Enhanced)",
            "Arcade Classic No. 2 - Centipede & Millipede (USA, Europe) (SGB Enhanced)",
            "Arcade Classic No. 3 - Galaga & Galaxian (USA) (SGB Enhanced)",
            "Arcade Classic No. 4 - Defender & Joust (USA, Europe) (SGB Enhanced)",
        )
        providers = providers_for([f"{title}.png" for title in reversed(titles)])

        self.assertEqual(
            len({APP_MODULE.normalize_for_match(title) for title in titles}),
            len(titles),
        )
        for title in titles:
            with self.subTest(title=title):
                self.assertEqual(
                    providers.find_libretro_art_name(title, NES, FOLDER),
                    f"{title}.png",
                )

    def test_semantic_symbols_stay_distinct_while_ampersand_matches_and(self):
        providers = providers_for([
            "Game! (USA).png",
            "Game (USA).png",
            "100% Orange Juice (USA).png",
            "100 Orange Juice (USA).png",
        ])
        self.assertEqual(
            providers.find_libretro_art_name("Game! (USA)", NES, FOLDER),
            "Game! (USA).png",
        )
        self.assertEqual(
            providers.find_libretro_art_name("Game (USA)", NES, FOLDER),
            "Game (USA).png",
        )
        self.assertEqual(
            providers.find_libretro_art_name("100% Orange Juice (USA)", NES, FOLDER),
            "100% Orange Juice (USA).png",
        )
        self.assertEqual(
            providers.find_libretro_art_name("100 Orange Juice (USA)", NES, FOLDER),
            "100 Orange Juice (USA).png",
        )
        self.assertEqual(
            APP_MODULE.normalize_for_match("Rock & Roll"),
            APP_MODULE.normalize_for_match("Rock and Roll"),
        )
        self.assertEqual(
            APP_MODULE.normalize_for_match("Pokémon"),
            APP_MODULE.normalize_for_match("Pokemon"),
        )


if __name__ == "__main__":
    unittest.main()
