"""(relink) The update offer asks only for a release newer than the game folder's (host/hos_update.c tag_newer; no game).

The offer compared the tags for equality: a folder built from a newer version than the latest release (a test build of the
next release, a prerelease) was told "a new version of ReLink is out: v0.7.9.4 (this game is v0.7.9.5)" and asked to go
back. tag_newer is cut out of host/hos_update.c as it is and run over pairs whose answers are written here by hand:

  newer      a higher number in any place, also past 9 (v0.7.10 after v0.7.9.5)
  older      a lower number: never asked (the bug)
  same       the same tag: not asked
  longer     v0.7.9.5 after v0.7.9, v0.7.9 before v0.7.9.5
  suffix     with the same numbers, the release is newer than its "-rc1", the "-rc1" is not newer than the release
  words      tags that are not numbers: asked when they differ, as before

python -I -B tests/test_update_tag_newer.py [--cc gcc]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]

# (latest release, folder's version, offer expected)
CASES = [
    ("v0.7.9.5", "v0.7.9.4", 1),
    ("v0.8.0", "v0.7.9.5", 1),
    ("v1.0", "v0.9.9.9", 1),
    ("v0.7.10", "v0.7.9.5", 1),
    ("v0.7.9.4", "v0.7.9.5", 0),
    ("v0.7.9", "v0.7.10", 0),
    ("v0.6.0", "v0.7.0", 0),
    ("v0.7.9.5", "v0.7.9.5", 0),
    ("v0.7.9.5", "v0.7.9", 1),
    ("v0.7.9", "v0.7.9.5", 0),
    ("v0.7.9.5", "v0.7.9.5-rc1", 1),
    ("v0.7.9.5-rc1", "v0.7.9.5", 0),
    ("v0.7.9.5-rc2", "v0.7.9.5-rc1", 1),
    ("0.7.9.5", "v0.7.9.4", 1),
    ("nightly", "v0.7.9.5", 1),
    ("nightly", "nightly", 0),
]

FIXTURE = r'''#include <ctype.h>
#include <stdio.h>
#include <string.h>

@FUNC@

int main(void) {
    static const struct { const char *tag, *have; int want; } cases[] = {
@CASES@
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const int got = tag_newer(cases[i].tag, cases[i].have);
        if (got != cases[i].want) {
            printf("FAIL latest %s, folder %s: offer %d, want %d\n", cases[i].tag, cases[i].have, got, cases[i].want);
            failures++;
        }
    }
    if (failures) return 1;
    printf("PASS: the update offer asks only for a newer release (%u pairs)\n", (unsigned)(sizeof cases / sizeof cases[0]));
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    src = (ROOT / "host" / "hos_update.c").read_text(encoding="utf-8")
    func = block(src, "static int tag_newer(const char *tag, const char *have) {")
    cases = "\n".join('        {"%s", "%s", %d},' % c for c in CASES)
    with tempfile.TemporaryDirectory(prefix="update-tag-newer-") as tmp:
        tmp = Path(tmp)
        (tmp / "t.c").write_text(FIXTURE.replace("@FUNC@", func).replace("@CASES@", cases), encoding="utf-8")
        exe = tmp / ("t" + (".exe" if os.name == "nt" else ""))
        subprocess.run([a.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(tmp / "t.c"), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)])
        if r.returncode:
            raise SystemExit("FAIL: tests/test_update_tag_newer.py (above)")


if __name__ == "__main__":
    main()
