"""host/names_native.c str_cmp (the game's inlined strcmp done natively, word by word) against the byte by byte loop it
replaced: the same x8-x14, the same polls, on equal, shorter, longer and differing names of every length to 40, at every
alignment, and on names that end at the last byte of a committed page with an inaccessible page after it (a word read past
the terminator there would fault). No game, no guest memory: guest addresses are host addresses here (A64_PTR identity).

python -I tests/test_names_native_cmp.py
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define GP(a) ((void *)(uintptr_t)(a))
typedef struct { int poll; } Ctx;
static int polls;
static inline void names_poll(Ctx *c) { (void)c; polls++; }
static inline uint32_t ld8(uint64_t a) { return *(const uint8_t *)GP(a); }
typedef struct {
    uint64_t x[32];
    uint32_t slot_type;
    uint64_t slot_key;
    int slots;
    int flags;
    int n, v;
} St;

/* the loop before: one byte at a time (the reference) */
static int ref_cmp(Ctx *c, St *s, uint64_t e, uint64_t t, uint32_t neg) {
    uint64_t x9 = t + 3, x10 = e + 3, x11 = 0x400000;
    uint32_t w8 = (uint32_t)e, w12 = 0, w13 = 0, w14 = 0;
    for (;;) {
        for (int64_t j = -3; j <= 4; j++) {
            w12 = ld8(x10 + (uint64_t)j);
            if (w12 == 0) w8 = 0;
            w13 = ld8(x9 + (uint64_t)j);
            w14 = w12 >= w13 ? 0u - neg : neg;
            if (w12 != w13) w8 = w14;
            if (w12 == 0 || w12 != w13) goto out;
        }
        x11 -= 8, x9 += 8, x10 += 8;
        if (x11 == 0) return 1;
        names_poll(c);
    }
out:
    s->x[8] = w8, s->x[9] = x9, s->x[10] = x10, s->x[11] = x11, s->x[12] = w12, s->x[13] = w13, s->x[14] = w14;
    return 0;
}

@STR_CMP@

static int failures;
static void one(const char *e, const char *t, uint32_t neg) {
    Ctx c = {0};
    St a, b;
    memset(&a, 0x5a, sizeof a), memset(&b, 0x5a, sizeof b);
    polls = 0;
    const int ra = ref_cmp(&c, &a, (uint64_t)(uintptr_t)e, (uint64_t)(uintptr_t)t, neg);
    const int pa = polls;
    polls = 0;
    const int rb = str_cmp(&c, &b, (uint64_t)(uintptr_t)e, (uint64_t)(uintptr_t)t, neg);
    const int pb = polls;
    if (ra != rb || pa != pb || memcmp(a.x, b.x, sizeof a.x)) {
        if (failures++ < 10)
            fprintf(stderr, "differs: \"%s\" vs \"%s\" neg %u: r %d/%d polls %d/%d x8 %llx/%llx x9 %llx/%llx\n", e, t, neg, ra, rb,
                    pa, pb, (unsigned long long)a.x[8], (unsigned long long)b.x[8], (unsigned long long)a.x[9],
                    (unsigned long long)b.x[9]);
    }
}

int main(void) {
    static char ea[256], ta[256];
    long cases = 0;
    srand(7);
    for (int len_e = 0; len_e <= 40; len_e++)
        for (int len_t = 0; len_t <= 40; len_t++)
            for (int oe = 0; oe < 8; oe++)
                for (int ot = 0; ot < 8; ot += 3)
                    for (int kind = 0; kind < 3; kind++) {
                        char *e = ea + 16 + oe, *t = ta + 16 + ot;
                        for (int i = 0; i < len_e; i++) e[i] = (char)('a' + (i * 7 + len_e) % 26);
                        e[len_e] = 0;
                        for (int i = 0; i < len_t; i++) t[i] = i < len_e ? e[i] : (char)('a' + i % 26);
                        t[len_t] = 0;
                        if (kind == 1 && len_t) t[rand() % len_t] ^= 0x20;   /* (one byte differs) */
                        if (kind == 2 && len_t) t[len_t - 1] = (char)0xe9;     /* (a high byte: unsigned compare) */
                        e[len_e + 1] = (char)(rand() & 0xff), t[len_t + 1] = (char)(rand() & 0xff);   /* (bytes past the end) */
                        one(e, t, 1), one(e, t, 0xffffffffu);
                        cases += 2;
                    }
    /* names ending at a page's last byte, the next page inaccessible */
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const size_t page = si.dwPageSize;
    char *pa = VirtualAlloc(NULL, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    char *pb = VirtualAlloc(NULL, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD old;
    if (!pa || !pb || !VirtualProtect(pa + page, page, PAGE_NOACCESS, &old) || !VirtualProtect(pb + page, page, PAGE_NOACCESS, &old)) {
        fprintf(stderr, "no guard pages\n");
        return 2;
    }
    for (int len = 0; len <= 40; len++)
        for (int kind = 0; kind < 2; kind++) {
            char *e = pa + page - 1 - len, *t = pb + page - 1 - len;
            for (int i = 0; i < len; i++) e[i] = t[i] = (char)('A' + i % 26);
            e[len] = t[len] = 0;
            if (kind && len) t[len / 2] = '#';
            one(e, t, 1);
            cases++;
        }
    printf("%ld cases, %d differ\n", cases, failures);
    return failures ? 1 : 0;
}
'''


def main():
    src = (ROOT / "host" / "names_native.c").read_text(encoding="utf-8")
    fn = block(src, "static int str_cmp(Ctx *c, St *s, uint64_t e, uint64_t t, uint32_t neg) {")
    code = HARNESS.replace("@STR_CMP@", fn)
    cc = os.environ.get("CC") or "clang"
    with tempfile.TemporaryDirectory() as d:
        c = Path(d) / "names_cmp.c"
        exe = Path(d) / "names_cmp.exe"
        c.write_text(code, encoding="utf-8")
        r = subprocess.run([cc, "-O2", "-std=gnu11", "-Wall", "-Werror", "-o", str(exe), str(c)], capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            return 1
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
        print((r.stdout + r.stderr).strip())
        return r.returncode
    return 0


if __name__ == "__main__":
    if os.name != "nt":
        print("skipped: the guard pages use the Win32 API")
        sys.exit(0)
    sys.exit(main())
