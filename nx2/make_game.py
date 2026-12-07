"""A game folder from the user's own dump: what the builder app (builder/) runs.

    python -I nx2/make_game.py --nup <file.nup> --out <folder> [--work <folder>] [--jobs <n>]
    python -I nx2/make_game.py --romfs <dir> --exefs <dir> --out <folder> [--work <folder>] [--jobs <n>]
    python -I nx2/make_game.py --check --nup <file.nup>       (or --exefs <dir>: is this the right game and version?)
    python -I nx2/make_game.py --update <folder>             (a folder built before, again with these tools: the game files it keeps)
    python -I nx2/make_game.py --game <file.nup or folder> --out <folder> [--progress-lines]
                                                            (one path for the copy; RecompLauncher's setup step, recomplauncher.json)
    python -I nx2/make_game.py --game <.nup or folder> --prepare   (a launcher's quiet build: --out defaults to ~/Games/ReLink; no
                                                                    @@ lines, "progress <0..1> <text>" lines and an "error <text>"
                                                                    line on stdout, exit 0 when the game is built; with --check,
                                                                    its "check ok|bad" line)

The folder holds the executable and all it needs, started with a double click: nothing goes back into the repository, and no game
data ever comes with the tools. Lines the app reads, each on its own line of stdout:

    @@stage <id> <text>      a step begins
    @@progress <0..1>        how far that step is
    @@plan <changed> <total> how many files the compile rebuilds, of all of them
    @@file <name> <seconds> <new|cached|again>   one module's build
    @@eta <seconds>          the compile's time left, from what the earlier builds measured on this PC
    @@times <total> <compile> <previous|-1>      finished: this build's times beside the last one's
    @@check <ok|bad> <text>  (--check) the answer
    @@done <folder>          finished
    @@error <text>           stopped

and one plain line the builders also read (older ones only show it): "the shaders were not prepared now (<why>): ..." when the
build's last step, the shaders' preparation, was skipped or failed and is left to the game's first start (NOT_PREPARED)
"""
import argparse
import contextlib
import filecmp
import glob
import hashlib
import importlib.util
import json
import os
import queue
import re
import shutil
import stat
import subprocess
import threading
import time
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PY = [sys.executable, "-I", "-u", "-X", "utf8"]   # (utf8: every step's output in UTF-8 whatever the console's code page: lift.py crashed on a letter)   # (-u: the steps' output as it comes, not in 8 KB blocks minutes apart)
BUILD_ID = "e0f3ccfa"   # (the version the patches, the hot list and the profile were made from)
STARTED = time.time()   # (the build's total time, kept in build_times.json and said as @@times)
sys.path[:0] = [HERE, os.path.join(ROOT, "third_party", "a64-kit", "tools")]   # (python -I leaves the script folder off)
import toolchain as _toolchain
import disk as _disk
# (relink) RX_TARGET=windows on Linux: the Windows game, with llvm-mingw's Linux release (RELINK_MINGW, or llvm-mingw
# beside the builder), to run under Proton or copy to a Windows PC
LINUX, CROSS = not _toolchain.windows(), _toolchain.windows() and os.name != "nt"
# (SDL2.dll is sdl2-compat: it loads SDL3.dll from beside the exe. Left out of bin\ since v2.0.0, it said "Failed loading SDL3
# library" three times and no controller worked: Discord #bug-reporting, 11-08)
BESIDE = ["relink", "relink_vk.so", "libSDL2-2.0.so.0"] if LINUX else ["relink-game.exe", "relink_vk.dll", "SDL2.dll", "SDL3.dll", "wgpu_native.dll", "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll", "amd_fidelityfx_vk.dll", "LICENSE-FidelityFX.txt"]
LANGUAGES = [("en-US", "English (US)"), ("en-GB", "English (UK)"), ("fr", "French (France)"), ("fr-CA", "French (Canada)"), ("de", "German"),
             ("it", "Italian"), ("es", "Spanish (Spain)"), ("es-419", "Spanish (Latin America)"), ("pt-BR", "Portuguese (Brazil)"), ("nl", "Dutch"),
             ("pl", "Polish"), ("ru", "Russian"), ("ja", "Japanese"), ("ko", "Korean"), ("zh-Hans", "Chinese (Simplified)"),
             ("zh-Hant", "Chinese (Traditional)")]


def no_throttle(handle=None):
    """(issue 87) Windows' power throttling (EcoQoS) slows a background window's processes to almost nothing on some machines: the
    build sat at 0% CPU. Turned off for this process, or the one whose handle this is"""
    if os.name != "nt":
        return
    import ctypes
    class State(ctypes.Structure):
        _fields_ = [("Version", ctypes.c_ulong), ("ControlMask", ctypes.c_ulong), ("StateMask", ctypes.c_ulong)]
    k = ctypes.WinDLL("kernel32")
    k.GetCurrentProcess.restype = ctypes.c_void_p
    k.SetProcessInformation.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_ulong]
    s = State(1, 1, 0)   # (PROCESS_POWER_THROTTLING_EXECUTION_SPEED in the mask, off in the state)
    try:
        k.SetProcessInformation(ctypes.c_void_p(int(handle)) if handle else k.GetCurrentProcess(), 4, ctypes.byref(s), ctypes.sizeof(s))
    except (OSError, ValueError, TypeError):
        pass


# (--progress-lines, RecompLauncher's setup step: recomplauncher.json) each step is also said as "progress <0..1> <text>", its share
# of the whole build, the line RecompLauncher shows under the step. The @@ lines stay as they are. The compile is most of a build
# (and the game's own --prepare-shaders after them, "shaders": minutes on some GPUs, its bar and its counts: prepared_line)
STAGE_SHARE = {"read": (0.0, 0.1), "lift": (0.1, 0.25), "compile": (0.25, 0.9), "finish": (0.9, 0.93), "shaders": (0.93, 1.0)}
progress_lines = {"on": False, "lo": 0.0, "hi": 0.0, "text": "", "at": 0.0, "detail": ""}


OUT_LOCK = threading.RLock()   # (whole lines: the steps that run beside the lift and the compile (Background) print too)


def out_line(line, file=None):
    with OUT_LOCK:
        print(line, file=file, flush=True)


PREPARE = False   # (--prepare) say() prints only the "progress <0..1> <text>", "error" and "check" lines, not the @@ lines


def say_prepare(words):
    p = progress_lines
    if words[0] == "stage" and len(words) > 2:
        p["lo"], p["hi"] = STAGE_SHARE.get(words[1], (p["hi"], p["hi"]))
        p["text"] = " ".join(words[2:])
        out_line("progress %.3f %s" % (p["lo"], p["text"]))
    elif words[0] == "progress" and len(words) > 1:
        try:
            f = min(1.0, max(0.0, float(words[1])))
        except ValueError:
            return
        out_line("progress %.3f %s" % (p["lo"] + f * (p["hi"] - p["lo"]), p["text"]))
    elif words[0] in ("error", "check"):   # (on stdout, the only stream a launcher reads)
        out_line(" ".join(words))
    elif words[0] == "done":
        out_line("progress 1 The game is ready")


def say(*words):
    if PREPARE:
        return say_prepare([str(w) for w in words])
    out_line("@@" + " ".join(str(w) for w in words))
    p = progress_lines
    if not p["on"] or not words:
        return
    if words[0] == "stage" and len(words) >= 3:
        p["lo"], p["hi"] = STAGE_SHARE.get(words[1], (p["hi"], p["hi"]))
        p["text"] = " ".join(str(w) for w in words[2:])
        out_line("progress %.3f %s" % (p["lo"], p["text"]))
    elif words[0] == "progress" and len(words) == 2:
        try:
            f = min(1.0, max(0.0, float(words[1])))
        except ValueError:
            return
        out_line("progress %.3f %s" % (p["lo"] + f * (p["hi"] - p["lo"]), p["text"]))
    elif words[0] == "done":
        out_line("progress 1 The game is ready")


def check_writable(out):
    """The game folder must take new files before anything is read into it. A folder under Program Files (or another protected
    place) only takes them with administrator rights, and the build used to stop minutes later inside nup.py with a bare
    "PermissionError: [WinError 5]" on its .game folder"""
    probe = os.path.join(out, ".relink_write_check")
    try:
        os.makedirs(out, exist_ok=True)
        with open(probe, "w") as f:
            f.write("ok")
        os.remove(probe)
    except PermissionError as e:
        protected = [os.environ.get(k) for k in ("ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "SystemRoot")]
        inside = any(d and os.path.normcase(os.path.abspath(out)).startswith(os.path.normcase(os.path.abspath(d)) + os.sep)
                     for d in protected)
        where = (" Windows protects folders under Program Files and Windows, and only lets administrators write there."
                 if inside else "")
        example = "~/Games/ReLink" if LINUX else r"C:\Games\ReLink"
        fail("The game folder %s can't be written to (%s).%s In ReLink, choose a game folder of your own, for example "
             "%s, and build again." % (out, e.strerror or e, where, example))


def fail(text):
    say("error", text)
    sys.exit(1)


def failure_reason(lines):
    """The line a stopped step is named with. Only the last 12 lines used to be kept, so a compiler's "error:" hundreds
    of lines earlier was replaced by "compiled in 790s, 1 failed"."""
    tail, seen = [], None
    for line in lines:
        tail = (tail + [line])[-12:]
        if "error:" in line.lower() and "CalledProcessError" not in line:
            seen = line
    if seen is not None:
        return seen
    return tail[-1] if tail else "no output"


def killed_reason():
    """(issues 478, 768, 807) A step stopped by SIGKILL or SIGTERM from outside the build: the builder's own Cancel stops make_game
    with it, so this is the system's, the kernel's or a desktop's low-memory killer most likely. Its last lines then said nothing
    of that (the lift's emit processes failing on their result pipe, BrokenPipeError, or the lift's last progress line)"""
    total = None
    try:
        with open("/proc/meminfo") as f:
            total = next((round(int(l.split()[1]) / (1 << 20)) for l in f if l.startswith("MemTotal:")), None)   # (kB, to the nearest GB)
    except (OSError, ValueError, IndexError):
        pass
    return ("the system stopped it, most likely because the PC ran out of memory%s. Close other programs and build again"
            % (" (%d GB here)" % total if total else ""))


def reported(line):
    """The sentence a builder shows. @@check is '@@check <ok|bad> <text>'; @@error is '@@error <text>'. None otherwise."""
    if line.startswith("@@error "):
        return line[len("@@error "):]
    if line.startswith("@@check "):
        parts = line.split(" ", 2)
        return parts[2] if len(parts) == 3 else ""
    return None


class LogStream:
    """Keep console output live while also saving it to the build log."""
    def __init__(self, console, log):
        self.console, self.log = console, log

    def write(self, text):
        result = self.console.write(text)
        self.log.write(text)
        self.flush()
        return result

    def flush(self):
        self.console.flush()
        self.log.flush()

    def __getattr__(self, name):
        return getattr(self.console, name)


@contextlib.contextmanager
def build_log(path):
    if path is None:
        yield
        return
    try:
        log = open(path, "w", encoding="utf-8", newline="\n")
    except OSError as e:
        fail("Could not open build log %s: %s" % (path, e))
    with log:
        with contextlib.redirect_stdout(LogStream(sys.stdout, log)), contextlib.redirect_stderr(LogStream(sys.stderr, log)):
            yield


TIMES_FORMAT = 1
KEEP_BUILDS = 20


def times_path(work):
    """Where the builds' times are kept: beside the object cache, in the builder's own folder (LOCALAPPDATA\\ReLink
    on Windows, ~/.cache/relink-builder on Linux). A builder update keeps it, so the next build still knows what this PC
    took, and the one after that can compare."""
    return os.path.join(work, "build_times.json")


def load_times(work):
    """The seconds each module took on this PC, and the last builds' totals; a fresh record when there is none to trust
    (missing, half written, or written by another version of the tools)."""
    data = {"format": TIMES_FORMAT, "builds": [], "seconds": {}}
    try:
        with open(times_path(work), encoding="utf-8") as f:
            old = json.load(f)
    except (OSError, ValueError):
        return data
    if not isinstance(old, dict) or old.get("format") != TIMES_FORMAT:
        return data
    builds = old.get("builds")
    if isinstance(builds, list):
        data["builds"] = [b for b in builds
                          if isinstance(b, dict) and isinstance(b.get("total_seconds"), (int, float))][-KEEP_BUILDS:]
    seconds = old.get("seconds")
    if isinstance(seconds, dict):
        data["seconds"] = {str(k): float(v) for k, v in seconds.items()
                           if isinstance(v, (int, float)) and not isinstance(v, bool)}
    return data


def save_times(work, data):
    """The whole file at once: a build stopped while writing it leaves the last record in place."""
    path = times_path(work)
    try:
        os.makedirs(work, exist_ok=True)
        with open(path + ".new", "w", encoding="utf-8") as f:
            json.dump(data, f, indent=1, sort_keys=True)
            f.write("\n")
        os.replace(path + ".new", path)
    except OSError as e:
        print("the build times were not saved (%s)" % e, flush=True)


def trim_object_cache(cache):
    """(relink) The compiled objects of this build kept in the object cache, the others removed; their bytes. An update then
    compiles only the chunks whose lifted code, headers or flags changed (an engine change in host/ or gpu/ alone: none of the
    game's 80 chunks) instead of the hour of a first build. The translated C (sa\\gen, ~1.3 GB) and the link's objects still go.
    RELINK_KEEP_OBJECTS=0: the cache goes too, as before"""
    if os.environ.get("RELINK_KEEP_OBJECTS", "1") in ("", "0") or not os.path.isdir(cache):
        shutil.rmtree(cache, ignore_errors=True)
        return 0
    try:
        with open(os.path.join(cache, "in_use.txt")) as f:
            keep = {line.strip() + ".o" for line in f if line.strip()}
    except OSError:   # (no list: a build that did not get to the end of its compile keeps nothing)
        shutil.rmtree(cache, ignore_errors=True)
        return 0
    kept = 0
    for name in os.listdir(cache):
        path = os.path.join(cache, name)
        if name in keep:
            kept += os.path.getsize(path)
        elif name != "in_use.txt":
            try:
                os.remove(path)
            except OSError:
                pass
    return kept


def record_times(work, files, compile_seconds, total_seconds, modules=0, kind="build"):
    """This build in the record: what each module it compiled took (a module a cache already held keeps the time it took
    before), the compile's and the whole build's seconds. Returns the last build's total, to show beside this one."""
    data = load_times(work)
    previous = data["builds"][-1]["total_seconds"] if data["builds"] else None
    data["seconds"].update({str(k): round(float(v), 1) for k, v in files.items() if v > 0})
    data["builds"].append({"when": time.strftime("%Y-%m-%d %H:%M:%S"), "kind": kind, "modules": int(modules),
                           "compiled": len(files), "compile_seconds": round(compile_seconds, 1),
                           "total_seconds": round(total_seconds, 1)})
    data["builds"] = data["builds"][-KEEP_BUILDS:]
    save_times(work, data)
    return previous


def clock(seconds):
    """A length of time the way the build's lines say it: '1:02:03'"""
    s = int(round(seconds))
    return "%d:%02d:%02d" % (s // 3600, s // 60 % 60, s % 60)


class Silent(Exception):
    """a step printed nothing for longer than run()'s silence"""


def output_lines(p, silence):
    """A step's lines as they come; with silence (seconds), read on a thread so that a step which goes quiet that long (a hung
    driver, a crash dialog left open) raises Silent instead of waiting for ever"""
    if silence is None:
        yield from p.stdout
        return
    lines = queue.Queue()

    def read():
        try:
            for line in p.stdout:
                lines.put(line)
        except (OSError, ValueError):
            pass
        finally:
            with contextlib.suppress(OSError, ValueError):
                p.stdout.close()   # (here, not by run(): a stopped step's pipe may still be read by this thread)
            lines.put(None)

    threading.Thread(target=read, daemon=True).start()
    while True:
        try:
            line = lines.get(timeout=silence)
        except queue.Empty:
            raise Silent() from None
        if line is None:
            return
        yield line


def run(cmd, env=None, on_line=None, check=True, output=None, show=None, cwd=ROOT, base=None, silence=None,
        plain_stop=None):
    """A step, its output printed as it comes. show: what of each line is printed (its None: nothing; on_line and a failure's
    reason still get the line itself). base: the environment it starts from (os.environ). silence: seconds without a line after
    which the step is stopped; it returns None then (with check, the build fails). plain_stop: a file the step writes its
    reason to stop in, said as it is when it stops (the lift's exefs mods conflict)"""
    e = dict(os.environ if base is None else base, PYTHONIOENCODING="utf-8")
    e.update(env or {})
    p = subprocess.Popen(cmd, cwd=cwd, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                         errors="replace", bufsize=1)
    no_throttle(getattr(p, "_handle", None))
    lines = []
    try:
        for line in output_lines(p, silence):
            line = line.rstrip()
            shown = show(line) if show else line
            if shown is not None:
                out_line(shown, file=output)
            lines.append(line)
            if on_line:
                on_line(line)
    except Silent:
        p.kill()
        p.wait()
        if check:
            fail("%s printed nothing for %s and was stopped" % (os.path.basename(cmd[0]), span(silence)))
        return None
    p.stdout.close()
    code = p.wait()
    if code and check and plain_stop and os.path.isfile(plain_stop):
        with open(plain_stop, encoding="utf-8") as f:
            fail(f.read().strip())
    if code and check:
        step = next((os.path.basename(c) for c in cmd[1:] if c.endswith(".py")), os.path.basename(cmd[-1]))   # (issue 154: not "-u")
        status = "signal %d" % -code if os.name == "posix" and code < 0 else "exit status %d" % code
        fail("%s stopped (%s): %s" % (step, status, killed_reason() if os.name == "posix" and -code in (9, 15) else failure_reason(lines)))
    return code


class Background:
    """(relink) A step that runs beside the lift and the compile, in a thread: unpacking the game files (26 GB, which neither the
    lift nor the compile reads) and the steps that read them (the shader list, the dump repair, the Travel places, the wheel, the
    button prompts). A first build waited for all of them in turn: minutes before the lift began, and ~20 s after the compile.
    Its lines go to the build's output whole, its failure is said when the build waits for it (wait): never an @@ line from
    here, so the builder's stages and bar stay the main steps'. Its processes end with the build (a build that stops)"""
    procs = []

    def __init__(self, name, work):
        self.name, self.error, self.state = name, None, ""
        self.thread = threading.Thread(target=self._run, args=(work,), name=name, daemon=True)
        self.thread.start()

    def _run(self, work):
        try:
            work(self)
        except SystemExit as e:
            self.error = e.code if isinstance(e.code, str) else "%s stopped" % self.name
        except Exception as e:   # (said when the build waits for it, with what it was doing)
            self.error = "%s: %s: %s" % (self.name, type(e).__name__, e)

    def run(self, cmd, on_line=None):
        """A step's process; True when it ended well, else self.error says why (fail() is not called from here)"""
        e = dict(os.environ, PYTHONIOENCODING="utf-8")
        p = subprocess.Popen(cmd, cwd=ROOT, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                             errors="replace", bufsize=1)
        Background.procs.append(p)
        no_throttle(getattr(p, "_handle", None))
        lines = []
        for line in p.stdout:
            line = line.rstrip()
            out_line("%s: %s" % (self.name, line.strip()))
            lines.append(line)
            if on_line:
                on_line(line)
        p.stdout.close()
        code = p.wait()
        if code:
            step = next((os.path.basename(c) for c in cmd[1:] if c.endswith(".py")), os.path.basename(cmd[-1]))
            self.error = "%s stopped (exit status %d): %s" % (step, code, failure_reason(lines))
        return code == 0

    def wait(self, waiting=None):
        """Its end; its failure, or None. waiting(): said every 15 s while it runs"""
        while self.thread.is_alive():
            self.thread.join(15)
            if self.thread.is_alive() and waiting:
                waiting(self)
        return self.error

    @staticmethod
    def stop_all():
        for p in Background.procs:
            if p.poll() is None:
                try:
                    p.kill()
                except OSError:
                    pass


import atexit
atexit.register(Background.stop_all)   # (a build that stops (fail) leaves no unpacking behind it, writing into the folder)


def build_id(main):
    """the module id of an NSO, plain or compressed: the header is the same"""
    with open(main, "rb") as f:
        head = f.read(0x60)
    if head[:4] != b"NSO0":
        fail("%s is not a game executable" % main)
    return head[0x40:0x60].hex()


def check_modules(exefs):
    """Every module of the exefs is one the tools can read: said here, not as a Python error from the translator"""
    for name in os.listdir(exefs):
        if name != "main.npdm" and not name.endswith(".part"):
            with open(os.path.join(exefs, name), "rb") as f:
                head = f.read(16)
            if head[:4] != b"NSO0":
                fail("The file %s in this dump is not a game module (it starts %s). Try another dump of the game, or send this message to the "
                     "ReLink developers." % (name, head.hex()))


def check_supported_build(exefs):
    bid = build_id(os.path.join(exefs, "main"))
    if not bid.startswith(BUILD_ID):
        fail("This is build %s. ReLink supports build %s." % (bid[:8], BUILD_ID))


ROMFS_TABLE = "ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs"   # (the supported version's, in System/Resource)


def romfs_problem(romfs, nup=None, resource=None):
    """(issue 26) Why a romfs folder chosen by hand is not the supported game's RomFS, or None. A romfs taken from another PC
    port's folder (a few packed .bin files, no subfolders) was accepted, built for 40 minutes, and the game died in its first
    second: its own allocator returned null. The game's RomFS has System/Resource/<the table above> and hundreds of folders.
    (issue 88) nup: the romfs was read from this .nup file, whose code is the supported build's: a dump with the update's code
    and the first version's files was built in full, and the game then said at each start that its files are another version's.
    resource: the names in the RomFS's System/Resource as the .nup's table lists them (nup.resource_names), when the files
    are not unpacked yet"""
    if resource is not None:
        if ROMFS_TABLE in resource:
            return None
        others = sorted(f for f in resource if f.startswith("ResourceSizeTable"))
    else:
        res = os.path.join(romfs, "System", "Resource")
        if os.path.isfile(os.path.join(res, ROMFS_TABLE)):
            return None
        others = sorted(f for f in os.listdir(res) if f.startswith("ResourceSizeTable")) if os.path.isdir(res) else []
    if nup:
        return ("The game files in %s are %s (ReLink needs the version whose files have System\\Resource\\%s), while its code is "
                "the supported version's. The game's code and files must be from the same version: dump the game again with its "
                "update applied to the whole game, files included, and choose that dump."
                % (nup, "from another version of the game (%s)" % others[0] if others else "not the game's own RomFS", ROMFS_TABLE))
    if others:
        return ("The romfs folder %s is from another version of the game (%s). ReLink needs the version whose romfs has "
                "System\\Resource\\%s: dump the game with its update applied, and use that romfs with the exefs from the same "
                "dump." % (romfs, others[0], ROMFS_TABLE))
    try:
        top = os.listdir(romfs)
    except OSError:
        top = []
    folders = sum(os.path.isdir(os.path.join(romfs, t)) for t in top)
    return ("The romfs folder %s is not the game's own RomFS: it has no System\\Resource\\%s (at its top: %d files, %d folders; "
            "the game's has hundreds of folders). Folders taken from another PC port or tool hold the game in their own format "
            "and do not work here. Use your own dump of the game: the .nup file, or the romfs and exefs folders dumped from it."
            % (romfs, ROMFS_TABLE, len(top) - folders, folders))


def file_progress(verb, clock=time.monotonic):
    """A progress(done, total) for a long pass over many files: "@@progress" for the builder's bar of the step it is in, at most
    4 times a second and at the end, and a plain line at each tenth ("checked 40,000 of 102,185 files (40%, 51 s)"), so a log or a
    terminal shows it moving too"""
    start = clock()
    last = [None, 0]   # (when the last @@progress went out; the last tenth said)
    def progress(done, total):
        now = clock()
        if last[0] is None or now - last[0] >= 0.25 or done >= total:
            last[0] = now
            say("progress", "%.3f" % (done / total if total else 1.0))
        tenth = done * 10 // total if total else 10
        if tenth > last[1]:
            last[1] = tenth
            print("%s %s of %s files (%d%%, %d s)" % (verb, format(done, ","), format(total, ","), tenth * 10, now - start),
                  flush=True)
    return progress


HEADS = ".relink_romfs_heads"   # (the extraction's damaged .zs list, under the stamp of the unpack that made it)


def keep_heads(out, game, stamp):
    """nup.py's list of the romfs .zs files that do not start as zstd (its HEADS_NAME, beside the extracted romfs), kept in the
    game folder under this unpack's stamp for stand_in_damaged_files: the ~100,000 files are then not opened again"""
    import nup
    made = os.path.join(game, nup.HEADS_NAME)
    with contextlib.suppress(FileNotFoundError):
        os.remove(os.path.join(out, HEADS))
    if nup.read_heads(made) is None:
        return
    with open(made, encoding="utf-8") as f:
        listed = f.read().partition("\n")[2]
    with open(os.path.join(out, HEADS), "w", encoding="utf-8", newline="\n") as f:
        f.write(stamp.strip() + "\n" + listed)


def stand_in_damaged_files(out, romfs, progress=True):
    """An incomplete dump's damaged textures replaced by whole ones of the same kind, and said: without them the game
    leaves out the walls and floors that use them (the Water Temple). Only in a romfs this builder unpacked (its
    .relink_romfs stamp), and once per unpack: .relink_romfs_checked holds the stamp it was checked under"""
    good = os.path.join(out, ".relink_romfs")
    checked = os.path.join(out, ".relink_romfs_checked")
    if not os.path.isfile(good) or not os.path.isdir(romfs):
        return
    check_cache_paths(out, (good, checked, romfs))
    with open(good) as f:
        stamp = f.read()
    if os.path.isfile(checked):
        with open(checked) as f:
            if f.read() == stamp:
                return
    import nup
    heads = os.path.join(out, HEADS)
    known = None
    try:
        with open(heads, encoding="utf-8") as f:
            first, _, rest = f.read().partition("\n")
        if first == stamp.strip():   # (made by this unpack's extraction: nup.py HEADS_NAME)
            known = nup.read_heads_text(rest)
    except OSError:
        pass
    if known is None:
        out_line("checking your game files for damaged textures (once after an unpack): every .zs file is opened, which can take "
                 "minutes")
        done = nup.stand_in_damaged(romfs, file_progress("checked") if progress else None)
    else:   # (found while the .nup was extracted: no file opened again)
        done = nup.stand_in_damaged(romfs, damaged=[os.path.normpath(os.path.join(romfs, rel)) for rel in known])
    with open(checked, "w") as f:
        f.write(stamp)
    with contextlib.suppress(FileNotFoundError):
        os.remove(heads)
    if not done:
        return
    out_line("Your game dump is incomplete: %d game file%s in it %s damaged (a complete dump is about 23.8 GB, an incomplete "
             "one 23.3 GB). Each is replaced by a similar file so that the places using it are still drawn, with a different "
             "texture there. Dump the game again for the original look:" % (len(done), "" if len(done) == 1 else "s",
                                                                             "is" if len(done) == 1 else "are"))
    for path, other in done:
        out_line("  %s: %s" % (os.path.relpath(path, romfs),
                               "in its place " + os.path.basename(other) if other else "nothing similar found, left as it is"))


def inside_link_allowed():
    """RELINK_BENCH_LINKS=1: a developer's test folder whose romfs is a junction to a shared copy (never a player's)"""
    return os.environ.get("RELINK_BENCH_LINKS") == "1"


def check_cache_paths(out, paths):
    """Resolve generated paths and reject symbolic links/reparse points before replacement."""
    root = os.path.realpath(out)
    for path in paths:
        try:
            inside = os.path.commonpath((root, os.path.realpath(path))) == root
        except ValueError:
            inside = False
        attrs = os.lstat(path) if os.path.lexists(path) else None
        linked = os.path.islink(path) or bool(
            getattr(attrs, "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400))
        if linked and inside_link_allowed():
            continue
        if not inside or linked:
            fail("The generated cache path %s is not a normal path inside the build folder (symbolic links and reparse points are not supported). "
                 "Choose a different output folder." % path)


def check_cpu():
    """(linux) The AppImage's Vulkan back end (RELINK_VK_PREBUILT) is built for x86-64-v3 elsewhere
    (scripts/linux/appimage.sh), while the game follows this PC (nx2/host_cpu.py): on a CPU without AVX2 it would stop at
    its start. Said now, before the game is read, not 40 minutes in (issue 363)"""
    if not os.environ.get("RELINK_VK_PREBUILT") or os.environ.get("RX_MARCH"):
        return
    sys.path.insert(0, HERE)
    from host_cpu import host_march
    m = host_march()
    if m != "x86-64-v3":
        fail("Your processor has no AVX2 (it runs %s), and the AppImage's renderer needs it. Build ReLink from source "
             "instead (see the readme): a source build follows your processor." % m)


def check(a, work):
    check_windows_sdk()   # (first: said in plain words when the game is chosen, not after it has been read)
    check_cpu()
    if a.nup:
        probe = os.path.join(work, "probe")
        shutil.rmtree(probe, ignore_errors=True)
        run(PY + ["nx2/nup.py", a.nup, "--extract", probe, "--only", "exefs"])
        check_modules(os.path.join(probe, "exefs"))
        bid = build_id(os.path.join(probe, "exefs", "main"))
        shutil.rmtree(probe, ignore_errors=True)
    else:
        bid = build_id(os.path.join(a.exefs, "main"))
        why = romfs_problem(a.romfs) if a.romfs else None
        if why:
            say("check", "bad", why)
            return
    if bid.startswith(BUILD_ID):
        say("check", "ok", "This is the version ReLink supports (build %s)." % bid[:8])
    else:
        say("check", "bad", "This is build %s. ReLink supports build %s." % (bid[:8], BUILD_ID))


def visual_studio_environment():
    """What Visual Studio's own vcvars64.bat sets, for a compiler that does not find it by itself; None without one"""
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"), "Microsoft Visual Studio", "Installer", "vswhere.exe")
    if not os.path.exists(vswhere):
        return None
    r = subprocess.run([vswhere, "-latest", "-prerelease", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                        "-property", "installationPath"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    lines = r.stdout.strip().splitlines()
    if not lines:
        return None
    bat = os.path.join(lines[-1], "VC", "Auxiliary", "Build", "vcvars64.bat")
    if not os.path.exists(bat):
        return None
    r = subprocess.run('"%s" >nul && set' % bat, shell=True, capture_output=True, text=True, encoding="mbcs", errors="replace")
    keep = ("INCLUDE", "LIB", "LIBPATH", "PATH", "VCINSTALLDIR", "VCTOOLSINSTALLDIR", "VCTOOLSVERSION", "WINDOWSSDKDIR", "WINDOWSSDKVERSION",
            "UCRTVERSION", "UNIVERSALCRTSDKDIR")
    found = {}
    for line in r.stdout.splitlines():
        name, eq, value = line.partition("=")
        if eq and name.upper() in keep:
            found[name] = value
    return found if any(k.upper() == "INCLUDE" for k in found) else None


def windows_kits_environment(base):
    """INCLUDE and LIB with the Windows SDK's C library (ucrt) and headers added from where its installer puts them: Visual Studio's
    vcvars leaves them out when the SDK came apart from it (issue 89: 'stdio.h' file not found with MSVC installed). None without one"""
    kits = os.path.join(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"), "Windows Kits", "10")
    inc = os.path.join(kits, "Include")
    try:
        versions = sorted((v for v in os.listdir(inc) if os.path.exists(os.path.join(inc, v, "ucrt", "stdio.h"))),
                          key=lambda v: [int(x) if x.isdigit() else 0 for x in v.split(".")])
    except OSError:
        return None
    if not versions:
        return None
    v = versions[-1]
    env = dict(base or {})
    get = lambda k: next((env[n] for n in env if n.upper() == k), os.environ.get(k, ""))
    env["INCLUDE"] = ";".join(x for x in [get("INCLUDE")] + [os.path.join(inc, v, d) for d in ("ucrt", "um", "shared", "winrt")] if x)
    env["LIB"] = ";".join(x for x in [get("LIB")] + [os.path.join(kits, "Lib", v, d, "x64") for d in ("ucrt", "um")] if x)
    print("the Windows SDK %s from %s" % (v, kits), flush=True)
    return env


def compile_test(toolchain):
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.c")
        with open(src, "w") as f:
            # (_UCRT: the C library of Visual Studio 2015 and later. An older one's stdio.h compiled, and the link failed 40 minutes later
            # on __iob_func: issue 80)
            f.write(chr(10).join(("#include <stdio.h>", "#ifndef _UCRT", "#error \"stdio.h is from an old C library (before Visual Studio 2015)\"",
                                  "#endif", "#include <windows.h>", "int main(void) { return 0; }", "")))
        return subprocess.run([toolchain.need(toolchain.find("clang"))] + toolchain.native_target() + ["-c", src, "-o", os.path.join(d, "t.o")],
                              capture_output=True, text=True, encoding="utf-8", errors="replace")


def link_test(toolchain):
    """A program links, not only compiles (issue 439: a default library a recent Windows SDK no longer ships stopped the
    build at 99%, after the game had been read and translated)"""
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.c")
        with open(src, "w") as f:
            f.write(chr(10).join(("#include <stdio.h>", "int main(void) { return 0; }", "")))
        return subprocess.run([toolchain.need(toolchain.find("clang"))] + toolchain.native_target() + toolchain.native_link() +
                              [src, "-o", os.path.join(d, "t.exe")], capture_output=True, text=True, encoding="utf-8", errors="replace")


def check_cpp_library(toolchain):
    """Check the renderer's C++20 library features before the long build (issues 39 and 100)."""
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.cpp")
        with open(src, "w") as f:
            # Projected find: frontend/maxwell/structured_control_flow.cpp; predicate find and
            # comparator sort: ir_opt/texture_pass.cpp (under gpu/vk/eden/shader_recompiler).
            f.write(chr(10).join(("#include <algorithm>", "#include <format>", "#include <string>", "#include <vector>",
                                  "std::string t(int v) { return std::vformat(\"{}\", std::make_format_args(v)); }",
                                  "namespace { struct Entry { int value; }; }",
                                  "bool ranges_test() {",
                                  "    std::vector<Entry> entries{{2}, {1}};",
                                  "    const auto found = std::ranges::find(entries, 1, &Entry::value);",
                                  "    const auto matching = std::ranges::find_if(entries, [](const Entry& e) { return e.value == 2; });",
                                  "    std::ranges::sort(entries, [](const Entry& a, const Entry& b) { return a.value < b.value; });",
                                  "    return found != entries.end() && matching != entries.end();",
                                  "}", "")))
        r = subprocess.run([toolchain.need(toolchain.find("clang++"))] + toolchain.native_target() + ["-std=c++20", "-c", src, "-o", os.path.join(d, "t.o")],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode:
        print(r.stdout + r.stderr, flush=True)
        fail("Your Visual Studio is too old for this game's renderer. Open the Visual Studio Installer, press Update on "
             "Visual Studio 2022 (or install it), then build again.")


def check_linux_compiler():
    """(linux) A C compiler that builds and links a program here (the AppImage's own clang and sysroot, else the system's):
    found now, not 40 minutes in"""
    sys.path.insert(0, os.path.join(ROOT, "third_party", "a64-kit", "tools"))
    import toolchain
    cc = toolchain.find("clang")
    if not os.path.isfile(cc):
        fail("No C compiler was found. Install clang (and lld), or use the ReLink AppImage, which brings its own.")
    sysroot = os.environ.get("RELINK_SYSROOT")
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.c")
        with open(src, "w") as f:
            f.write(chr(10).join(("#include <stdio.h>", "#include <pthread.h>", "int main(void) { return 0; }", "")))
        r = subprocess.run([cc] + (["--sysroot=" + sysroot] if sysroot else []) + ["-fuse-ld=lld", src, "-o", os.path.join(d, "t")],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode:
        print(r.stdout + r.stderr, flush=True)
        errors = [l for l in r.stderr.splitlines() if "error" in l]
        fail("The compiler could not build a test program: %s (install clang, lld and your system's C library headers: "
             "libc6-dev on Debian and Ubuntu, glibc-devel on Fedora)" % (errors[0] if errors else "no message"))


def requested_jobs(value):
    """The builder's explicit worker override, or None to keep its automatic selection."""
    if value is None or value == "":
        return None
    error = "RELINK_JOBS must be a whole number: use 1 or more, or 0 for automatic."
    try:
        jobs = int(value)
    except ValueError:
        raise ValueError(error) from None
    if jobs < 0:
        raise ValueError(error)
    return jobs or None


def default_jobs():
    """(issue 418) One compiler per CPU thread: nx2/build.py starts each one only when the memory free holds it (MemoryGate), so the
    count no longer has to fit the biggest files in the memory free at the start. RELINK_JOBS or --jobs choose"""
    cpus = os.cpu_count() or 2
    print("build: up to %d compilers at once (one per CPU thread), as the memory allows; RELINK_JOBS=<n> to change" % cpus, flush=True)
    return cpus


def chosen_jobs(given):
    """--jobs when it is given (1 or more), else RELINK_JOBS, else what default_jobs chooses: worked out only when it is
    needed, so the "compilers at once" line is the number the build uses"""
    if given:
        return given
    try:
        return requested_jobs(os.environ.get("RELINK_JOBS")) or default_jobs()
    except ValueError as e:
        fail(str(e))


def bundled_mingw():
    """(as TotK Recomp's installer) llvm-mingw in the tools folder: its clang, headers and libraries build the game, and nothing of
    Visual Studio or the Windows SDK is needed. RELINK_MINGW set already wins; RELINK_MSVC=1: the Visual Studio route"""
    if LINUX or os.environ.get("RELINK_MSVC") == "1":
        return os.environ.get("RELINK_MINGW", "")
    if not os.environ.get("RELINK_MINGW"):
        here = os.path.join(ROOT, "llvm-mingw")
        if os.path.isfile(os.path.join(here, "bin", "clang" + (".exe" if os.name == "nt" else ""))):
            os.environ["RELINK_MINGW"] = here
        elif os.path.isdir(here):
            # (the folder is there and its compiler is not: an antivirus took it (false positives on unsigned tools), or the
            # zip was not unpacked whole. It went on to the Visual Studio route and said "The Windows SDK was not found")
            missing = [n for n in ("clang.exe", "clang++.exe", "ld.lld.exe")
                       if not os.path.isfile(os.path.join(here, "bin", n))]
            fail("Files of ReLink's own compiler are missing (%s in %s). Your antivirus most likely removed them "
                 "(a false alarm on unsigned programs): restore them from its quarantine or allow the ReLink folder, "
                 "then run ReLink-Setup.exe again and install. Visual Studio is not needed."
                 % (", ".join(missing) or "bin", os.path.join(here, "bin")))
    return os.environ.get("RELINK_MINGW", "")


def check_mingw():
    """The bundled compiler builds and links a Windows program: found now, not 40 minutes in"""
    sys.path.insert(0, os.path.join(ROOT, "third_party", "a64-kit", "tools"))
    import toolchain
    cc = toolchain.find("clang")   # (RELINK_MINGW's, else the one toolchain.py finds: the same as the build uses)
    if not os.path.isfile(cc):   # (RELINK_MINGW set to a folder without the compiler: said here, not as a silent SystemExit)
        fail("ReLink's own compiler was not found at %s. Set RELINK_MINGW to an llvm-mingw folder, or run "
             "ReLink-Setup.exe again from a folder your antivirus allows." % cc)
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.c")
        with open(src, "w") as f:
            f.write(chr(10).join(("#include <stdio.h>", "#include <windows.h>", "int main(void) { return 0; }", "")))
        r = subprocess.run([cc] + toolchain.native_target() + toolchain.native_link() +
                           [src, "-o", os.path.join(d, "t.exe")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode:
        print(r.stdout + r.stderr, flush=True)
        errors = [l for l in r.stderr.splitlines() if "error" in l]
        fail("The builder's own compiler (tools/llvm-mingw) could not build a test program: %s. Unpack the zip again into a folder "
             "your antivirus allows." % (errors[0] if errors else "no message"))
    print("the compiler: %s (no Visual Studio needed)" % os.environ["RELINK_MINGW"], flush=True)


def check_windows_sdk():
    """The compiler is bundled; Microsoft's C library and Windows SDK may not be, by their licences. Found now, not 40 minutes in."""
    if LINUX:
        return check_linux_compiler()
    if bundled_mingw():
        return check_mingw()
    if CROSS:
        fail("Building for Windows on Linux needs llvm-mingw: unpack its Linux release (github.com/mstorsjo/llvm-mingw) and set "
             "RELINK_MINGW to its folder.")
    sys.path.insert(0, os.path.join(ROOT, "third_party", "a64-kit", "tools"))
    import toolchain
    cc = toolchain.find("clang")
    if not os.path.isfile(cc):   # (toolchain.need() would raise SystemExit, which the builder cannot show: said in its protocol)
        fail("No C compiler was found. Install clang (and lld) and put it on PATH, set EMSDK to an emsdk checkout, or set "
             "RELINK_MINGW to an llvm-mingw folder. (%s)" % cc)
    # (an INCLUDE set for the whole machine, by an old Visual Studio or another tool, is all clang reads: without the Windows SDK's C
    # library in it, it is dropped and the compiler looks for Visual Studio itself. Issues 80 and 89)
    for k in [n for n in os.environ if n.upper() == "INCLUDE"]:
        if "ucrt" not in os.environ[k].lower():
            print("INCLUDE is set on this PC without the Windows SDK's C library: not used (%s)" % os.environ[k][:200], flush=True)
            for n in [n for n in os.environ if n.upper() in ("INCLUDE", "LIB", "LIBPATH")]:
                del os.environ[n]
            break
    r = compile_test(toolchain)
    found = None
    if r.returncode:   # (clang looks for Visual Studio its own way, and does not always find it: then ask Visual Studio)
        found = visual_studio_environment()
        if found:
            print("the compiler did not find Visual Studio by itself: using vcvars64", flush=True)
            os.environ.update(found)
            r = compile_test(toolchain)
    if r.returncode and found and ("stdio.h" in r.stderr or "windows.h" in r.stderr.lower()):
        # (only on top of vcvars' INCLUDE: clang takes INCLUDE as all of its system headers once it is set)
        kits = windows_kits_environment(found)
        if kits:
            for k in [n for n in os.environ if n.upper() in ("INCLUDE", "LIB")]:
                del os.environ[k]
            os.environ.update(kits)
            r = compile_test(toolchain)
    if not r.returncode:
        check_cpp_library(toolchain)
        link = link_test(toolchain)
        if not link.returncode:
            return
        print(link.stdout + link.stderr, flush=True)
        errors = [l for l in link.stderr.splitlines() if "error" in l]
        why = errors[0].split("error:", 1)[-1].strip() if errors else (link.stderr.strip().splitlines() or ["no message"])[-1]
        fail("The compiler could not link a test program: %s. In the Visual Studio Installer choose Modify on Visual Studio 2022, "
             "tick \"Desktop development with C++\" with a Windows 11 SDK, then build again." % why)
    print(r.stdout + r.stderr, flush=True)   # (all of it, for Show details)
    errors = [l for l in r.stderr.splitlines() if "error:" in l]
    why = errors[0].split("error:", 1)[1].strip() if errors else (r.stderr.strip().splitlines() or ["no message"])[-1]
    if "old c library" in why.lower():
        fail("The compiler found an old Visual Studio's C library (from before 2015) instead of the Windows SDK's. In the Visual Studio "
             "Installer choose Modify on Visual Studio 2022, tick \"Desktop development with C++\" with a Windows 11 SDK, then build again. (%s)" % why)
    if "windows.h" in why.lower() or "stdio.h" in why.lower():
        fail("The Windows SDK was not found. In the Visual Studio Installer choose Modify, and under \"Desktop development with C++\" tick a "
             "Windows 11 SDK, then build again. (%s)" % why)
    if "file not found" in why:
        fail("Visual Studio's C++ tools were not found. In the Visual Studio Installer choose Modify, tick \"Desktop development with C++\" "
             "and its MSVC x64/x86 build tools, then build again. (%s)" % why)
    fail("The compiler could not run a test build: %s" % why)


def stop_stray_compilers(work, default_work):
    """(issues 501, 530) A build left running by an earlier one on this work folder (the builder closed, crashed, or replaced by an
    update mid-build) keeps its files open: the next build stopped at once with 'OSError: [Errno 22]' writing sa/gen/a64_fpx.h, or
    WinError 1224 on the play profile. Only that build goes: an earlier make_game on this work folder, the build and lift steps
    whose make_game is gone, and compilers whose command line names this work folder. Never this build or what started it."""
    if LINUX:
        return
    ps = ("Get-CimInstance Win32_Process | Where-Object { $_.Name -like 'clang*' -or $_.Name -like 'ld.lld*' -or $_.Name -like 'python*' } "
          "| Select-Object ProcessId,ParentProcessId,Name,CommandLine | ConvertTo-Json -Compress")
    try:
        import json
        r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ps], capture_output=True, text=True, timeout=90)
        procs = json.loads(r.stdout or "[]")
        if isinstance(procs, dict):
            procs = [procs]
        alive = {q["ProcessId"]: q for q in procs}
        mine, pid = set(), os.getpid()        # (this process and the chain that started it)
        while pid in alive and pid not in mine:
            mine.add(pid)
            pid = alive[pid]["ParentProcessId"]
        mine.add(pid)
        w = os.path.normcase(os.path.abspath(work))
        names = lambda c: os.path.normcase((c or "").replace("/", "\\"))
        doomed = {}
        for q in procs:
            c, n = names(q.get("CommandLine")), q["Name"].lower()
            if q["ProcessId"] in mine:
                continue
            if "make_game.py" in c and (w in c or ("--work" not in c and w == os.path.normcase(default_work))):
                doomed[q["ProcessId"]] = n
            elif ("build.py" in c or "lift.py" in c) and "--standalone" in c and q["ParentProcessId"] not in alive:
                doomed[q["ProcessId"]] = n           # (its make_game is gone)
            elif "nup.py" in c and "--extract" in c and "--only" in c and q["ParentProcessId"] not in alive:
                doomed[q["ProcessId"]] = n           # (a package unpacked beside a build that is gone: Background)
            elif not n.startswith("python") and w in c:
                doomed[q["ProcessId"]] = n
        for k in doomed:
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(k)], capture_output=True, timeout=60)
        if doomed:
            print("stopped %d process(es) an earlier build left running on this work folder: %s"
                  % (len(doomed), " ".join(sorted(set(doomed.values())))), flush=True)
            time.sleep(2)
    except Exception as e:   # (not finding them is no reason to stop)
        print("could not look for an earlier build's processes: %s" % e, flush=True)


def makefile_words(text):
    """Decode clang -M words, preserving ordinary Windows backslashes."""
    text = re.sub(r"\\\r?\n", " ", text)
    words = re.findall(r"(?:\\[ \t]|\S)+", text)
    # clang doubles backslashes before an escaped space, but adds only one before #.
    def unescape(m):
        slashes, char = m.groups()
        return "\\" * ((len(slashes) - 1) // 2 if char != "#" else len(slashes) - 1) + char
    return [re.sub(r"(\\+)([ \t#])", unescape, word).replace("$$", "$") for word in words]


def _drop_stale_linux(work):
    """The AppImage's sysroot is a new /tmp/.mount_... path every start. The stamp is the compiler's version and stdio.h's
    bytes, not that path, so an update reuses the compiled game when the headers did not change (the Windows stamp leaves
    the builder's install folder out for the same reason, issue 565)."""
    import hashlib
    sysroot = os.environ.get("RELINK_SYSROOT", "")
    stdio = os.path.join(sysroot, "usr", "include", "stdio.h") if sysroot else "/usr/include/stdio.h"
    try:
        body = open(stdio, "rb").read()
    except OSError:
        return
    sys.path.insert(0, os.path.join(ROOT, "third_party", "a64-kit", "tools"))
    import toolchain
    try:
        cc = toolchain.need(toolchain.find("clang"))
        ver = subprocess.run([cc, "--version"], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
    except Exception:
        return
    first = ver.stdout.splitlines()[:1]
    if ver.returncode or not first:
        return
    stamp = hashlib.sha1(body + first[0].encode(), usedforsecurity=False).hexdigest()
    note = os.path.join(work, "system_headers.txt")
    try:
        with open(note) as f:
            if f.read().strip() == stamp:
                return
    except OSError:
        pass
    for sub in (os.path.join(work, "objcache"), os.path.join(work, "sa", "build", "obj")):
        if os.path.isdir(sub):
            print("the system headers changed since the last build: its compiled objects are not reused (%s)" % sub, flush=True)
            shutil.rmtree(sub, ignore_errors=True)
    with open(note, "w") as f:
        f.write(stamp + chr(10))


def prune_object_cache(work):
    """The object cache down to the objects this build used: each object in sa/build/obj names its key in <obj>.sha1
    (nx2/build.py compile_one); cached objects no stamp names (earlier releases', other settings') go. Returns the bytes kept.
    Nothing is pruned when no stamp is found (a build that did not reach the compile keeps the cache as it was)"""
    cache, obj_dir = os.path.join(work, "objcache"), os.path.join(work, "sa", "build", "obj")
    used = set()
    if os.path.isdir(obj_dir):
        for f in os.listdir(obj_dir):
            if f.endswith(".sha1"):
                try:
                    with open(os.path.join(obj_dir, f)) as h:
                        used.add(h.read().strip())
                except OSError:
                    pass
    kept = 0
    if not os.path.isdir(cache):
        return kept
    for f in os.listdir(cache):
        p = os.path.join(cache, f)
        if used and f.endswith(".o") and f[:-2] not in used:
            try:
                os.remove(p)
            except OSError:
                pass
            continue
        try:
            kept += os.path.getsize(p)
        except OSError:
            pass
    return kept


def clear_folder(path):
    """A folder this build makes again from nothing (the game's code, exefs): gone before it is made. rmtree with
    ignore_errors left it behind whenever a file in it was held (an antivirus scan, an explorer window, a game still closing), and the
    copy into it stopped with FileExistsError at every update. Tried a few times, then moved aside (deleted at the next build), and
    only then a clear stop"""
    for attempt in range(5):
        shutil.rmtree(path, ignore_errors=True)
        if not os.path.exists(path):
            return
        time.sleep(1)
    parent, name = os.path.split(path.rstrip("\\/"))
    for stale in os.listdir(parent or "."):   # (what an earlier build moved aside: gone now, if it can be)
        if stale.startswith(name + ".old-"):
            shutil.rmtree(os.path.join(parent, stale), ignore_errors=True)
    aside = "%s.old-%d" % (path.rstrip("\\/"), os.getpid())
    try:
        os.rename(path, aside)
        print("could not delete %s (a file in it is in use): moved aside to %s" % (path, aside), flush=True)
        return
    except OSError as e:
        fail("Could not clear %s (%s). A file in it is in use: close any window showing that folder, wait for your antivirus "
             "to finish, then try again." % (path, e))


def drop_stale_objects(work):
    """(issue 231) Objects compiled against other system headers are not reused. A first build that compiled with an old Visual Studio's
    stdio.h (before 2015) left its objects in the cache; once the PC was fixed every later build reused them and the link failed on
    __iob_func. The headers the compiler finds are noted, and when they change the compiled objects go"""
    if LINUX:
        _drop_stale_linux(work)
        return
    sys.path.insert(0, os.path.join(ROOT, "third_party", "a64-kit", "tools"))
    import hashlib
    import toolchain
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.c")
        with open(src, "w") as f:
            f.write(chr(10).join(("#include <stdio.h>", "#include <stdlib.h>", "#include <windows.h>", "")))
        r = subprocess.run([toolchain.need(toolchain.find("clang"))] + toolchain.native_target() + ["-M", src], capture_output=True, text=True,
                           encoding="utf-8", errors="replace")
    if r.returncode:
        return
    found = sorted({h.lower() for h in makefile_words(r.stdout) if h.endswith(".h")})

    # (issue 565) The paths are taken relative to the builder's own folder, with the compiler's version: under
    # versions\<tag>\ every release looked like new headers, and an update compiled everything again (2+ hours). clang
    # writes them with / where the folder has \: compared with / on both sides, each path's own spelling kept for the old stamp
    mine = os.path.normcase(os.path.abspath(ROOT)).lower().replace(os.sep, "/")
    ours = lambda h: h.replace(os.sep, "/").startswith(mine + "/")

    def stamp_for(root):   # (the old stamp: the headers' full paths, with the builder's own folder as it was in that version)
        root = root.replace(os.sep, "/")
        moved = [((root if "/" in h[:len(mine)] else root.replace("/", os.sep)) + h[len(mine):]) if ours(h) else h for h in found]
        return hashlib.sha1(chr(10).join(sorted(moved)).encode(), usedforsecurity=False).hexdigest()

    rel = sorted(("<tools>" + h[len(mine):].replace(os.sep, "/")) if ours(h) else h for h in found)
    ver = subprocess.run([toolchain.need(toolchain.find("clang")), "--version"], capture_output=True, text=True, encoding="utf-8",
                         errors="replace").stdout.splitlines()[:1]
    stamp = hashlib.sha1(chr(10).join(ver + rel).encode(), usedforsecurity=False).hexdigest()
    note = os.path.join(work, "system_headers.txt")
    try:
        with open(note) as f:
            had = f.read().strip()
    except OSError:
        had = ""
    if had == stamp:
        return
    # (a stamp an installed version of the builder wrote the old way: the same headers, in its own folder; kept, and written anew)
    versions = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(ROOT))))
    olds = {stamp_for(mine)}
    if os.path.basename(versions).lower() == "versions" and os.path.isdir(versions):
        for v in os.listdir(versions):
            olds.add(stamp_for(os.path.normcase(os.path.join(versions, v, "ReLink", "tools")).lower()))
    if had and had in olds:
        print("the system headers are the same as the last build's (an earlier version of the builder): its objects are reused", flush=True)
        with open(note, "w") as f:
            f.write(stamp + chr(10))
        return
    for sub in (os.path.join(work, "objcache"), os.path.join(work, "sa", "build", "obj")):
        if os.path.isdir(sub):
            print("the system headers changed since the last build: its compiled objects are not reused (%s)" % sub, flush=True)
            shutil.rmtree(sub, ignore_errors=True)
    with open(note, "w") as f:
        f.write(stamp + chr(10))


def seed_pipelines(out):
    """The pipelines recorded on the development PC (relink_pipelines_seed.bin in the tools: program keys and draw states, no game
    code), as the game folder's list, so its first start builds them before the title, as TotK Recomp's shipped shader list does,
    instead of compiling each when it is first drawn (the stutter of a first visit). Each release ships the list its own build
    made: the file's first 8 bytes are that build's stamp, and a list the folder has from the same build is kept (it grows as
    the player plays)"""
    seed = os.path.join(ROOT, "relink_pipelines_seed.bin")
    dst = os.path.join(out, "relink_pipelines.bin")
    if not os.path.isfile(seed):
        return
    with open(seed, "rb") as f:
        stamp = f.read(8)
    try:
        with open(dst, "rb") as f:
            if f.read(8) == stamp:
                return
    except OSError:
        pass
    shutil.copyfile(seed, dst)
    print("the shipped pipeline list: %d KB, built before the first title" % (os.path.getsize(seed) >> 10), flush=True)


def ship_state_list(out):
    """The pipeline state list made from play of the game, written as the folder's relink_pipeline_states_shipped.bin: the
    repository's sources (assets/pipeline_states/: the pipeline tour's list and the contributed ones, merged by
    nx2/pipeline_states.py) and (relink) the development PC's own play when it is there (work/pipeline_states.bin), each
    pipeline once; hashes, formats and draw state only, no game code. The first start's shader preparation builds those
    pipelines before the title, from the player's own shaders (relink_shaders.bin), instead of compiling each when it is first
    drawn. Good for any build, and optional: a list that does not read is left out with a line saying so, and the others are
    shipped (the release checks stop on it: nx2/pipeline_states.py check)"""
    import pipeline_states
    src = pipeline_states.sources_dir(ROOT)
    own = os.path.join(ROOT, "work", "pipeline_states.bin")
    dst = os.path.join(out, "relink_pipeline_states_shipped.bin")
    lists = []
    if os.path.isdir(src):
        try:
            lists.append(pipeline_states.merged(src, strict=False))
        except (OSError, SystemExit) as e:
            print("the shipped pipeline state list's sources were left out: %s" % e, flush=True)
    if os.path.isfile(own):
        try:
            lists.append(pipeline_states.read(own))
        except (OSError, SystemExit) as e:
            print("left out of the shipped pipeline state list: %s" % e, flush=True)
    if not lists:
        return
    recs = pipeline_states.unique(pipeline_states.as_v2(lists)[0])
    if not recs:
        return
    data = pipeline_states.pack(recs)
    try:
        with open(dst, "rb") as f:
            same = f.read() == data
    except OSError:
        same = False
    if not same:
        with open(dst + ".new", "wb") as f:
            f.write(data)
        os.replace(dst + ".new", dst)
    print("the shipped pipeline state list: %d pipelines" % len(recs), flush=True)


# (the builders read this line's start: the step was skipped or failed, and the shaders' row says so instead of a check mark)
NOT_PREPARED = "the shaders were not prepared now"
# (a run that prints nothing this long is stopped. Not its whole length: that is 25 minutes on some AMD GPUs, and the driver's own
# step near the end can sit at 99% for minutes)
PREPARE_SILENCE = 15 * 60
GAME_ENV_DROP = ("RELINK_", "PYTHON", "APPDIR", "APPIMAGE", "ARGV0", "OWD")


def span(seconds):
    return "%d minutes" % (seconds // 60) if seconds >= 120 else "%g seconds" % seconds


def game_env(environ=None):
    """The environment the game runs in when the tools start it: without what the AppImage runtime and the tools put there (their
    libraries first on the search path, Python's settings, the RELINK_ build switches), so it loads its own SDL and the system's
    Vulkan, as when the player starts it. The Linux builder's Play button uses it too; the Linux launcher drops the same"""
    env = {k: v for k, v in (os.environ if environ is None else environ).items() if not k.startswith(GAME_ENV_DROP)}
    env.pop("LD_LIBRARY_PATH", None)
    return env


def not_prepared(why):
    print("%s (%s): the game prepares them at its first start" % (NOT_PREPARED, why), flush=True)


def prepare_skipped(a, environ=None):
    """Why the build leaves the shaders to the first start, or None: it prepares them"""
    environ = os.environ if environ is None else environ
    if a.no_prepare_shaders:
        return '"Prepare shaders now" is unticked'
    if environ.get("RELINK_NO_PREPARE", "0") != "0":   # (set and not 0, as the game reads RELINK_NO_UPDATE_CHECK)
        return "RELINK_NO_PREPARE is set"
    if CROSS:   # (relink-game.exe can't run here, and under Wine it would prepare for this PC's GPU, not the one that plays it)
        return "a Windows game built on Linux prepares them on the PC it runs on"
    return None


COUNT_NOUNS = {"programs": "programs", "predicted": "predicted pipelines", "noted": "noted pipelines"}


def prepared_words(words):
    """(relink) What the game's --prepare-shaders said (gpu/vk/vk_progress.h PrepareCountsLine), as the text under its step:
    "@@counts programs|predicted|noted <done> <total>" -> "5,000 of 65,000 programs", "@@phase <words>" -> the words.
    None for anything else"""
    if words[:1] == ["phase"] and len(words) > 1:
        return " ".join(words[1:])
    if words[:1] == ["counts"] and len(words) == 4 and words[1] in COUNT_NOUNS:
        try:
            done, total = int(words[2]), int(words[3])
        except ValueError:
            return None
        if total > 0:
            return "{:,} of {:,} {}".format(min(done, total), total, COUNT_NOUNS[words[1]])
    return None


def prepared_line(line):
    """(relink) One @@ line of the game's --prepare-shaders said as RecompLauncher's "progress <0..1> <text>" (--progress-lines,
    --prepare): its bar is the "shaders" share of the whole build, its text the step's words and its real counts
    ("Preparing shaders · 5,000 of 65,000 programs"). A line the bar does not use says nothing"""
    p = progress_lines
    words = line[2:].split()
    if not words:
        return
    if words[0] == "stage" and len(words) > 2:
        p["lo"], p["hi"] = STAGE_SHARE.get(words[1], (p["hi"], p["hi"]))
        p["text"], p["detail"], p["at"] = " ".join(words[2:]), "", p["lo"]
    elif words[0] == "progress" and len(words) == 2:
        try:
            p["at"] = p["lo"] + min(1.0, max(0.0, float(words[1]))) * (p["hi"] - p["lo"])
        except ValueError:
            return
    elif words[0] in ("counts", "phase"):
        detail = prepared_words(words)
        if detail is None:
            return
        p["detail"] = detail
    else:
        return
    out_line("progress %.3f %s%s" % (p["at"], p["text"], " \u00b7 " + p["detail"] if p["detail"] else ""))


def show_prepared(line):
    """The game's @@stage and @@progress lines go on to the builder, and its real counts (@@counts, @@phase) for the shader
    step's text; its own @@done and @@error would end or fail the build there, so they go on as plain text. For RecompLauncher
    (--progress-lines) and --prepare the bar's lines are also said as "progress <0..1> <text>" (prepared_line)"""
    bar = line.startswith(("@@stage ", "@@progress ", "@@counts ", "@@phase "))
    if bar and (progress_lines["on"] or PREPARE):
        prepared_line(line)
        if PREPARE:   # (--prepare prints no @@ lines)
            return None
    return line if bar or not line.startswith("@@") else line[2:]


def prepare_shaders(cmd, folder=None, silence=PREPARE_SILENCE):
    """The shaders prepared now, under the builder's progress bar, not at the game's first start behind a black window (minutes on
    some GPUs): relink-game --prepare-shaders (host/hos_main.c, gpu/vk/vk_main.cpp), the same work as that first start, in
    the game's folder and environment, as the builders' Play starts it. A PC whose Vulkan can't (exit 3), a run silent for `silence` seconds (then stopped), or
    any other failure leaves the work to the first start, as before: never a failed build. Returns its exit code (None: stopped)"""
    try:
        code = run(cmd, check=False, show=show_prepared, cwd=folder or os.path.dirname(cmd[0]) or None,
                   base=game_env(), silence=silence)
    except OSError as e:
        not_prepared(str(e))
        return 1
    if code is None:
        not_prepared("the game printed nothing for %s and was stopped" % span(silence))
    elif code == 3:
        not_prepared("no usable Vulkan here")
    elif code:
        not_prepared("the game stopped with exit status %d" % code)
    return code


def ship_compute_list(out):
    """The compute programs a play of the game used on the development PC (work/computes.bin, a copy of a played game folder's
    relink_computes.bin: 8 bytes a program, a hash of its code; no game code), as the folder's relink_computes_shipped.bin: a
    lean start builds their pipelines before the title (gpu/vk/vk_draw.cpp precompile_run), from the player's own shaders,
    instead of at their first dispatch in play. Good for any build: optional"""
    src = os.path.join(ROOT, "work", "computes.bin")
    dst = os.path.join(out, "relink_computes_shipped.bin")
    if not os.path.isfile(src):
        return
    if not (os.path.isfile(dst) and filecmp.cmp(src, dst, shallow=False)):
        shutil.copyfile(src, dst)
    print("the shipped compute list: %d programs" % (os.path.getsize(src) // 8), flush=True)


def folder_language(out):
    """the language a game folder was built in: the code line of its language.txt"""
    try:
        with open(os.path.join(out, "language.txt"), encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#") and any(line == code for code, _ in LANGUAGES):
                    return line
    except OSError:
        pass
    return None


def profile_readable(prof):
    """(linux) the profile is made by a recent clang (the Windows tools'): an older one, the system's, cannot read it and stops the
    build. Then the game is built without it (a little slower in play), not at all"""
    if not LINUX:
        return True
    sys.path.insert(0, os.path.join(ROOT, "third_party", "a64-kit", "tools"))
    import toolchain
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, "t.c")
        with open(src, "w") as f:
            f.write("int f(int x) { return x + 1; }" + chr(10))
        r = subprocess.run([toolchain.find("clang"), "-O2", "-Wno-everything", "-fprofile-instr-use=" + prof, "-c", src, "-o",
                            os.path.join(d, "t.o")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode:
        print("this compiler cannot read the play profile (%s): building without it" % (r.stderr.strip().splitlines() or ["?"])[-1],
              flush=True)
    return r.returncode == 0


def copy_writable(src, dst):
    """src's bytes at dst, writable whatever src's mode: copy2 took the mode along, and from a read-only install (a Nix
    store, a packaged tools folder) the copies in the work folder were read-only, so lift.py could not write chunks.txt
    again (PermissionError) and every later build failed on the same file"""
    if os.path.exists(dst):
        os.chmod(dst, stat.S_IREAD | stat.S_IWRITE)
    shutil.copyfile(src, dst)


def refuse_dump_links(folder):
    """An extracted dump holds only files and folders: a link in it was followed, and hard-linked or copied the file it
    names (anywhere on this PC) into the game folder. The folder itself may be one. (Walked as a long path)"""
    for d, dirs, files in os.walk(long_path(folder)):
        for name in dirs + files:
            path = os.path.join(d, name)
            attrs = os.lstat(path)
            if stat.S_ISLNK(attrs.st_mode) or getattr(attrs, "st_file_attributes", 0) & getattr(
                    stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400):
                fail("The game files at %s contain a link (%s): copy them without links and choose that folder."
                     % (folder, path))


def long_path(p):
    """(Windows) p as an extended-length path (\\\\?\\...): a game folder whose deepest file passes 260 characters still links
    and is read; Python takes these without Windows' long-paths setting. Elsewhere, or one already: as is (nup.py's)"""
    if os.name != "nt" or not p:
        return p
    p = os.path.abspath(p)
    if p.startswith("\\\\?\\"):
        return p
    return "\\\\?\\UNC\\" + p[2:] if p.startswith("\\\\") else "\\\\?\\" + p


def link_or_copy(src, dst, progress=True):
    """the romfs by hard links where the disk allows: 26 GB not written twice. (relink) One folder made per folder and the link
    tried at once (a file already there: kept), not a makedirs and an exists per file: 186587 files, ~35 s of it on a rebuild.
    progress=False: no @@progress lines (it runs beside the lift and the compile, Background). Walked as long paths"""
    src, dst = long_path(src), long_path(dst)
    walked = list(os.walk(src))
    total = max(1, sum(len(fs) for _, _, fs in walked))
    i = 0
    for d, _, fs in walked:
        rel = os.path.relpath(d, src)
        t_dir = dst if rel == "." else os.path.join(dst, rel)   # (no "." component: an extended-length path takes none)
        os.makedirs(t_dir, exist_ok=True)
        for f in fs:
            s, t = os.path.join(d, f), os.path.join(t_dir, f)
            try:
                os.link(s, t)
            except FileExistsError:
                pass
            except OSError:
                if not os.path.exists(t):
                    # A retry skips existing targets, so publish the copy only after it is complete.
                    fd, staged = tempfile.mkstemp(prefix=".romfs-", dir=t_dir)
                    try:
                        os.close(fd)
                        shutil.copy2(s, staged)
                        os.replace(staged, t)
                    except BaseException:
                        with contextlib.suppress(FileNotFoundError):
                            if os.name == "nt":
                                # copy2 can carry the source's read-only attribute over.
                                os.chmod(staged, stat.S_IWRITE)
                            os.unlink(staged)
                        raise
            i += 1
            if progress and i % 500 == 0:
                say("progress", "%.3f" % (i / total))


def shader_census_cmd(romfs, out):
    """The shader list, under the same UTF-8 mode as the other steps. -I alone follows the console's code page, and an
    archive name that page cannot print stopped this step: the game then compiled its shaders as it played."""
    return PY + [os.path.join(HERE, "shader_census.py"), long_path(romfs), "--out", out]


LIFT_KEY = ".lift_key"   # (in <work>/sa/gen: what the lifted C there was made from)


def lift_key(exefs, work, env):
    """What the lift's output depends on: the game's code, the translator (nx2/, the vendored a64-kit), the HLE functions host/ defines
    (hooked in the lift; the rest of host/ is compiled after it, so a change there alone does not lift again), the hot list and chunk
    boundaries, the lift's environment and the Python running it. A file the lift never reads may be in it (a new build then lifts
    again); one it reads must be"""
    import kit  # noqa: F401  (a64-kit on the path, for standalone)
    import standalone
    h = hashlib.sha1(sys.version.encode(), usedforsecurity=False)
    h.update(" ".join(sorted(standalone.implemented())).encode())
    # (relink) and the entry hooks host/*.c defines, which the lift writes into the C of their functions (nx2/entry_hooks.py):
    # a hook added there was compiled but never called, the lift kept as it was
    import entry_hooks
    h.update((" hooks " + " ".join(entry_hooks.hooked_symbols())).encode())
    # (each file named from its own base: the exefs and the work folder may be on another drive than the source, which relpath refuses)
    files = [(exefs, os.path.join(exefs, f)) for f in sorted(os.listdir(exefs))]
    if env.get("OOT_EXEFS_PATCHES"):   # (exefs mods: which patch changed which bytes, for the lift's lines; none without them)
        files.append((os.path.dirname(env["OOT_EXEFS_PATCHES"]), env["OOT_EXEFS_PATCHES"]))
    # (relink, 17/11) Of nx2/'s Python files, those the last lift loaded (<gen>/.lift_sources, kit.note_sources), when it says:
    # a change to the builder's other steps (this file, build.py, the assets' scripts) translated the game again, minutes for
    # the same C. A file the lift loads that changed is in the list, and a new import comes with a change to a file in it.
    # Without the list (a lift before this), all of them, as before
    sources = lift_sources(work)
    for top in (HERE, os.path.join(ROOT, "third_party", "a64-kit")):
        for d, dirs, fs in os.walk(top):
            dirs[:] = sorted(x for x in dirs if x != "__pycache__")
            for f in sorted(fs):
                if not f.endswith((".py", ".c", ".h", ".cpp", ".hpp", ".txt", ".json")):
                    continue
                if sources is not None and top == HERE and f.endswith(".py") and \
                        os.path.relpath(os.path.join(d, f), HERE).replace(os.sep, "/") not in sources:
                    continue
                files.append((ROOT, os.path.join(d, f)))
    if sources is not None:
        h.update(("\n".join(sorted(sources)) + "\n").encode())
    files += [(work, os.path.join(work, "hot_funcs.txt")), (work, os.path.join(work, "image", "chunks.txt"))]
    # (relink, T7) the game's sites, which the lift writes into the C (nx2/sites.py): the tables, and what places them (the
    # builder's sites crate and the crates it reads with, or the placement's executable, RELINK_SITES_EXE)
    site_tops = [os.path.join(ROOT, "game", "sites")] + sorted(glob.glob(os.path.join(ROOT, "game", "mods", "*")))
    site_tops += [os.path.join(ROOT, "builder", "crates", c) for c in ("sites", "cfg", "image", "a64")]
    site_tops += [os.path.join(ROOT, "game", "crates", "site-table")]
    for top in site_tops:
        for d, dirs, fs in os.walk(top):
            dirs[:] = sorted(x for x in dirs if x not in ("target", "__pycache__"))
            files += [(ROOT, os.path.join(d, f)) for f in sorted(fs) if f.endswith((".toml", ".rs"))]
    import sites as _sites   # (relink: the release's own placement, tools/prebuilt, when RELINK_SITES_EXE is not set)
    sites_exe = os.environ.get("RELINK_SITES_EXE", "").strip() or _sites.prebuilt_exe()
    if sites_exe:
        files.append((os.path.dirname(sites_exe), sites_exe))
    for base, f in files:
        if os.path.isfile(f):
            h.update(os.path.relpath(f, base).replace(os.sep, "/").encode() + bytes(1))
            with open(f, "rb") as src:
                h.update(hashlib.sha1(src.read(), usedforsecurity=False).digest())
    lift_env = dict(env, **{k: v for k, v in os.environ.items() if k.startswith(("A64_", "OOT_", "RX_"))})
    # (relink, T7) the lift's own switches: nx2's C edits, the sites (nx2/lift.py)
    lift_env.update({k: os.environ[k] for k in ("RELINK_NX2_EDITS", "RELINK_SITES") if k in os.environ})
    # (relink) the profiles are the compile's (build.py), not the lift's: a profile made, changed or taken away does not lift again
    # (a profile cycle lifted three times for the same C, 8 minutes each)
    lift_env = {k: v for k, v in lift_env.items() if k not in ("RX_PGO", "RX_VK_PGO", "RX_VK_PGO_FILE")}
    h.update(repr(sorted(lift_env.items())).encode())
    return h.hexdigest()


def lift_sources(work):
    """The nx2/ Python files the last lift in <work>/sa/gen loaded (kit.note_sources), or the kept lift's (LIFT_KEPT) when
    sa/gen is gone, or None: no list (a lift before it)"""
    for folder in (os.path.join(work, "sa", "gen"), os.path.join(work, LIFT_KEPT)):
        try:
            with open(os.path.join(folder, kit_sources_name()), encoding="utf-8") as f:
                names = {line.strip() for line in f if line.strip()}
        except OSError:
            continue
        if names:
            return names
    return None


def kit_sources_name():
    import kit
    return kit.LIFT_SOURCES


def gen_print(gen):
    """The lifted C's files as the lift left them (names, sizes, times): another builder's lift into the same work folder
    (an older one, or another branch's, which knows nothing of the key) changes it, and the key no longer vouches for it"""
    h = hashlib.sha1(usedforsecurity=False)
    for name in sorted(os.listdir(gen)):
        p = os.path.join(gen, name)
        if name != LIFT_KEY and os.path.isfile(p):
            st = os.stat(p)
            h.update(("%s %d %d\n" % (name, st.st_size, st.st_mtime_ns)).encode())
    return h.hexdigest()


def write_lift_key(work, key):
    gen = os.path.join(work, "sa", "gen")
    with open(os.path.join(gen, LIFT_KEY), "w") as f:
        f.write(key + "\n" + gen_print(gen) + "\n")


def lifted_cut_short(gen):
    """The lifted C files (code_*.c) that do not end as every lifted file does, a function's closing brace and a newline: cut short
    (a run stopped while writing one, a full disk, a second build in the same folder)"""
    bad = []
    if not os.path.isdir(gen):
        return bad
    for f in sorted(os.listdir(gen)):
        if not (f.startswith("code_") and f.endswith(".c")):
            continue
        try:
            with open(os.path.join(gen, f), "rb") as h:
                h.seek(0, 2)
                n = h.tell()
                h.seek(max(0, n - 2))
                end = h.read()
        except OSError:
            end = b""
        if end != b"}\n":
            bad.append(f)
    return bad


def lifted_before(work, key):
    """The lift (and split_hot) in <work>/sa finished before with this key, its C is as that lift left it, and what the later
    steps read of it is there"""
    gen, image = os.path.join(work, "sa", "gen"), os.path.join(work, "sa", "image")
    try:
        with open(os.path.join(gen, LIFT_KEY)) as f:
            lines = f.read().split()
    except OSError:
        return False
    if len(lines) != 2 or lines[0] != key or lines[1] != gen_print(gen):
        return False
    return os.path.isfile(os.path.join(image, "image.bin")) and os.path.isfile(os.path.join(gen, "a64_table.c"))


LIFT_KEPT = "lift_kept"   # (in <work>: the last lift's C and image, compressed, kept for the next update when sa goes)


def _codec():
    """zstandard (the builder's own), else zlib: (extension, compress, decompress)"""
    try:
        import zstandard
        return (".zst", lambda b: zstandard.ZstdCompressor(level=3).compress(b),
                lambda b: zstandard.ZstdDecompressor().decompress(b, max_output_size=1 << 32))
    except ImportError:
        import zlib
        return ".zz", lambda b: zlib.compress(b, 1), zlib.decompress


def keep_lift(work, key):
    """(relink, 17/11) The lifted C and its image, compressed into <work>/lift_kept before sa goes at the end of a player's build
    (~1.5 GB of C as ~100 MB, 2 s on 12 threads). The next update whose lift key is the same takes them back (restore_lift)
    instead of translating the game again: the lift was the longest step of an update that changed the engine alone. Returns
    the bytes kept, 0 when nothing could be"""
    from concurrent.futures import ThreadPoolExecutor
    kept = os.path.join(work, LIFT_KEPT)
    shutil.rmtree(kept, ignore_errors=True)
    if not lifted_before(work, key):
        return 0
    ext, comp, _ = _codec()
    todo = []
    for sub in ("gen", "image"):
        src = os.path.join(work, "sa", sub)
        os.makedirs(os.path.join(kept, sub), exist_ok=True)
        todo += [(os.path.join(src, n), os.path.join(kept, sub, n + ext)) for n in sorted(os.listdir(src))
                 if n != LIFT_KEY and os.path.isfile(os.path.join(src, n))]

    def one(pair):
        with open(pair[0], "rb") as f:
            data = comp(f.read())
        with open(pair[1], "wb") as f:
            f.write(data)
        return len(data)

    try:
        with ThreadPoolExecutor(max(1, min(8, os.cpu_count() or 1))) as ex:
            total = sum(ex.map(one, todo))
        shutil.copy2(os.path.join(work, "sa", "gen", kit_sources_name()), os.path.join(kept, kit_sources_name()))
        with open(os.path.join(kept, "key.txt"), "w") as f:   # (last: a pack cut short has no key and is never taken)
            f.write(key + "\n" + ext + "\n")
    except (OSError, MemoryError) as e:
        print("the translated code was not kept for the next update (%s): it will translate the game again" % e, flush=True)
        shutil.rmtree(kept, ignore_errors=True)
        return 0
    return total


def restore_lift(work, key):
    """The lift kept by keep_lift, back in <work>/sa when its key is this build's: True when it is"""
    from concurrent.futures import ThreadPoolExecutor
    kept = os.path.join(work, LIFT_KEPT)
    try:
        with open(os.path.join(kept, "key.txt")) as f:
            stored, ext = (f.read().split() + ["", ""])[:2]
    except OSError:
        return False
    codec = _codec()
    if stored != key or ext != codec[0]:
        return False
    decomp = codec[2]
    todo = []
    for sub in ("gen", "image"):
        dst = os.path.join(work, "sa", sub)
        if os.path.isdir(dst):
            shutil.rmtree(dst)
        os.makedirs(dst)
        todo += [(os.path.join(kept, sub, n), os.path.join(dst, n[:-len(ext)])) for n in sorted(os.listdir(os.path.join(kept, sub)))
                 if n.endswith(ext)]

    def one(pair):
        with open(pair[0], "rb") as f:
            data = decomp(f.read())
        with open(pair[1], "wb") as f:
            f.write(data)

    try:
        with ThreadPoolExecutor(max(1, min(8, os.cpu_count() or 1))) as ex:
            list(ex.map(one, todo))
    except Exception as e:   # (OSError, MemoryError, zstandard.ZstdError, zlib.error: any of them, the lift runs instead)
        print("the translated code kept from the last build could not be read back (%s): translating the game again" % e, flush=True)
        for sub in ("gen", "image"):
            shutil.rmtree(os.path.join(work, "sa", sub), ignore_errors=True)
        return False
    write_lift_key(work, key)
    return lifted_before(work, key)


def ngx_script():
    """scripts/ngx_sdk.py: NVIDIA's DLSS SDK, its file table and where each file goes"""
    import importlib.util
    path = os.path.join(ROOT, "scripts", "ngx_sdk.py")
    if not os.path.isfile(path):   # (the AppImage carries no scripts/: its Vulkan back end comes built, without DLSS)
        fail("NVIDIA DLSS (RELINK_NGX_SDK) needs %s, which this builder does not carry: its renderer is built without DLSS. "
             "Unset RELINK_NGX_SDK, or build ReLink from source for DLSS." % path)
    spec = importlib.util.spec_from_file_location("ngx_sdk", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ngx_platform():
    return "linux" if LINUX else "windows"


def fetch_ngx_sdk(a):
    """--fetch-ngx-sdk (the ReLink's NVIDIA DLSS tick): NVIDIA's DLSS SDK into RELINK_NGX_SDK before the build, once
    NVIDIA's license was accepted (--accept-nvidia-license: the builder asked first). Only what is missing or not the file
    expected is downloaded"""
    sdk = os.environ.get("RELINK_NGX_SDK", "")
    if not sdk:
        fail("--fetch-ngx-sdk needs RELINK_NGX_SDK, the folder NVIDIA's DLSS SDK goes into.")
    if not a.accept_nvidia_license:
        fail("NVIDIA DLSS needs NVIDIA's license accepted first (--accept-nvidia-license).")
    ngx = ngx_script()
    print(ngx.NOTICE, flush=True)
    print("NVIDIA's license accepted: getting NVIDIA's DLSS SDK into %s" % sdk, flush=True)
    try:
        ngx.fetch(sdk, ngx_platform(), say=lambda line: print(line, flush=True))
    except (OSError, ValueError) as e:
        fail("NVIDIA's DLSS SDK could not be downloaded (%s). Check the connection and build again, or untick NVIDIA DLSS." % e)


def ngx_built():
    """This build has NVIDIA DLSS: RELINK_NGX_SDK holds this platform's library (what nx2/build.py takes)"""
    sdk = os.environ.get("RELINK_NGX_SDK", "")
    return bool(sdk) and os.path.isfile(ngx_script().library(sdk, ngx_platform()))


FSR_MARK = ".relink_fsr"   # (in a game folder built with AMD FSR 4: --update builds it with FSR again)


def fsr_wanted(a, out):
    """AMD FSR 4 in this build (--fsr; or --update of a folder built with it, unless --no-fsr): nothing to download, AMD's
    MIT headers are in third_party/fidelityfx and its DLLs are the player's (the readme)"""
    if getattr(a, "no_fsr", False):
        return False
    return bool(getattr(a, "fsr", False)) or bool(a.update and os.path.isfile(os.path.join(out, FSR_MARK)))


def place_ngx_runtime(out):
    """(NVIDIA DLSS) a game built with NVIDIA's SDK (RELINK_NGX_SDK, as nx2/build.py takes it) gets DLSS's runtime in its ngx
    folder, where gpu/vk/vk_dlss.cpp looks first: nvngx_dlss.dll on Windows, libnvidia-ngx-dlss.so.<version> on Linux. Never
    NGX's core (_nvngx.dll is the driver's) and nothing beside the exe. Returns the file placed, or None"""
    ngx = ngx_script()
    platform = ngx_platform()
    sdk = os.environ.get("RELINK_NGX_SDK", "")
    if not sdk or not (os.path.isfile(ngx.library(sdk, platform)) and os.path.isfile(ngx.runtime(sdk, platform))):
        # (a folder built with DLSS before and rebuilt without it loses NVIDIA's runtime too)
        stale = os.path.join(out, "ngx", ngx.runtime_name(platform))
        if os.path.isfile(stale):
            with contextlib.suppress(OSError):
                os.remove(stale)
                os.rmdir(os.path.dirname(stale))
        return None
    dst = ngx.install_runtime(sdk, platform, os.path.join(out, "ngx"))
    print("NVIDIA DLSS: %s (NVIDIA's, under NVIDIA's license: never share this game folder)" % dst, flush=True)
    return dst


def game_path(a):
    """--game: a .nup file is --nup, a folder with exefs and romfs is --exefs and --romfs. And the launcher beside these tools
    (ReLink.exe, when they are a ReLink package) is the builder the game folder names, so the game's update offer builds it
    again with them"""
    if a.nup or a.romfs or a.exefs:
        fail("--game is your copy of the game on its own: leave out --nup, --romfs and --exefs.")
    path = os.path.abspath(a.game)
    if os.path.isfile(path):
        a.nup = path
    elif os.path.isdir(path):
        exefs, romfs = os.path.join(path, "exefs"), os.path.join(path, "romfs")
        if not (os.path.isfile(os.path.join(exefs, "main")) and os.path.isdir(romfs)):
            fail("The folder %s does not hold the game's exefs (with its main file) and romfs folders. Choose your .nup file, or "
                 "the folder that holds those two." % path)
        a.exefs, a.romfs = exefs, romfs
    else:
        fail("Your copy of the game was not found at %s." % path)
    builder = os.path.join(os.path.dirname(ROOT), "ReLink.exe")
    if os.name == "nt" and not os.environ.get("RELINK_BUILDER_EXE") and os.path.isfile(builder):
        os.environ["RELINK_BUILDER_EXE"] = builder


def parse_args():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--nup")
    # (a launcher's one path, RecompLauncher's {game}: a .nup file, or a folder with the game's exefs and romfs folders)
    p.add_argument("--game", help="your copy of the game: a .nup file, or a folder holding its exefs and romfs folders")
    p.add_argument("--progress-lines", action="store_true", help="also print 'progress <0..1> <text>' lines (RecompLauncher)")
    p.add_argument("--romfs")
    p.add_argument("--exefs")
    p.add_argument("--out")
    p.add_argument("--work", default=os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"),
                                                  "relink-builder-windows" if CROSS else "relink-builder")   # (the objects apart)
                   if os.name != "nt" else os.path.join(os.environ.get("LOCALAPPDATA", ROOT), "ReLink"))
    # (RELINK_JOBS: fewer compilers on a PC short of memory; the AppImage's builds pass no --jobs)
    p.add_argument("--jobs", type=int)
    p.add_argument("--language", default="en-US", help="the game's language: a code from LANGUAGES, written to language.txt")
    p.add_argument("--check", action="store_true")
    p.add_argument("--prepare", action="store_true", help="for a launcher: no @@ lines, progress lines, --out ~/Games/ReLink unless given")
    p.add_argument("--update", help="a game folder built before: built again from the game files it keeps (the game's update offer)")
    p.add_argument("--no-prepare-shaders", action="store_true",
                   help="leave the shaders' preparation to the game's first start (the builder's \"Prepare shaders now\" unticked)")
    p.add_argument("--log", metavar="FILE", help="also save build output to a UTF-8 file (replaces the file if it exists)")
    # (NVIDIA DLSS, off unless asked: NVIDIA's SDK into RELINK_NGX_SDK first, under NVIDIA's license. scripts/ngx_sdk.py)
    p.add_argument("--fetch-ngx-sdk", action="store_true", help="download NVIDIA's DLSS SDK into RELINK_NGX_SDK before the build")
    p.add_argument("--accept-nvidia-license", action="store_true", help="NVIDIA's DLSS SDK license, accepted (with --fetch-ngx-sdk)")
    # (AMD FSR 4, off unless asked: nothing is downloaded. gpu/vk/vk_fsr4.cpp)
    p.add_argument("--fsr", action="store_true", help="build with AMD FSR 4 (AMD's DLLs are not included: see the readme)")
    p.add_argument("--no-fsr", action="store_true", help="with --update: build without AMD FSR 4 even if the folder had it")
    a = p.parse_args()
    if a.prepare:   # (first: a bad --game, game_path below, is said as the launcher's "error" line)
        global PREPARE
        PREPARE = True
        a.out = a.out or os.path.join(os.path.expanduser("~"), "Games", "ReLink")
    if a.game:   # (the copy chosen, as --nup or --exefs and --romfs, before anything else reads them)
        game_path(a)
        a.game_resolved = True
    a.default_work = p.get_default("work")   # (main: the builder's own work folder, stop_stray_compilers)
    return a


def game_data(bg, files_job, romfs, out):
    """(relink) What the build makes from the game's own files (the RomFS) for the game folder, in a Background beside the lift and
    the compile: once the files are in place (files_job, the unpacking or linking, waited for first), the steps one after the
    other. None of them stops the build: each says what the game does without its file"""
    if files_job is not None:
        error = files_job.wait()
        if error:
            raise SystemExit(error)
    # (an incomplete dump's damaged textures, in a RomFS this builder unpacked: once per unpack, before the steps that read them)
    stand_in_damaged_files(out, romfs, progress=False)
    # every shader of the game, for its first start to translate (gpu/vk/vk_shader.cpp seed_open). Without it the game still runs, compiling them
    # as it meets them: not worth stopping a finished build for
    if run(shader_census_cmd(romfs, os.path.join(out, "relink_shaders.bin")), check=False, output=sys.stderr):
        out_line("the shader list was not made: the game will compile its shaders as it plays")
    # (issue 14) Some dumps hold textures whose first kilobytes are zeros; the game cannot decode them and never finishes loading
    # the models that need one: the fairy fountains' floor and walls were not drawn, and as an adult the model was loaded again
    # and again for good; a damaged piece of an area's baked lighting leaves what it lights black. tools/dump_repair.py finds
    # every damaged texture and writes a small mod that stands in for those that have an intact relative, from the player's own
    # files; it was a step for the player to run by hand (README), now every build does it. Not worth stopping a build for
    repair = os.path.join(ROOT, "tools", "dump_repair.py")
    if os.path.isfile(repair) and run(PY + [repair, romfs, os.path.join(out, "mods", "00-dump-repair")], check=False,
                                      output=sys.stderr):
        out_line("the dump's damaged textures were not checked: the game runs without the stand-ins")
    # (relink) the Travel places' positions, arrival events and story marks (gpu/vk/oot_tp_places_data.h), from the
    # player's own maps (nx2/teleport_places.py, zstandard alone). Without them the places arrive with the plain event, no pictures
    if run(PY + [os.path.join(HERE, "teleport_places.py"), "--romfs", romfs, "--out", out], check=False, output=sys.stderr):
        out_line("the Travel places' data was not made: they arrive with the plain event and take no pictures")
    # (relink) the item wheel's icons, names and sounds (gpu/vk/vk_wheel.cpp, host/oot_wheel.c, host/nn_audio.c): the game's own,
    # from the RomFS, at every build (nx2/wheel_assets.py). Without them the wheel shows the items' names in English, silently
    wheel = os.path.join(out, "wheel")
    for script, opt, name, without in (("wheel_assets.py", "--icons", "icons.bin", "it shows the items' names"),
                                       ("wheel_names.py", "--out", "names.bin", "it names the items in English"),
                                       ("wheel_sounds.py", "--out", "sounds.bin", "it is silent")):
        if run(PY + [os.path.join(HERE, script), "--romfs", romfs, opt, os.path.join(wheel, name)], check=False, output=sys.stderr):
            out_line("the item wheel's %s was not made: %s" % (name, without))
    # the button prompts of other controllers (host/prompts.c serves the face's files first, then the labels' font below): the
    # game's icon font redrawn per controller face, with its textures, with fontTools (nx2/prompt_assets.py). Made first, into a
    # prompts folder of its own: the labels' files go in beside them. Without it the labels' font below, or the game's own icons
    prompts = os.path.join(out, "prompts")
    shutil.rmtree(prompts, ignore_errors=True)
    if importlib.util.find_spec("fontTools") is None:
        out_line("the button prompts of other controllers were not made (no fontTools): the labels' font or the game's own icons")
    elif run(PY + [os.path.join(HERE, "prompt_assets.py"), "--romfs", romfs, "--out", prompts], check=False, output=sys.stderr):
        out_line("the button prompts of other controllers were not made: the labels' font or the game's own icons")
        shutil.rmtree(prompts, ignore_errors=True)


def spinning_disk(folder):
    """True on a hard drive, False on an SSD, None when the drive cannot be told (nx2/disk.py)"""
    return _disk.spinning(folder)


def warn_slow_disk(*folders):
    """A build reads and writes tens of gigabytes, and on a hard drive it takes much longer than on an SSD. Say so, and build
    anyway: the player may have no other folder with the room. Said once, for the first folder on a hard drive."""
    for folder in folders:
        if spinning_disk(folder) is True:
            # (on stderr under --prepare: RecompLauncher reads stdout's progress lines only)
            print("Warning: %s is on a hard drive. An SSD builds the game much faster: build there if you can. "
                  "The build goes ahead on this drive." % folder, file=sys.stderr if PREPARE else sys.stdout, flush=True)
            return


def main(a=None):
    if a is None:
        a = parse_args()
    progress_lines["on"] = getattr(a, "progress_lines", False)
    if getattr(a, "game", None) and not getattr(a, "game_resolved", False):   # (an a not from parse_args)
        game_path(a)
    if a.jobs is not None and a.jobs < 0:
        fail("--jobs must be 1 or more, or 0 for automatic.")
    a.jobs = chosen_jobs(a.jobs)
    os.makedirs(a.work, exist_ok=True)
    no_throttle()
    if os.name == "nt":   # (the PC kept awake while this runs: a build is 45 minutes, and sleep stopped it)
        import ctypes
        ctypes.WinDLL("kernel32").SetThreadExecutionState(0x80000000 | 0x00000001)
        # (relink, issue 6) normal priority for this process and the one-process steps it runs (reading the copy, the lift): started
        # below normal by the launcher, they ran on an Intel CPU's efficiency cores for over an hour with the performance cores idle.
        # The compilers stay at normal too, for the same reason; RELINK_LOW_PRIORITY=1 puts them below normal (build.py below_normal)
        k = ctypes.WinDLL("kernel32")
        k.GetCurrentProcess.restype = ctypes.c_void_p
        k.GetPriorityClass.argtypes = [ctypes.c_void_p]
        k.SetPriorityClass.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        try:
            if k.GetPriorityClass(k.GetCurrentProcess()) in (0x40, 0x4000):   # (IDLE, BELOW_NORMAL)
                k.SetPriorityClass(k.GetCurrentProcess(), 0x20)   # (NORMAL_PRIORITY_CLASS)
        except (OSError, ValueError, TypeError):
            pass
    if a.check:
        return check(a, a.work)
    if a.update:
        a.out = a.update
        a.language = folder_language(a.update) or a.language
    if not a.out or not (a.update or a.nup or (a.romfs and a.exefs)):
        fail("needs --out, and --nup or --romfs with --exefs")
    out = os.path.abspath(a.out)
    work = os.path.abspath(a.work)
    warn_slow_disk(out, work)   # (a warning, not a stop: a hard drive still builds, only much slower)
    check_writable(out)
    # (linux) the compiler probe waits until the compile. The game-free cache test stops at the lift, and a missing
    # compiler is still said before the long compile, not after the package has been read
    check_cpu()   # (no game read yet: the AppImage on a CPU without AVX2 stops here)
    if not LINUX:
        check_windows_sdk()
    stop_stray_compilers(work, a.default_work)
    drop_stale_objects(work)
    if getattr(a, "fetch_ngx_sdk", False):
        fetch_ngx_sdk(a)
    # (AMD FSR 4: the build's switch for nx2/build.py, and the folder's mark for the next --update)
    if fsr_wanted(a, out):
        os.environ["RELINK_FSR"] = "1"
        open(os.path.join(out, FSR_MARK), "w").close()
        if os.environ.get("RELINK_VK_PREBUILT"):   # (the AppImage's back end, built without FSR 4)
            print("--fsr: this build uses the prebuilt Vulkan back end (RELINK_VK_PREBUILT), which has no AMD FSR 4: the "
                  "Upscaler row will not offer it", flush=True)
    else:
        os.environ.pop("RELINK_FSR", None)
        if os.path.isfile(os.path.join(out, FSR_MARK)):
            os.remove(os.path.join(out, FSR_MARK))
    exefs = os.path.join(work, "exefs")
    romfs = os.path.join(out, "romfs")

    say("stage", "read", "Reading your game files")
    files_job = None   # (the RomFS unpacked or linked beside the lift and the compile: Background)
    clear_folder(exefs)
    kept = os.path.join(out, ".relink_exefs")   # (the game's code as read, kept in the folder: what an update builds from again)
    if a.update:
        if not os.path.isdir(kept) or not os.path.isdir(romfs):
            fail("This game folder has no copy of the game files to update from: it was built before updates came in. Choose your game files "
                 "in ReLink and build into the same folder once; updates after that work by themselves.")
        check_cache_paths(out, (kept, romfs))
        shutil.copytree(kept, exefs)
        check_modules(exefs)
    elif a.nup:
        # (what an earlier build left is not kept without a reason to trust it: builders before the compressed .nup fix wrote those files as
        # they lay, so a folder they left held broken game data, and the game crashed at start over its empty dictionaries)
        game = os.path.join(out, ".game")
        good = os.path.join(out, ".relink_romfs")
        check_cache_paths(out, (game, good, kept, romfs))
        # (an update of the builder over the same .nup: nothing to read again, only what the build needs. Issues 21 and 28)
        try:
            st = os.stat(a.nup)
        except OSError as e:
            fail("Could not access your .nup file %s: %s. Check that the file is still there, reconnect its drive if needed, "
                 "or choose the file again in ReLink." % (a.nup, e))
        stamp = "unpacked by this builder: %s %d" % (os.path.basename(a.nup), st.st_size)
        same = False
        if os.path.exists(good) and os.path.isdir(romfs) and os.path.isdir(kept):
            with open(good) as f:
                same = f.read().strip() == stamp
        if same:
            print("the game was read from this .nup before: reading it again is skipped", flush=True)
            shutil.copytree(kept, exefs)
        else:
            shutil.rmtree(game, ignore_errors=True)
            with contextlib.suppress(FileNotFoundError):   # (a new unpack is checked again)
                os.remove(os.path.join(out, ".relink_romfs_checked"))
            # Keep the last usable cache until the new package has been read and validated.
            staged_exefs = os.path.join(game, "exefs")
            try:
                # (relink) The code first (5 files, 38 MB): the lift and the compile read nothing else. The RomFS (186587 files, 26 GB)
                # is unpacked beside them (Background) and put in place before the steps that read it; a first build waited for it
                # before it began translating (~5 minutes here at 92 MB/s from a USB SSD, far longer from a hard disk). Its version
                # is checked first from the package's own table of names (issue 88: said before anything is built)
                run(PY + ["nx2/nup.py", a.nup, "--extract", game, "--only", "exefs"])
                check_modules(staged_exefs)
                check_supported_build(staged_exefs)
                import nup as nup_file
                try:
                    resource = nup_file.resource_names(a.nup)
                except (OSError, ValueError, IndexError) as e:
                    fail("The .nup file could not be read: %s. Download or copy it again." % e)
                if resource is None:
                    fail("The package did not contain a romfs folder.")
                why = romfs_problem(None, nup=a.nup, resource=resource)
                if why:
                    fail(why)
            except (OSError, SystemExit):   # (an unpack that did not succeed is not left behind)
                try:
                    shutil.rmtree(game)
                except FileNotFoundError:
                    pass
                except OSError as e:
                    print("Could not remove the incomplete extraction at %s (%s)." % (game, e), flush=True)
                raise
            shutil.move(staged_exefs, exefs)
            shutil.rmtree(kept, ignore_errors=True)
            shutil.copytree(exefs, kept)

            def unpack(bg, nup_path=a.nup):
                gb = {"have": 0.0, "of": 0.0}

                def line(text):
                    m = re.match(r"\s*title \d+: .* romfs \d+ files, ([\d.]+) GB", text)
                    if m and not gb["of"]:
                        gb["of"] = float(m.group(1))
                    m = re.match(r"\s*\d+ files, ([\d.]+) GB", text)
                    if m:
                        gb["have"] = float(m.group(1))
                        bg.state = "%.1f of %.1f GB" % (gb["have"], gb["of"]) if gb["of"] else "%.1f GB" % gb["have"]
                if not bg.run(PY + ["nx2/nup.py", nup_path, "--extract", game, "--only", "romfs", "--yield"], on_line=line):
                    shutil.rmtree(game, ignore_errors=True)   # (an unpack that did not succeed is not left behind)
                    return
                if not os.path.isdir(os.path.join(game, "romfs")):
                    shutil.rmtree(game, ignore_errors=True)
                    bg.error = "The package did not contain a romfs folder."
                    return
                if os.path.exists(good):   # (an earlier .nup's: stopped halfway below, its files would pass for read)
                    os.remove(good)
                if os.path.exists(romfs):
                    shutil.rmtree(romfs)
                shutil.move(os.path.join(game, "romfs"), romfs)
                keep_heads(out, game, stamp)   # (the damaged .zs files the extraction saw: stand_in_damaged_files opens none again)
                shutil.rmtree(game, ignore_errors=True)
                with open(good, "w") as f:   # (last: a build stopped before this unpacks the files again)
                    f.write(stamp + chr(10))
            files_job = Background("game files", unpack)
        check_modules(exefs)
    else:
        why = romfs_problem(a.romfs)   # (issue 26: said before anything is read or built)
        if why:
            fail(why)
        check_cache_paths(out, (kept, romfs))
        refuse_dump_links(a.exefs)
        refuse_dump_links(a.romfs)
        shutil.copytree(a.exefs, exefs)   # (unpacked in place: the user's copy stays as it is)
        run(PY + ["nx2/unpack.py", exefs])
        # (relink) the RomFS's 186587 links beside the lift and the compile, which do not read it (Background)
        files_job = Background("game files", lambda bg, src=a.romfs: link_or_copy(src, romfs, progress=False))
        shutil.rmtree(kept, ignore_errors=True)
        shutil.copytree(exefs, kept)
    check_supported_build(exefs)
    code = exefs
    say("progress", "1")
    # (relink) what the game makes from its own files, beside the lift and the compile once they are in place (Background): it
    # reads only the RomFS and writes only these data files. Started after the mods' patches were read (the dump repair writes a mod)
    data_job = Background("game data", lambda bg, wait_for=files_job: game_data(bg, wait_for, romfs, out))

    # (made once on the development PC: lists of addresses and counts, no game code)
    for name in ("hot_funcs.txt", "hot_order.txt", "relink_pieces.prof", "relink_vk.profdata", "relink.res"):
        src = os.path.join(ROOT, "work", name)
        dst = os.path.join(work, name)
        # (copied only when it differs: a compiler still ending from a cancelled build keeps the profile mapped, WinError 1224)
        if os.path.exists(src) and not (os.path.exists(dst) and filecmp.cmp(src, dst, shallow=False)):
            copy_writable(src, dst)
    os.makedirs(os.path.join(work, "image"), exist_ok=True)
    src = os.path.join(ROOT, "work", "image", "chunks.txt")   # (where the lifted code's files begin: addresses)
    if os.path.exists(src):
        copy_writable(src, os.path.join(work, "image", "chunks.txt"))
    env = {"OOT_WORK": work, "OOT_EXEFS": code, "OOT_ROMFS": romfs, "OOT_DUMP": out, "RX_RELEASE": "1", "A64_HOT_CHUNK": "1"}
    if os.path.exists(os.path.join(work, "hot_funcs.txt")):
        env["A64_HOT_FUNCS"] = os.path.join(work, "hot_funcs.txt")
    if os.path.exists(os.path.join(work, "relink_pieces.prof")) and profile_readable(os.path.join(work, "relink_pieces.prof")):
        env["RX_PGO"] = os.path.join(work, "relink_pieces.prof")

    # the mods' ExeFS patches (nx2/exefs_patches.py): the lift writes them into main before it translates it, so they are part of
    # its key; none (no mods, or none with ExeFS patches for this version): the lift and its key as without mods
    import exefs_patches
    patch_files = exefs_patches.collect(exefs, out, user=None)   # (mods.json: exefs_patches.list_file)
    patches_json = os.path.join(work, "exefs_patches.json")
    if any(f["kind"] in ("code", "data") for f in patch_files):
        with open(patches_json, "w", encoding="utf-8") as f:
            json.dump(patch_files, f)
        env[exefs_patches.ENV] = patches_json
        with open(patches_json, "rb") as f:
            env[exefs_patches.ENV + "_SHA1"] = hashlib.sha1(f.read(), usedforsecurity=False).hexdigest()
    elif os.path.exists(patches_json):
        os.remove(patches_json)
    built_list = os.path.join(work, "exefs_patches.txt")   # (put in the game folder once the build is in: below)
    # (relink) written with no patch too: its last line, the patched ranges, is what lets the native hooks run (bounds, physics)
    exefs_patches.write_list(patch_files, built_list)

    say("stage", "lift", "Translating the game to PC code")
    # (the same game, tools and settings as the lift before: its C is what this lift would write, and nothing recompiles from it. A
    # rebuild after a change to host/ alone skips the minutes of the lift)
    key = lift_key(code, work, env)
    gen_dir = os.path.join(work, "sa", "gen")
    # (a lifted file cut short, "g_module_b" where g_module_base was, stopped the compile at every try. Before the compile every one
    # must end as a function does: one that does not is translated again, once; a second time says what to check)
    for attempt in range(2):
        if lifted_before(work, key):   # (never on the second pass: its key was taken away below)
            print("the game was translated with these tools before: translating it again is skipped", flush=True)
        elif attempt == 0 and restore_lift(work, key):
            print("the translation the last build kept is this one: translating the game again is skipped", flush=True)
        else:
            key_file = os.path.join(gen_dir, LIFT_KEY)
            if os.path.exists(key_file):
                os.remove(key_file)   # (a lift stopped halfway leaves no key behind)
            # (relink) the lifted C of an earlier lift goes first: a file that lift made and this one does not (another builder's
            # naming, a chunk cut short) was compiled with the new ones, undefined or doubly defined game functions at the link.
            # The objects stay cached by their contents, so a file this lift writes the same is not compiled again
            if os.path.isdir(gen_dir):
                for f in os.listdir(gen_dir):
                    if f.startswith("code_") and (f.endswith(".c") or f.endswith(".c.whole") or f.endswith(".part")):
                        try:
                            os.remove(os.path.join(gen_dir, f))
                        except FileNotFoundError:
                            pass   # (already gone: another cleanup removed it)
                        except OSError as e:
                            fail("Could not remove earlier translated file %s: %s. The new translation has not started." %
                                 (os.path.join(gen_dir, f), e))
            run(PY + ["nx2/lift.py", "--standalone", "--write", "--exefs", code, "--work", work], env)
            if os.path.isfile(os.path.join(gen_dir, "code_hot.c")):
                run(PY + ["nx2/split_hot.py", gen_dir], env)   # (eight files side by side: ~6 minutes, not 79)
            # (the key again, from the files this lift loaded (.lift_sources): what the next build computes. The one above may have
            # been from all of nx2/, a lift before the list)
            key = lift_key(code, work, env)
            write_lift_key(work, key)
        cut = lifted_cut_short(gen_dir)
        if not cut:
            break
        key_file = os.path.join(gen_dir, LIFT_KEY)
        if os.path.exists(key_file):
            os.remove(key_file)
        print("translated files cut short (%s): the game is translated again" % ", ".join(cut[:6]), flush=True)
    else:
        fail("The translated game came out cut short twice (%s). Check that the drive with %s has free space, and that no antivirus "
             "and no second ReLink build is working in that folder, then update again." % (", ".join(cut[:6]), work))

    # (relink) the Vulkan library's own profile, made like the game code's (work/relink_vk.profdata): passed to the compile unless
    # RX_VK_PGO is set already (gen, or another profile). Set after the lift's key: the lift does not read it
    vk_prof = os.path.join(work, "relink_vk.profdata")
    if not os.environ.get("RX_VK_PGO") and os.path.exists(vk_prof) and profile_readable(vk_prof):
        env["RX_VK_PGO"] = vk_prof

    if LINUX:
        check_linux_compiler()
    # (the compile's timer: build.py reads the record of the earlier builds on this PC, says which files this run really
    # rebuilds and how long the rest will take, and reports each module's seconds; they go into the record below)
    env["RELINK_TIMES"] = times_path(work)
    run_files, plan = {}, [0, 0]
    say("stage", "compile", "Compiling")
    compile_started = time.time()
    done = {"n": 0.0, "of": 1.0}
    # (the progress by each file's share of the compile time, not by the count of files: the build takes the biggest first, and
    # the 515 small files were 89% of the count and 10% of the time, so 45 of 579 files read as 8% when it was ~45%, and the
    # builder said "452 minutes left" an hour from the end. Seconds per MB measured on a full build: the eight hot files (-O2,
    # the play profile) 23.5, the other game files 3.4, the rest ~1.3 s each)
    gen = os.path.join(work, "sa", "gen")

    def cost(name, mb=None):
        if mb is None:
            try:
                mb = os.path.getsize(os.path.join(gen, name)) / (1 << 20)
            except OSError:
                mb = 0
        return 23.5 * mb if name.startswith("code_hot") else 3.4 * mb + 1 if name.startswith("code_") else 1.3

    def compiled(line):
        m = re.match(r"(\d+) files, ", line)
        if m:
            try:
                ours = [f for f in os.listdir(gen) if f.startswith("code_") and f.endswith(".c")]
            except OSError:
                ours = []
            done["of"] = sum(cost(f) for f in ours) + max(0, int(m.group(1)) - len(ours)) * 1.3
        else:
            m = re.match(r"\s+(\S+)\s+(\d+) MB\s+\d+s", line)
            if m:
                done["n"] += cost(m.group(1))
                say("progress", "%.3f" % min(1.0, done["n"] / max(1.0, done["of"])))
        if line.startswith("@@file "):
            parts = line.split(" ")
            if len(parts) == 4 and parts[3] in ("new", "again"):
                try:
                    seconds = float(parts[2])
                except ValueError:
                    return
                if seconds > 0:   # (a module a cache held is not a measurement of this PC)
                    run_files[parts[1]] = seconds
        elif line.startswith("@@plan "):
            parts = line.split(" ")
            if len(parts) == 3 and parts[1].isdigit() and parts[2].isdigit():
                plan[:] = [int(parts[1]), int(parts[2])]
    try:
        run(PY + ["nx2/build.py", "--standalone", "--jobs", str(a.jobs)], env, compiled)
    except SystemExit:
        # (relink) a compile or link that failed forgets the lift: the next build translates the game again. A lifted file cut short
        # (an antivirus, a full disk, a stopped run: "g_module_b" for g_module_base, issue 1197) or lifted C another builder left (20
        # undefined game functions at the link, issue 1176) otherwise failed the same way at every try, the key still matching
        # (relink, 13/11: not with RELINK_KEEP_BUILD_FILES=1, a developer's incremental builds: a compile error in one file of
        # the Vulkan back end threw away the game's 445 compiled units, 48 minutes to build them again, twice in one night)
        if os.environ.get("RELINK_KEEP_BUILD_FILES", "0") not in ("", "0"):
            print("the build failed: its lifted code and objects are kept (RELINK_KEEP_BUILD_FILES=1)", flush=True)
            raise
        key_file = os.path.join(work, "sa", "gen", LIFT_KEY)
        if os.path.exists(key_file):
            os.remove(key_file)
        shutil.rmtree(os.path.join(work, LIFT_KEPT), ignore_errors=True)   # (and the kept one: the next build lifts from scratch)
        # (and its compiled objects go too: a cached runtime object from another version linked with every object "compiled in 0s"
        # and a64_dirty, a64_icall, a64_lookup, recomp_cntpct undefined, at every try (issue 1197, Linux, v2.0.10))
        for sub in (os.path.join(work, "objcache"), os.path.join(work, "sa", "build", "obj")):
            shutil.rmtree(sub, ignore_errors=True)
        print("the build failed: the next one translates and compiles the game again (nothing of this one is reused)", flush=True)
        raise
    compile_seconds = time.time() - compile_started

    say("stage", "finish", "Putting the game folder together")
    # (relink) the game files unpacked beside the lift and the compile (Background): in place before the new game goes in, so a
    # package that could not be unpacked leaves the folder's game as it was
    if files_job is not None:
        error = files_job.wait(lambda bg: out_line("still unpacking the game files: %s" % (bg.state or "a moment")))
        if error:
            fail(error)
    built = os.path.join(work, "sa", "build")
    # (the new files are copied in beside the old ones as <name>.new and swapped in only once all are complete: a build stopped while
    # copying, or a full disk, left a half-written 460 MB relink-game.exe and no game to play. The old game stays playable until the swap)
    # (Windows) ReLink.exe in the folder is the game's launcher: the small setup, which opens the installed launcher for this
    # folder (Play, the settings, and Update when a newer release is out: launcher/setup/setup.c launch mode), or starts the game
    # when no launcher is installed. The game (relink-game.exe) and its DLLs are in bin\; its files (image.bin, romfs, saves,
    # settings, caches) stay in the folder (host/hos_paths.h). Without the setup (a development build) relink-game.exe is in the folder
    staged = []
    # (Linux) the same launcher, as a script, when this is a packaged builder (the AppImage sets RELINK_TOOLS). A source
    # checkout leaves relink in the folder, as a development build on Windows does when the setup exe is not beside it
    launcher = os.path.join(os.path.dirname(os.path.abspath(ROOT)), "ReLink-Setup.exe")
    if LINUX:
        script = os.path.join(ROOT, "builder", "linux", "relink-folder")
        launcher = script if os.environ.get("RELINK_TOOLS") and os.path.isfile(script) else None
    else:
        launcher = launcher if os.path.isfile(launcher) else None
    game_dir = os.path.join(out, "bin") if launcher else out
    os.makedirs(game_dir, exist_ok=True)
    ffmpeg_dlls = [] if LINUX else sorted(f for f in os.listdir(built) if f.endswith(".dll") and f.startswith(("av", "sw")))
    # (relink, 0.7) Microsoft's Visual C++ runtime for AMD's FSR library, in vcrt beside it: taken only where the PC has none
    # (gpu/vk/vk_fsr.cpp), so it is never in the way of the runtime Windows has
    vcrt = [] if LINUX else ["vcrt/" + f for f in ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll")]
    for n in BESIDE + ffmpeg_dlls + vcrt:
        src = os.path.join(built, n)
        if os.path.exists(src):
            os.makedirs(os.path.dirname(os.path.join(game_dir, n)), exist_ok=True)
            staged.append((src, os.path.join(game_dir, n)))
    staged.append((os.path.join(work, "sa", "image", "image.bin"), os.path.join(out, "image.bin")))
    if launcher:
        staged.append((launcher, os.path.join(out, "ReLink.exe")))   # (the folder's small launcher; the game is bin\\relink-game.exe)
    for src, dst in staged:
        try:
            if os.path.exists(dst + ".new"):
                os.remove(dst + ".new")
            shutil.copy2(src, dst + ".new")
        except PermissionError:
            fail("Could not stage the new build at %s. Check that %s is readable and the staged file and output folder are writable, "
                 "close any program using that file, then retry. No installed files were replaced; the compiled source is still available."
                 % (dst + ".new", src))
    for src, dst in staged:
        try:
            os.replace(dst + ".new", dst)   # (linux: a running copy keeps its own file; windows: a running exe cannot be replaced)
        except PermissionError:
            fail("Could not replace %s. Close any running copy of ReLink and check that the file and folder are writable, then retry. "
                 "Staged replacements remain beside the installed files; the compiled source remains at %s." % (dst, src))
    # which of the mods' ExeFS patch files this game was built with (host/mods.c: the Mods tab says which wait for a build)
    patch_list = os.path.join(out, "exefs_patches.txt")
    if os.path.exists(built_list):
        shutil.copyfile(built_list, patch_list)
    elif os.path.exists(patch_list):
        os.remove(patch_list)
    if launcher:   # (a folder built before the launcher: its libraries left the folder for bin\; relink is the launcher now)
        stale = [] if LINUX else sorted(f for f in os.listdir(out) if f.endswith(".dll") and f.startswith(("av", "sw")))
        for n in BESIDE + stale + ["relink-game.map", "relink-game.exe"]:
            try:
                if os.path.isfile(os.path.join(out, n)):
                    os.remove(os.path.join(out, n))
            except OSError:
                pass
    place_ngx_runtime(out)
    icon = os.path.join(ROOT, "assets", "relink.png")
    if LINUX and os.path.exists(icon):   # (the window's icon: host/posix/display_sdl.c)
        copy_writable(icon, os.path.join(out, "relink.png"))   # (a second build overwrites the first's)
    seed_pipelines(out)
    ship_state_list(out)
    ship_compute_list(out)
    # (relink) the game's data from its own files (game_data), made beside the compile: waited for here, with the files' unpacking
    # it needed first. Only the unpacking stops the build; each data step only says when it was not made, as before
    error = data_job.wait(lambda bg: out_line("still making the game's data from its files"))
    if error:
        fail(error)
    language = os.path.join(out, "language.txt")   # (the same text as host/nn_applet.c writes)
    with open(language, "w", encoding="utf-8", newline="\n") as f:
        f.write("# The game's language. Change the line below to one of the codes listed here, save, and start the game again.\n\n%s\n\n" % a.language)
        f.writelines("# %-8s %s\n" % l for l in LANGUAGES)
    # (what the game's update offer reads, host/hos_update.c: which release these tools are, and where the builder that made the folder is)
    tag = ""
    for version_name in ("version.txt", "VERSION"):   # (VERSION: the AppImage, which has no version.txt)
        version = os.path.join(ROOT, version_name)
        if os.path.isfile(version):
            with open(version, encoding="utf-8") as f:
                tag = f.readline().strip()
            if tag:
                break
    if tag:
        with open(os.path.join(out, "relink_version.txt"), "w", encoding="utf-8", newline="\n") as f:
            f.write("version=%s\n" % tag)
            if os.environ.get("RELINK_BUILDER_EXE"):
                f.write("builder=%s\n" % os.environ["RELINK_BUILDER_EXE"])
                # (a builder run by its Python: builder is its pythonw.exe, and these the arguments before --update,
                # host/hos_update.c)
                if os.environ.get("RELINK_BUILDER_ARGS"):
                    f.write("builder_args=%s\n" % os.environ["RELINK_BUILDER_ARGS"])
    # (the game's code as read: written again by every build, so not left behind in the work folder. The translated code (sa\gen)
    # and the compiled objects stay: the next build skips the lift when nothing it reads changed and compiles only what
    # changed; the builder says how much stays and lets it go. Kept in a development checkout)
    if os.path.normcase(work) != os.path.normcase(os.path.abspath(os.path.join(ROOT, "work"))):
        shutil.rmtree(exefs, ignore_errors=True)
        # (players asked for the space back: the translated code and the compiled objects (4 GB and more) go too once the game is
        # ready, on Windows and Linux alike. The next update translates and compiles again, about as long as a first build.
        # RELINK_KEEP_BUILD_FILES=1 keeps them for quick updates, as before)
        if os.environ.get("RELINK_KEEP_BUILD_FILES", "0") in ("", "0"):
            # (relink, 17/11) the translated code kept compressed (~200 MB of the 1.6 GB): the next update that does not change
            # the translator skips the lift. RELINK_KEEP_LIFT=0: not kept, as before
            if os.environ.get("RELINK_KEEP_LIFT", "1") not in ("", "0"):
                t_keep = time.time()
                kept_lift = keep_lift(work, key)
                if kept_lift:
                    print("the translated code kept for the next update: %d MB in %s (%.1fs)" % (
                        kept_lift >> 20, os.path.join(work, LIFT_KEPT), time.time() - t_keep), flush=True)
            else:
                shutil.rmtree(os.path.join(work, LIFT_KEPT), ignore_errors=True)
            for sub in ("sa", "probe"):
                shutil.rmtree(os.path.join(work, sub), ignore_errors=True)
            kept = trim_object_cache(os.path.join(work, "objcache"))
            print("the build files in %s were deleted; %d MB of compiled objects kept for the next update (RELINK_KEEP_OBJECTS=0: "
                  "none; RELINK_KEEP_BUILD_FILES=1 keeps everything)" % (work, kept >> 20), flush=True)
    total_seconds = time.time() - STARTED
    previous = record_times(work, run_files, compile_seconds, total_seconds, modules=plan[1],
                            kind="update" if a.update else "build")
    print("the build took %s, compiled in %s%s" % (clock(total_seconds), clock(compile_seconds),
                                                    "" if previous is None else " (the last one %s)" % clock(previous)), flush=True)
    say("times", "%.0f" % total_seconds, "%.0f" % compile_seconds, "-1" if previous is None else "%.0f" % previous)
    # (after the times: they stay comparable from build to build, without a GPU's minutes that can be switched off)
    skipped = prepare_skipped(a)
    if skipped:
        not_prepared(skipped)
    else:
        prepare_shaders([os.path.join(game_dir, BESIDE[0]), "--prepare-shaders"], out)
    say("done", out)


def cli():
    # (an error nobody foresaw is said in the window, not as "The game files could not be read" or "something went wrong" with the reason
    # only in a console nobody sees: the traceback's last lines go to Show details, its last line to the message)
    with contextlib.ExitStack() as stack:
        try:
            for stream in (sys.stdout, sys.stderr):
                try:
                    stream.reconfigure(encoding="utf-8", errors="replace")   # (-I ignores PYTHONIOENCODING: a path's letters crashed a print)
                except (AttributeError, ValueError):
                    pass
            a = parse_args()
            stack.enter_context(build_log(a.log))
            main(a)
        except SystemExit as e:
            # (fail() exits with a number: it already said @@error. A library's SystemExit (toolchain.need) carries its message as
            # text, which would reach only stderr; the builder app does not show that, and said "The game files could not be read")
            if isinstance(e.code, str):
                say("error", e.code)
                sys.exit(1)
            raise
        except BaseException as e:
            import traceback
            print(traceback.format_exc(), flush=True)
            say("error", "The builder stopped on an error it did not expect: %s: %s. Please send the text under Show details to the "
                "ReLink issues page." % (type(e).__name__, str(e)[:300]))
            sys.exit(1)


if __name__ == "__main__":
    cli()
