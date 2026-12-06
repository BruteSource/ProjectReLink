"""The program cache's stamp does not depend on the order of the environment (issue 174).

relink_env.txt's lines are set in the file's order, so the same switches written in another order reached the process in
another order. vk_shader.cpp translator_stamp used to hash each switch as it walked _environ: the same switches made another
stamp and every shader was prepared again. It must collect them, sort them by name, then hash them. This reads the source
and checks that shape, and replays the hashing in Python on two orders of the same lines to show why it matters.
No game or GPU is needed.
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


def fnv(lines):
    h = 1469598103934665603
    for line in lines:
        for b in line.encode():
            h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def main():
    failures = []
    text = (ROOT / "gpu" / "vk" / "vk_shader.cpp").read_text(encoding="utf-8")
    stamp = body(text, "translator_stamp()")
    walk = stamp.index("_environ")
    loop = body(stamp[walk - 40:], "for (char** e")
    if "add(" in loop:
        failures.append("translator_stamp hashes a switch while it walks _environ: the stamp follows the environment's order")
    if "vars.push_back(*e)" not in loop:
        failures.append("translator_stamp no longer collects the switches it hashes")
    sort_at = stamp.find("std::sort(vars.begin(), vars.end()")
    hash_at = stamp.find("for (const char* v : vars) add(v, strlen(v))")
    if sort_at < 0:
        failures.append("translator_stamp does not sort the switches by name")
    if hash_at < 0 or (sort_at >= 0 and hash_at < sort_at):
        failures.append("translator_stamp does not hash the switches after sorting them")
    if not re.search(r"strcmp\(a, b\) < 0", stamp):
        failures.append("the switches are not sorted by their text")

    # Why it matters: the same lines in another order hash differently unless they are sorted first
    one = ["RX_VK_MESH=1", "EDEN_X=2", "RX_VK_NAN=0"]
    two = list(reversed(one))
    if fnv(one) == fnv(two):
        failures.append("self-check: the replayed hash does not depend on order, the check proves nothing")
    if fnv(sorted(one)) != fnv(sorted(two)):
        failures.append("self-check: sorted lines hash differently")

    for f in failures:
        print("FAIL:", f)
    if failures:
        sys.exit(1)
    print("ok: translator_stamp sorts the switches by name before it hashes them")


if __name__ == "__main__":
    main()
