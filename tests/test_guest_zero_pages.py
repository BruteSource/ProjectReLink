"""(relink) Pages a free keeps under an import are zeroed only where the guest window's memfd holds pages (host/hos_main.c
hos_posix_guest_zero_pages, host/hos.h hos_guest_zero; no game).

On Linux the guest window is a memfd. A hole of it reads as zero, but a memset across it made the kernel give it a page,
zeroed: the pages a free keeps because the renderer imported them (hos_mem.c FreeMemoryPages and discard_pages, hos_svc.c
UnmapPhysicalMemory) became memory as the game gave them back. The function is cut out of host/hos_main.c as it is and built
over a stand-in window whose lseek answers SEEK_DATA / SEEK_HOLE from a list of extents, so it runs on any system:

  holes      a range all holes: nothing written, 0 (the old memset wrote every byte)
  edges      data extents across both ends and inside: exactly their part of the range zeroed, the holes untouched
  tail       data up to the file's end, past the range: zeroed up to the range's end, not past it
  nofd       no memfd (-1): -1, nothing written (the caller zeroes it whole)
  outside    a range not in the window, or past its end: -1, nothing written
  firstfail  the first seek failing (not ENXIO): -1, nothing written
  laterfail  a seek failing after one extent: that extent and everything after it zeroed (what holds data is not known)
  holefail   SEEK_HOLE failing: the rest of the range zeroed from the data on

python -I -B tests/test_guest_zero_pages.py [--cc gcc]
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

FIXTURE = r'''#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef ENXIO
#define ENXIO 6
#endif
#undef SEEK_DATA
#undef SEEK_HOLE
#define SEEK_DATA 3
#define SEEK_HOLE 4
typedef long long test_off_t;
#define off_t test_off_t
#define WIN (1u << 20)
#define GUEST_SPACE ((uint64_t)WIN)
static uint8_t window[WIN];
#define A64_MEM window
static int hos_guest_memfd = 7;
/* the memfd's extents that hold data, [lo, hi), sorted; file_end: its size */
static uint64_t ext[8][2];
static int next_ext;
static uint64_t file_end = WIN;
static int fail_at = -1, calls, fail_kind = SEEK_DATA;
static test_off_t lseek(int fd, test_off_t pos, int how) {
    if (fd != hos_guest_memfd) { errno = 9; return -1; }
    if (calls++ == fail_at && how == fail_kind) { errno = 5; return -1; }
    const uint64_t p = (uint64_t)pos;
    if (p >= file_end) { errno = ENXIO; return -1; }
    if (how == SEEK_DATA) {
        for (int i = 0; i < next_ext; i++) {
            if (p < ext[i][1]) return (test_off_t)(p > ext[i][0] ? p : ext[i][0]);
        }
        errno = ENXIO;
        return -1;
    }
    for (int i = 0; i < next_ext; i++) if (p >= ext[i][0] && p < ext[i][1]) return (test_off_t)ext[i][1];
    return (test_off_t)p;
}

@FUNC@

static int failures;
static void reset(void) {
    memset(window, 0xAA, sizeof window);
    next_ext = 0, file_end = WIN, fail_at = -1, calls = 0, fail_kind = SEEK_DATA, hos_guest_memfd = 7;
}
static void add(uint64_t lo, uint64_t hi) { ext[next_ext][0] = lo, ext[next_ext][1] = hi, next_ext++; }
/* every byte of [lo, hi) zero when want_zero, else untouched (0xAA) */
static void expect(const char *name, uint64_t lo, uint64_t hi, int want_zero) {
    for (uint64_t i = lo; i < hi; i++) {
        const int zero = window[i] == 0, kept = window[i] == 0xAA;
        if (want_zero ? !zero : !kept) {
            printf("FAIL %s: byte %#llx is %#x, want %s\n", name, (unsigned long long)i, window[i], want_zero ? "zero" : "untouched");
            failures++;
            return;
        }
    }
}
static void ret(const char *name, int got, int want) {
    if (got != want) { printf("FAIL %s: returned %d, want %d\n", name, got, want); failures++; }
}

int main(void) {
    const uint64_t K = 4096;
    reset();   /* holes */
    ret("holes", hos_posix_guest_zero_pages(window + 16 * K, 64 * K), 0);
    expect("holes", 0, WIN, 0);

    reset();   /* edges: data from before the range into it, one inside, one from inside past its end */
    add(8 * K, 20 * K), add(30 * K, 34 * K), add(60 * K, 90 * K);
    ret("edges", hos_posix_guest_zero_pages(window + 16 * K, 64 * K), 0);
    expect("edges", 0, 16 * K, 0), expect("edges", 16 * K, 20 * K, 1), expect("edges", 20 * K, 30 * K, 0);
    expect("edges", 30 * K, 34 * K, 1), expect("edges", 34 * K, 60 * K, 0), expect("edges", 60 * K, 80 * K, 1);
    expect("edges", 80 * K, WIN, 0);

    reset();   /* tail: data to the file's end, which is past the range (SEEK_HOLE answers the end) */
    file_end = 200 * K, add(100 * K, 200 * K);
    ret("tail", hos_posix_guest_zero_pages(window + 96 * K, 8 * K), 0);
    expect("tail", 0, 100 * K, 0), expect("tail", 100 * K, 104 * K, 1), expect("tail", 104 * K, WIN, 0);

    reset();   /* nofd */
    add(0, WIN), hos_guest_memfd = -1;
    ret("nofd", hos_posix_guest_zero_pages(window, 64 * K), -1);
    expect("nofd", 0, WIN, 0);

    reset();   /* outside: before the window, and past its end */
    add(0, WIN);
    static uint8_t other[64];
    memset(other, 0xAA, sizeof other);
    ret("outside", hos_posix_guest_zero_pages(other, sizeof other), -1);   /* (before the window or past it: -1 either way) */
    if (other[0] != 0xAA) { printf("FAIL outside: written\n"); failures++; }
    ret("outside-end", hos_posix_guest_zero_pages(window + WIN - K, 2 * K), -1);
    expect("outside", 0, WIN, 0);

    reset();   /* firstfail */
    add(0, WIN), fail_at = 0;
    ret("firstfail", hos_posix_guest_zero_pages(window, 64 * K), -1);
    expect("firstfail", 0, WIN, 0);

    reset();   /* laterfail: the second SEEK_DATA (the third seek) fails after one extent */
    add(4 * K, 8 * K), add(40 * K, 44 * K), fail_at = 2;
    ret("laterfail", hos_posix_guest_zero_pages(window, 64 * K), 0);
    expect("laterfail", 0, 4 * K, 0), expect("laterfail", 4 * K, 64 * K, 1), expect("laterfail", 64 * K, WIN, 0);

    reset();   /* holefail: SEEK_HOLE fails: from the data to the range's end */
    add(10 * K, 12 * K), fail_at = 1, fail_kind = SEEK_HOLE;
    ret("holefail", hos_posix_guest_zero_pages(window, 64 * K), 0);
    expect("holefail", 0, 10 * K, 0), expect("holefail", 10 * K, 64 * K, 1), expect("holefail", 64 * K, WIN, 0);

    if (failures) return 1;
    printf("PASS: imported pages zeroed only where the memfd holds pages (8 cases)\n");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    src = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    func = block(src, "int hos_posix_guest_zero_pages(void *p, size_t n) {")
    with tempfile.TemporaryDirectory(prefix="guest-zero-pages-") as tmp:
        tmp = Path(tmp)
        (tmp / "t.c").write_text(FIXTURE.replace("@FUNC@", func), encoding="utf-8")
        exe = tmp / ("t" + (".exe" if os.name == "nt" else ""))
        subprocess.run([a.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(tmp / "t.c"), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)])
        if r.returncode:
            raise SystemExit("FAIL: tests/test_guest_zero_pages.py (above)")


if __name__ == "__main__":
    main()
