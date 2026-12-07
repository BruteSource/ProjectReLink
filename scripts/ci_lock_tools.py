"""(relink) tools.lock's tools for one system unpacked where tools.lock says (toolchain/<name>, tools/<name>), each archive
checked by its size and SHA-256 before it is unpacked: what the Windows workflow builds the compiled shaders (glslang) and the
game's Rust (the mods' shader compiler, shaderc) with. Python only (zstandard for .tar.zst), no cargo: the same lines
builder/crates/build-tools reads.

    python -I scripts/ci_lock_tools.py <name> [<name> ...] [--system windows-x64] [--cache DIR] [--local DIR]

--local: a folder already holding archives under their published names (a mirror): read from there, not downloaded.
A line's URLs are tried in order; the first whose bytes match is taken."""
import argparse
import hashlib
import io
import os
import shutil
import sys
import tarfile
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def lines(system, names):
    out = []
    for raw in open(os.path.join(ROOT, "tools.lock"), encoding="utf-8"):
        w = raw.split()
        if len(w) >= 9 and w[0] == "tool" and w[1] in names and w[3] == system:
            out.append({"name": w[1], "version": w[2], "sha": w[4], "size": int(w[5]), "dest": w[6], "prefix": w[7],
                        "urls": w[8:]})
    return out


def fetch(line, cache, local):
    """The archive's bytes, checked"""
    for url in line["urls"]:
        name = url.rsplit("/", 1)[-1]
        for folder in (local, cache):
            p = os.path.join(folder, name) if folder else None
            if p and os.path.isfile(p):
                data = open(p, "rb").read()
                if len(data) == line["size"] and hashlib.sha256(data).hexdigest() == line["sha"]:
                    return name, data
        if local:
            continue
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "relink-ci"})
            data = urllib.request.urlopen(req, timeout=300).read()
        except OSError as e:
            print("%s: %s" % (url, e))
            continue
        if len(data) != line["size"] or hashlib.sha256(data).hexdigest() != line["sha"]:
            print("%s: not the bytes tools.lock names (%d bytes)" % (url, len(data)))
            continue
        if cache:
            os.makedirs(cache, exist_ok=True)
            with open(os.path.join(cache, name), "wb") as f:
                f.write(data)
        return name, data
    sys.exit("%s %s: no URL gave the bytes tools.lock names" % (line["name"], line["version"]))


def members(name, data):
    """(path, bytes or None for a folder) of the archive"""
    if name.endswith(".zip"):
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for m in z.infolist():
                yield m.filename, (None if m.is_dir() else z.read(m))
        return
    if name.endswith(".tar.zst"):
        import zstandard
        data = zstandard.ZstdDecompressor().decompressobj().decompress(data)
        mode = "r:"
    elif name.endswith(".tar.xz"):
        mode = "r:xz"
    elif name.endswith(".tar.gz"):
        mode = "r:gz"
    else:
        sys.exit("%s: not an archive kind tools.lock allows" % name)
    with tarfile.open(fileobj=io.BytesIO(data), mode=mode) as t:
        for m in t.getmembers():
            if m.isdir():
                yield m.name, None
            elif m.isfile():
                yield m.name, t.extractfile(m).read()


def unpack(line, name, data):
    dest = os.path.join(ROOT, *line["dest"].split("/"))
    prefix = "" if line["prefix"] == "-" else line["prefix"].strip("/") + "/"
    n = 0
    for path, body in members(name, data):
        path = path.replace("\\", "/")
        while path.startswith("./"):
            path = path[2:]
        if prefix:
            if not path.startswith(prefix):
                continue
            path = path[len(prefix):]
        parts = [p for p in path.split("/") if p]
        if not parts or body is None:
            continue
        if any(p == ".." for p in parts) or ":" in parts[0]:
            sys.exit("%s: a member outside its folder: %s" % (name, path))
        out = os.path.join(dest, *parts)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "wb") as f:
            f.write(body)
        n += 1
    return dest, n


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("names", nargs="+")
    p.add_argument("--system", default="windows-x64")
    p.add_argument("--cache")
    p.add_argument("--local")
    a = p.parse_args()
    found = lines(a.system, set(a.names))
    missing = set(a.names) - {x["name"] for x in found}
    if missing:
        sys.exit("tools.lock has no %s line for %s" % (a.system, ", ".join(sorted(missing))))
    cleared = set()
    for line in found:
        dest = os.path.join(ROOT, *line["dest"].split("/"))
        if dest not in cleared and os.path.isdir(dest):
            shutil.rmtree(dest)
        cleared.add(dest)
        name, data = fetch(line, a.cache, a.local)
        dest, n = unpack(line, name, data)
        print("%s %s: %d files into %s" % (line["name"], line["version"], n, os.path.relpath(dest, ROOT)))


if __name__ == "__main__":
    main()
