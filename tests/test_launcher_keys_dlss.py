"""Two launcher fixes, read from launcher/*.cs (no .NET run, no game):

- issue 199: the Options pages' arrow keys set a switch's IsChecked, which raises no Click. The shortcut switches acted on Click
  (Install.cs ShortcutsChanged): the switch moved and no shortcut was made or removed. They act on Checked and Unchecked now.
- issue 200: turning NVIDIA DLSS off and on again built the game again although the folder was still built with it
  (make_game.py place_ngx_runtime leaves DLSS's runtime in <game>/ngx while it is). Turned on, it builds again only when
  that runtime is not there.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def body(text, marker):
    start = text.index(marker)
    opening = text.index("{", start)
    depth = 0
    for at in range(opening, len(text)):
        depth += text[at] == "{"
        depth -= text[at] == "}"
        if depth == 0:
            return text[start:at + 1]
    raise SystemExit("unterminated block: " + marker)


def main():
    failures = []
    home = (ROOT / "launcher" / "Home.cs").read_text(encoding="utf-8")
    install = (ROOT / "launcher" / "Install.cs").read_text(encoding="utf-8")
    settings = (ROOT / "launcher" / "Settings.cs").read_text(encoding="utf-8")
    make_game = (ROOT / "nx2" / "make_game.py").read_text(encoding="utf-8")

    # 199: the arrows set IsChecked (no Click), so the shortcut switches listen to Checked and Unchecked
    keys = body(home, "void OptionsKey(")
    arrows = keys[keys.index("Key.Left or Key.Right"):]
    box = arrows[arrows.index("Within<CheckBox>"):arrows.index("Within<Slider>")]
    if "box.IsChecked = dir > 0" not in box:
        failures.append("the arrows no longer set a switch's IsChecked: check what the shortcut switches listen to")
    rows = body(install, "void BuildShortcutRows(")
    if re.search(r"(DesktopTick|StartTick)\.Click \+=", rows):
        failures.append("a shortcut switch acts on Click, which the arrows do not raise (issue 199)")
    if not re.search(r"tick\.Checked \+= ShortcutsChanged; tick\.Unchecked \+= ShortcutsChanged;", rows) or \
            "new[] { DesktopTick, StartTick }" not in rows:
        failures.append("the shortcut switches do not act on Checked and Unchecked (issue 199)")
    built = body(install, "void Built(")
    changed = body(install, "void ShortcutsChanged(")
    if "settingTicks = true" not in built or "!settingTicks" not in changed:
        failures.append("the end of an install sets the switches without a guard: they would make the shortcuts again")

    # 200
    dlss = body(home, "OnSwitch(NvidiaDlss")
    if "!Game.HasDlss(s.Folder)" not in dlss or "Rebuild(" not in dlss:
        failures.append("turning NVIDIA DLSS on builds the game again even when it is still built with it (issue 200)")
    has = body(settings, "public static bool HasDlss(")
    if 'Path.Combine(folder, "ngx", "nvngx_dlss.dll")' not in has:
        failures.append("Game.HasDlss does not look for DLSS's runtime in the game's ngx folder")
    at = make_game.index("def place_ngx_runtime(out):")
    place = make_game[at:make_game.index("\ndef ", at + 1)]
    if 'os.path.join(out, "ngx"' not in place or "os.remove(stale)" not in place:
        failures.append("make_game.py no longer puts DLSS's runtime in <game>/ngx and takes it away without DLSS: HasDlss is wrong")
    ngx = (ROOT / "scripts" / "ngx_sdk.py")
    if ngx.is_file() and "nvngx_dlss.dll" not in ngx.read_text(encoding="utf-8"):
        failures.append("scripts/ngx_sdk.py's Windows runtime is no longer nvngx_dlss.dll")

    for f in failures:
        print("FAIL:", f)
    if failures:
        sys.exit(1)
    print("ok: the shortcut switches act on what the arrows set; DLSS turned on again builds only a game without it")


if __name__ == "__main__":
    main()
