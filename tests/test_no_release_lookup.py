"""The builder does not update itself (docs/dev/reference/releases.md): the ReLink Launcher reads ReLink's signed releases, and
installs and updates each version's relink-builder. Nothing in it or the game asks a server for a release: no GitHub link,
no release lookup, and none of the old self-update's hooks.

(relink) But ReLink's own offer in the game: host/hos_update.c, started from host/hos_main.c when the game runs from a
builder's folder, asks ReLink's releases for a newer one and hands the update to the builder that made the folder
(RELINK_NO_UPDATE_CHECK=1: none). It stays until ReLink's releases are the launcher's."""
import os
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]

# (the code that used to ask GitHub for a release or install a newer builder, and must not now)
SOURCES = ["host/hos_main.c", "game/crates/relink-game/src/lib.rs", "builder/crates/relink-builder/src/main.rs", "builder/crates/build-driver/src/sources.rs"]


class NoLookup(unittest.TestCase):
    def test_no_builder_looks_for_a_release(self):
        for rel in SOURCES:
            text = (ROOT / rel).read_text(encoding="utf-8")
            for pattern in (r"api\.github\.com", r"github\.com/[^/\s\"]+/(Longshot|Hookshot)/releases", r"releases/latest",
                            r"NotRexed[/]ReLink", r"RELINK_LATEST_TAG", r"RELINK_LINUX_LIST",
                            r"latest_tag", r"update.builder", r"--fetched", r"run_latest_setup"):
                self.assertIsNone(re.search(pattern, text), "%s: %s" % (rel, pattern))
        # (relink) the offer is started once, at a start from the builder's folder
        main = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
        self.assertEqual(main.count("hos_update_check();"), 1)
        self.assertLess(main.index("if (GetFileAttributesA(beside_image) != INVALID_FILE_ATTRIBUTES) {"),
                        main.index("hos_update_check();"))

    def test_the_standalone_builders_are_gone(self):
        # (a release ships relink-builder alone: no AppImage, no Windows builder or setup)
        # (recomplauncher.json stays: relink-builder's own, for RecompLauncher's release zip)
        for gone in ("builder/ReLinkBuilder", "builder/setup", "builder/linux", "scripts/linux/appimage.sh",
                     "scripts/builder_package.py"):
            self.assertFalse((ROOT / gone).exists(), gone)


if __name__ == "__main__":
    os.environ.setdefault("PYTHONDONTWRITEBYTECODE", "1")
    unittest.main()
