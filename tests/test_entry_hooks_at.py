"""(relink) nx2/entry_hooks.py reads the three forms of host/hos.h's SDK entry hooks: ENTRY_HOOK_SYM(sym),
ENTRY_HOOK_SYM_FROM(sym, min) and ENTRY_HOOK_SYM_AT(sym[, flag]), the last given the function's guest entry and asked
only while its host byte is not 0 (host/sdk_maths.c's SDK maths). Before, the AT form was read by nothing: its hooks were
compiled and never called. The hooks are in the lift's key (a hook added lifts again)."""
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import kit  # noqa: E402,F401  (a64-kit on the path)
import entry_hooks  # noqa: E402

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)


def main():
    with tempfile.TemporaryDirectory() as d:
        (Path(d) / "a.c").write_text(
            "ENTRY_HOOK_SYM(memcpy) { return 0; }\n"
            "ENTRY_HOOK_SYM_FROM(memset, 8) { return 0; }\n"
            "ENTRY_HOOK_SYM_AT(powf, game_libm_active) { return 1; }\n"
            "ENTRY_HOOK_SYM_AT(tanf) { return 1; }\n"
            "  ENTRY_HOOK_SYM_AT(indented, x) { return 1; }\n", encoding="utf-8")
        got = entry_hooks.hooks(d)
        want = {"memcpy": (0, False, None), "memset": (8, False, None), "powf": (0, True, "game_libm_active"),
                "tanf": (0, True, None)}
        check(got == want, "hooks %r, expected %r" % (got, want))
        check(entry_hooks.hooked_symbols(d) == ["memcpy", "memset>=8", "powf@entry?game_libm_active", "tanf@entry"],
              "key text %r" % entry_hooks.hooked_symbols(d))
    plain = entry_hooks.line("memcpy")
    check("entry_sym_memcpy(c)) return;" in plain and "uint64_t" not in plain, "plain line: " + plain)
    at = entry_hooks.line("powf", 0, 0x7100001230, "game_libm_active")
    check("extern int entry_sym_powf(Ctx *A64_NOESC, uint64_t);" in at, "AT declaration: " + at)
    check("extern unsigned char game_libm_active;" in at, "enable byte declaration: " + at)
    check("__atomic_load_n(&game_libm_active, __ATOMIC_RELAXED) && entry_sym_powf(c, 0x7100001230ULL)" in at,
          "AT call: " + at)
    sized = entry_hooks.line("memset", 8)
    check("c->x[2] >= 8ULL && entry_sym_memset(c)" in sized, "size gate: " + sized)
    # (the repository's own: the SDK maths hooks are read)
    real = entry_hooks.hooks()
    for sym in ("powf", "expf", "acos", "log2f", "log10f", "tanf"):
        check(real.get(sym) == (0, True, "game_libm_active"), "host/sdk_maths.c %s: %r" % (sym, real.get(sym)))
    check(real.get("memcpy") == (0, False, None), "host's memcpy hook: %r" % (real.get("memcpy"),))
    if failures:
        raise SystemExit("FAIL: " + "; ".join(failures))
    print("PASS: the three entry hook forms are read, the AT form given its entry behind its enable byte")


if __name__ == "__main__":
    main()
