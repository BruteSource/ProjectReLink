"""Two launcher fixes, read from launcher/*.cs (no .NET run, no game):

- issue 199: the Options pages' arrow keys turn a switch on or off as a click does. The shortcut switches act on Click
  (Install.cs ShortcutsChanged), and the arrows only set IsChecked: the switch moved and no shortcut was made or removed.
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

    # 199
    keys = body(home, "void OptionsKey(")
    arrows = keys[keys.index("Key.Left or Key.Right"):]
    box = arrows[arrows.index("Within<CheckBox>"):arrows.index("Within<Slider>")]
    if "ButtonBase.ClickEvent" not in box:
        failures.append("the arrows set a switch without the click its Click handlers wait for (issue 199)")
    if not re.search(r"if \(box\.IsChecked != dir > 0\)", box):
        failures.append("the arrows raise a click on a switch already in that position (a shortcut made again for nothing)")
    if "DesktopTick.Click += ShortcutsChanged" not in install:
        failures.append("the shortcut switches no longer act on Click: check what the arrows must raise")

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
    print("ok: arrows click the switches they move; DLSS turned on again builds only a game without it")


if __name__ == "__main__":
    main()
