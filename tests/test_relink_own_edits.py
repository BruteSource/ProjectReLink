"""(relink) ReLink's own edits of the lifted game are made with nx2's other C edits off (the game's sites do those).

From T7 the game's edits were its Rust sites and nx2/chunks.py edit_c made none of nx2/oot_patches.py's: ReLink's own three,
which no site has, went with them. The item wheel's menu hook (host/oot_wheel.c hos_wheel_menu_tick) was not called, so the
wheel never opened, and the zstd sequence loop (host/zstd_native.c) and the name searches (host/names_native.c) ran lifted.
This checks oot_patches.patch_file_relink makes each once on a lift's text (and finds them made on a second pass), that
patch_file still makes them, and that edit_c's branch without nx2's edits runs them and stops a supported build without
them; and that the texture heap compaction's moves are told to the renderer again (the ground's stripes, issues
47 and 72), the host side T7 removed with nx2's edits restored."""
from pathlib import Path
import collections
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import oot_patches   # noqa: E402

KEYS = ("item wheel menu hook", "zstd sequence loop", "name searches")


def lift_text():
    names_body = "".join("    /* ... */\n" + anchor for anchor, _ in oot_patches.NAMES_EDITS)
    return ('#include "a64.h"\n'
            + oot_patches.MENU_TICK_HEAD + "    { hos_gameplay_hud_screen(c, f_1802f1380); }\n}\n"
            + oot_patches.ZSEQ_HEAD + "    /* nop/hint */\n}\n"
            + oot_patches.NAMES_HEAD + "    /* nop/hint */\n" + names_body + "}\n"
            + "void f_805b2b20(Ctx *__restrict A64_NOESC c) {\n}\n")


def main():
    bad = []
    s = lift_text()
    out, counts, lines = oot_patches.patch_file_relink(s, "code_x.c", True)
    for k in KEYS:
        if counts[k] != 1:
            bad.append("patch_file_relink made %r %d times, not once" % (k, counts[k]))
    if "hos_wheel_menu_tick(c, c->x[0]);" not in out or "extern int hos_wheel_menu_tick(Ctx *c, uint64_t screen);" not in out:
        bad.append("the wheel's menu hook is not at f_802f1380's head with its declaration")
    if oot_patches.ZSEQ_CALL not in out:
        bad.append("f_801102e0 does not call the native zstd sequence loop")
    if out.count("hos_names_lower(c)") != 1:
        bad.append("f_805aeea0 does not call the native name searches")
    again, counts2, _ = oot_patches.patch_file_relink(out, "code_x.c", True)
    if again != out or any(counts2[k] != 1 for k in KEYS):
        bad.append("a second pass changes the text or does not count the edits made: %s" % dict(counts2))
    _, counts3, _ = oot_patches.patch_file_relink(s, "code_x.c", False)
    if counts3["zstd sequence loop"] or counts3["name searches"]:
        bad.append("another build than the supported one gets the supported build's native loops")
    _, counts4, _ = oot_patches.patch_file(s, "code_x.c", True)
    for k in KEYS:
        if counts4[k] != 1:
            bad.append("patch_file (nx2's edits on) made %r %d times" % (k, counts4[k]))
    chunks = (ROOT / "nx2" / "chunks.py").read_text(encoding="utf-8")
    off = chunks[chunks.find("oot_patches: off ("):]
    off = off[:off.find("found = [0] * len(oot_patches.OUT_EDITS)")]
    if "_each(_edit_relink" not in off:
        bad.append("edit_c's branch without nx2's edits does not make ReLink's own")
    if not re.search(r"if supported and whole:.*raise SystemExit", off, re.S):
        bad.append("a supported build without ReLink's own edits is not stopped")
    # (the ground's stripes, issues 47 and 72: the compaction's moves told to the renderer, its host side with it)
    lift = (ROOT / "nx2" / "lift.py").read_text(encoding="utf-8")
    if not re.search(r"if a\.standalone and not NX2_EDITS:[^\n]*\n\s+import oot_tex_move\n\s+oot_tex_move\.install\(L, img\)", lift):
        bad.append("nx2/lift.py does not install oot_tex_move with nx2's edits off")
    host = (ROOT / "host" / "oot_tex_move.c")
    if not host.is_file() or "void hos_tex_moving(uint64_t from, uint64_t size, uint64_t to) {" not in host.read_text(encoding="utf-8"):
        bad.append("host/oot_tex_move.c does not define hos_tex_moving, which the lifted compaction calls")
    elif "rx_nvn_vmap_changing(from, size)" not in host.read_text(encoding="utf-8"):
        bad.append("hos_tex_moving does not have the renderer write the texture back")
    if "SW(HOS_TEX_MOVE_FLUSH," not in (ROOT / "gpu" / "vk" / "switches.def").read_text(encoding="utf-8"):
        bad.append("HOS_TEX_MOVE_FLUSH has no row in gpu/vk/switches.def")
    for line in bad:
        print("FAIL: " + line)
    if bad:
        sys.exit(1)
    print("PASS: ReLink's own edits (item wheel hook, native zstd sequence loop, native name searches, the compaction's moves) made with nx2's off")


if __name__ == "__main__":
    main()
