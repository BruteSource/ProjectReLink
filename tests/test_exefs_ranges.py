"""(relink) nx2/exefs_patches.py's ranges line: what the native hooks read (game/crates/relink-game/src/switches.rs
read_ranges takes the list's LAST line, "# patch-ranges-v1 " and a JSON list of half-open offsets in main's image). A build
with no patch writes it too (the empty set); without it the hooks that guard their code (bounds, physics' support) decline
every call."""
import json
import os
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import exefs_patches  # noqa: E402

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)


def ranges_of(text):
    last = text.splitlines()[-1]
    check(last.startswith("# patch-ranges-v1 "), "the list's last line is not the ranges line: %r" % last)
    return json.loads(last[len("# patch-ranges-v1 "):])


def written(files):
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "exefs_patches.txt")
        exefs_patches.write_list(files, p)
        return open(p, encoding="utf-8").read()


def f(kind, offsets, on=True):
    return {"mod": "m", "file": "a.ips", "hash": "00000000", "kind": kind, "note": "", "on": on,
            "writes": [[o, 0] for o in offsets]}


def main():
    # (no patch: the empty set, said)
    check(ranges_of(written([])) == [], "no patch: not []")
    # (runs of consecutive bytes; two files overlapping and touching merge; other kinds take no range)
    files = [f("code", [0x10, 0x11, 0x12, 0x20]), f("data", [0x13, 0x14, 0x30]), f("other", [0x40]),
             f("off", [], on=False), f("unsupported", [0x50])]
    want = [[0x10, 0x15], [0x20, 0x21], [0x30, 0x31]]   # (0x10-0x12 and 0x13-0x14 touch: one span)
    got = ranges_of(written(files))
    check(got == want, "ranges %r, expected %r" % (got, want))
    # (the comment lines are what the loader skips; the file lines stay tab-separated)
    text = written(files)
    rows = [l for l in text.splitlines() if not l.startswith("#")]
    check(len(rows) == 4 and all(len(r.split("\t")) == 5 for r in rows), "the file rows: %r" % rows)
    if failures:
        raise SystemExit("FAIL: " + "; ".join(failures))
    print("PASS: the ExeFS list ends with the patched ranges, the empty set when no patch is taken")


if __name__ == "__main__":
    main()
