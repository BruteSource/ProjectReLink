"""(relink) The shader preparation's real counts reach the launchers.

The game's --prepare-shaders says @@counts programs|predicted|noted <done> <total> and @@phase <words> beside its @@progress
(gpu/vk/vk_progress.h PrepareCountsLine; tests/test_prepare_counts.py checks that side). nx2/make_game.py runs it as the build's
last step:
- for RecompLauncher (--progress-lines) each of them is also said as "progress <0..1> <text>": the "shaders" share of the bar, the
  text "Preparing shaders · 5,000 of 65,000 programs" (RecompLauncher shows the text as it is)
- with --prepare no @@ line is printed, the progress lines only
- otherwise the @@ lines go on as they are, for ReLink's launcher, which has a "Prepare the shaders" step (launcher/Install.cs
  Stages, Weight) and shows the counts under it (ShaderCountText)
The game's own @@done and @@error still go on as plain text. No game, no GPU.

python -I -B tests/test_prepare_counts_relay.py
"""
import contextlib
import importlib.util
import io
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def load():
    sys.path.insert(0, str(ROOT / "nx2"))
    spec = importlib.util.spec_from_file_location("make_game_relay_check", ROOT / "nx2" / "make_game.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def feed(m, lines, on, prepare):
    m.progress_lines.update(on=on, lo=0.0, hi=0.0, text="", at=0.0, detail="")
    m.PREPARE = prepare
    out = io.StringIO()
    shown = []
    with contextlib.redirect_stdout(out):
        for line in lines:
            shown.append(m.show_prepared(line))
    return shown, out.getvalue().splitlines()


GAME = ["@@stage shaders Preparing shaders", "@@phase Reading the game's shaders", "@@progress 0.5",
        "@@counts programs 5000 65000", "@@counts noted 41 40", "@@counts other 1 2", "@@done F:/game", "a plain line"]


def main():
    failures = []
    m = load()
    lo, hi = m.STAGE_SHARE["shaders"]
    if hi != 1.0 or not lo < hi:
        failures.append("the shaders' share of the bar is not the build's end: %r" % ((lo, hi),))
    if any(b > m.STAGE_SHARE["shaders"][0] for _, b in (v for k, v in m.STAGE_SHARE.items() if k != "shaders")):
        failures.append("a step's share runs past where the shaders' begins")

    shown, said = feed(m, GAME, on=True, prepare=False)
    mid = lo + 0.5 * (hi - lo)
    want = ["progress %.3f Preparing shaders" % lo,
            "progress %.3f Preparing shaders \u00b7 Reading the game's shaders" % lo,
            "progress %.3f Preparing shaders \u00b7 Reading the game's shaders" % mid,
            "progress %.3f Preparing shaders \u00b7 5,000 of 65,000 programs" % mid,
            "progress %.3f Preparing shaders \u00b7 40 of 40 noted pipelines" % mid]   # (never past its total)
    if said != want:
        failures.append("--progress-lines: said %r, expected %r" % (said, want))
    if shown != GAME[:6] + ["done F:/game", "a plain line"]:
        failures.append("--progress-lines: the lines passed on were %r" % (shown,))

    shown, said = feed(m, GAME, on=False, prepare=False)
    if said or shown != GAME[:6] + ["done F:/game", "a plain line"]:
        failures.append("the launcher's build: said %r and passed on %r (the @@ lines go on as they are, nothing else is said)"
                        % (said, shown))

    shown, said = feed(m, GAME, on=False, prepare=True)
    if [s for s in shown[:6] if s is not None] or len(said) != 5:
        failures.append("--prepare: passed on %r, said %r (no @@ line, the progress lines only)" % (shown[:6], said))

    install = (ROOT / "launcher" / "Install.cs").read_text(encoding="utf-8")
    for need, why in (('("shaders", L("Préparer les shaders"', "the launcher has no shader step"),
                      ('["shaders"] = (', "the shader step has no share of the launcher's bar"),
                      ('line.StartsWith("@@counts ")', "the launcher does not read the counts"),
                      ('"programs" => L(', "the launcher does not word the programs' count")):
        if need not in install:
            failures.append("launcher/Install.cs: " + why)

    if failures:
        print("FAIL:\n  " + "\n  ".join(failures))
        return 1
    print("ok: the shader preparation's counts are said to RecompLauncher as progress text and passed on to ReLink's launcher")
    return 0


if __name__ == "__main__":
    sys.exit(main())
