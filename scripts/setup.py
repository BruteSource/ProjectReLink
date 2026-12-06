"""Set up a clone for development, the part of docs/dev/setup.md that needs no account: run it as `mise run setup`, which
first installs, on Linux, the headers, glslang and Python packages the game-free checks use.
Safe to run again: each step does only what is missing, then a summary says what was done and what is left for you.

    - the pre-commit and commit-msg hooks (pre-commit install)
    - Rust, which a build compiles relink-builder with
    - tools.lock's build tools behind the checkout's tools/: `mise run tools` when they are missing (one install in the
      PC's shared tools-store, which dev.py's builds use too; tools/ links to it)

It never signs in and never reads or writes a token: sign in yourself (`gh auth login`).
Standard library only.

    python -I scripts/setup.py
"""
import argparse
import os
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SETUP_DOC = "docs/dev/setup.md"


def run(cmd, cwd=None, timeout=300):
    """A command's exit code and its output (stdout and stderr together), or (None, why) when it could not start"""
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")   # (a public clone never needs a password: never wait for one)
    try:
        r = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           encoding="utf-8", errors="replace", timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, str(e)
    return r.returncode, r.stdout.strip()


def last_line(text):
    return text.strip().splitlines()[-1] if text.strip() else "no output"


def hooks(done, todo):
    """The hooks .pre-commit-config.yaml asks for (default_install_hook_types: pre-commit and commit-msg)"""
    if not (ROOT / ".git").exists():
        todo.append("git hooks: this checkout has no .git (a jj workspace without git?): run pre-commit install in a "
                    "colocated checkout")
        return
    if not shutil.which("pre-commit"):
        todo.append("git hooks: pre-commit is not on PATH; run mise install, then mise run setup")
        return
    code, out = run(["pre-commit", "install"], cwd=ROOT)
    if code == 0:
        done.append("git hooks: pre-commit and commit-msg installed")
    else:
        todo.append("git hooks: pre-commit install failed (%s)" % last_line(out))


RUST = "1.99"   # (mise.toml's: relink-builder and the lifter, docs/dev/reference/builder.md)


def toolchain(done, todo):
    """What a game build needs here: Rust, to compile relink-builder (dev.py does, and installs tools.lock's build tools
    itself, the ones players' builders use)"""
    cargo = shutil.which("cargo")
    if not cargo:
        todo.append("Rust: no cargo; `mise install` puts mise.toml's Rust %s on the PATH (%s)" % (RUST, SETUP_DOC))
        return
    code, out = run([cargo, "--version"], timeout=60)
    version = out.split()[1] if code == 0 and len(out.split()) > 1 else "?"
    if version.startswith(RUST + "."):
        done.append("Rust: cargo %s (relink-builder; dev.py installs tools.lock's build tools)" % version)
    else:
        todo.append("Rust: cargo %s, not %s: `mise install` (mise.toml pins it) (%s)" % (version, RUST, SETUP_DOC))


def build_tools(done, todo):
    """tools.lock's build tools for the checkout (`mise run tools`, `dev.py tools`: installed once into the PC's shared
    tools-store, the checkout's tools/ and .tools/ links to it), which `relink-builder --root .` compiles with as a
    player's build does"""
    installed = sorted(p.name for p in (ROOT / ".tools").glob("*")) if (ROOT / ".tools").is_dir() else []
    if installed:
        done.append("build tools: tools.lock's in tools/ (%s)" % ", ".join(installed))
    else:
        todo.append("build tools: `mise run tools` links tools.lock's from the PC's shared tools-store into tools/ (%s)"
                    % SETUP_DOC)


def main():
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    done, todo = [], []
    for step in (hooks, toolchain, build_tools):
        step(done, todo)
    print("setup: done")
    for line in done:
        print("  - " + line)
    if todo:
        print("setup: left for you")
        for line in todo:
            print("  - " + line)
    print("To push: gh auth login, then gh repo fork --remote (%s)" % SETUP_DOC)


if __name__ == "__main__":
    main()
