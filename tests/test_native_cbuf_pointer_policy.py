"""gpu/vk/eden/shader_recompiler/ir_opt/native_cbuf_pointer_policy.h: which graphics stage accesses tracked to a constant
buffer other than c0 stay on the run-time address search. No GPU, no game data.

python -I tests/test_native_cbuf_pointer_policy.py
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent

FIXTURE = r'''
#include <cstdio>
#include <cstdlib>
#include "gpu/vk/eden/shader_recompiler/ir_opt/native_cbuf_pointer_policy.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    using native_cbuf_pointer_policy::leave_global;
    // (native, graphics, geometry, bank, address loads memory, mapped pointer)
    // a native vertex/task/mesh stage: an unmapped word left global, a mapped pointer kept
    CHECK(leave_global(true, true, true, 5, false, false));
    CHECK(!leave_global(true, true, true, 5, false, true));
    // the memory-origin rule: every geometry stage, native or not
    CHECK(leave_global(true, true, true, 5, true, true));
    CHECK(leave_global(false, true, true, 5, true, false));
    CHECK(!leave_global(false, true, true, 5, false, false));
    // the fragment stage: only the unmapped native word, not the memory-origin rule
    CHECK(leave_global(true, true, false, 5, false, false));
    CHECK(!leave_global(true, true, false, 5, false, true));
    CHECK(!leave_global(false, true, false, 5, true, false));
    CHECK(!leave_global(true, true, false, 5, true, true));
    // compute and c0 keep their paths
    CHECK(!leave_global(true, false, false, 5, true, false));
    CHECK(!leave_global(true, true, true, 0, true, false));
    std::puts("ok");
}
'''


def main():
    cxx = os.environ.get("CXX") or "clang++"
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / "fixture.cpp"
        exe = Path(d) / ("fixture.exe" if os.name == "nt" else "fixture")
        src.write_text(FIXTURE, encoding="utf-8")
        r = subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT), str(src), "-o", str(exe)],
                           capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            return 1
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print((r.stdout + r.stderr).strip())
        return r.returncode


if __name__ == "__main__":
    sys.exit(main())
