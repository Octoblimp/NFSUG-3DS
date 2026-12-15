#!/usr/bin/env python3
"""
Builds the NFSUG-3DS PC app (TASKS.md #9) into one folder that needs no Python: PyInstaller
(pip install pyinstaller) over tools/nfsug_app.py. Copied from NFSU2-3DS tools/build_apps.py,
cut down to what UG1's packers use: numpy, capstone (abk3ds.py lifts the sound banks' x86),
dspenc and vgmstream-cli (no ffmpeg, tex3ds or unicorn).

    python tools/build_apps.py [--out "<folder>"] [--zip]

The folder (default: <repo>/PC Apps/NFSUG-3DS Tools):

    NFSUG-3DS Data Setup(.exe)   the Data Setup window
    NFSUG-3DS Mod Packer(.exe)   the Mod Packer window
    nfsug-3ds(.exe)              the command line (`nfsug-3ds --help`); the windows run the
                                 packers through it too
    bin/                         dspenc and vgmstream-cli (Windows), with their licences
    _internal/                   Python, numpy, and _internal/tools: the packers' own sources
    source/                      the .py files it is all built from, and this script
    README.txt

The packers stay real .py files under _internal/tools rather than inside the archive: stage.py
fingerprints them (a changed packer redoes its step) and runs them by path. The exes' icons
are the project's own, drawn by tools/make_app_icons.py into tools/app_icons (as NFSU2-3DS's);
nothing from the PC game goes into the app.
"""
import argparse
import ast
import os
import shutil
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import toolbin  # noqa: E402

NAMES = {"cli": "nfsug-3ds", "setup": "NFSUG-3DS Data Setup", "mods": "NFSUG-3DS Mod Packer"}
DEFAULT_OUT = os.path.join(ROOT, "PC Apps", "NFSUG-3DS Tools")
# The apps and every packer stage.py runs; their tools/ imports are followed from these.
ENTRY = ["nfsug_app.py", "nfsug_gui.py", "nfsug_setup.pyw", "nfsug_mods.pyw", "stage.py",
         "toolbin.py", "mod_overlay.py",
         "scene_pack.py", "lightmat_pack.py", "nis_pack.py", "crowd_pack.py", "particle_pack.py",
         "track_pack.py", "worldobj_pack.py", "smoke_pack.py", "abk3ds.py"]
SEARCH = [TOOLS, os.path.join(TOOLS, "eagl")]
# abk3ds.py imports capstone inside a function: named here so the bundle never goes without it.
THIRD_PARTY = ["numpy", "capstone", "capstone.x86", "tkinter", "concurrent.futures", "multiprocessing"]
SOURCE_EXTRA = ["build_apps.py", "make_app_icons.py", "src/dspenc.c"]
ICONS = os.path.join(TOOLS, "app_icons")


def local_imports(path):
    """The tools/ (and tools/eagl/) modules a file imports, as file paths."""
    try:
        tree = ast.parse(open(path, encoding="utf-8").read(), path)
    except (SyntaxError, UnicodeDecodeError):
        return []
    names = set()
    for n in ast.walk(tree):
        if isinstance(n, ast.Import):
            names.update(a.name.split(".")[0] for a in n.names)
        elif isinstance(n, ast.ImportFrom) and n.module and not n.level:
            names.add(n.module.split(".")[0])
    out = []
    for m in names:
        for d in SEARCH:
            p = os.path.join(d, m + ".py")
            if os.path.isfile(p):
                out.append(p)
                break
    return out


def tool_files():
    todo = [os.path.join(TOOLS, f) for f in ENTRY]
    seen = set()
    while todo:
        f = todo.pop()
        if f in seen or not os.path.isfile(f):
            continue
        seen.add(f)
        todo.extend(local_imports(f))
    return sorted(seen)


def spec_text(icons, mods):
    app = os.path.join(TOOLS, "nfsug_app.py")
    exes = []
    for key, console in (("cli", True), ("setup", False), ("mods", False)):
        exes.append("""EXE(pyz, a.scripts, [], exclude_binaries=True, name=%r, console=%s,
    icon=%r, upx=False, debug=False, strip=False)""" % (NAMES[key], console, icons.get(key) or "NONE"))
    return """# Written by tools/build_apps.py; not kept.
LOCAL = set(%r)
a = Analysis([%r], pathex=[%r, %r], binaries=[], datas=[],
             hiddenimports=%r + sorted(LOCAL),
             excludes=["matplotlib", "scipy", "pytest", "IPython", "PIL", "pygame", "setuptools", "pkg_resources"], noarchive=False)
# The tools' own modules load from _internal/tools (copied there after the build), never from
# the archive: drop them from it.
a.pure = [t for t in a.pure if t[0] not in LOCAL]
pyz = PYZ(a.pure)
exes = [%s]
coll = COLLECT(*exes, a.binaries, a.datas, strip=False, upx=False, name="app")
""" % (sorted(mods), app, TOOLS, os.path.join(TOOLS, "eagl"), THIRD_PARTY, ",\n    ".join(exes))


def copy_bins(dst):
    """bin/: dspenc and vgmstream-cli (with its DLLs), where toolbin.py looks beside a frozen app."""
    b = os.path.join(dst, "bin")
    os.makedirs(b, exist_ok=True)
    dsp = toolbin.find("dspenc")
    if not os.path.isfile(dsp):
        raise SystemExit("dspenc.exe not found (tools/bin)")
    shutil.copy2(dsp, os.path.join(b, os.path.basename(dsp)))
    src = os.path.join(TOOLS, "src", "dspenc.c")
    if os.path.isfile(src):
        shutil.copy2(src, os.path.join(b, "dspenc.c"))
    vg = toolbin.find("vgmstream-cli")
    if not os.path.isfile(vg):
        raise SystemExit("vgmstream-cli.exe not found (tools/bin/vgmstream)")
    shutil.copytree(os.path.dirname(vg), os.path.join(b, "vgmstream"), dirs_exist_ok=True)


README = """NFSUG-3DS PC apps
=================

Two programs that make the files the 3DS port of Need for Speed Underground
reads, from your own PC copy of the game. Nothing else needs installing.

Quick start:

  1. Put the 3DS's SD card in the PC.
  2. Run "NFSUG-3DS Data Setup". For the PC game, pick the folder Speed.exe
     is in. For the data folder, pick <SD>/NFSUG (for the .3dsx build:
     <SD>/3ds/NFSUG).
  3. Click "Set up / update" and wait for it to finish (a few minutes the
     first time, about 2.2 GB).
  4. Install NFSUG-3DS.cia on the 3DS and start the game.

Settings (the data folder, mods, the frame lock, the debug log) go in
nfsug_config.txt; README.md in the project lists them.

  NFSUG-3DS Data Setup   Makes the game data folder from the PC game's folder
                         (the one Speed.exe is in). Copy the folder it makes
                         to the 3DS's SD card as /NFSUG (the CIA) or
                         /3ds/NFSUG (the .3dsx). The first run takes a few
                         minutes; later runs only redo what changed ("Check
                         what is out of date" says what that is, changing
                         nothing). Your PC saves and mods (SAVE, scripts) are
                         never copied. If anything fails, the end of the log
                         lists it. nfsug_setup.json in the data folder records
                         what was packed; leave it there.

  NFSUG-3DS Mod Packer   Turns a PC mod (a folder laid out like the game's,
                         e.g. <mod>/CARS/SKYLINE/TEXTURES.BIN) into a 3DS mod
                         in <game data>/mods/<name>; the game lays it over the
                         stock files. Run Data Setup first. Every mod in mods/
                         loads, in name order; a Mods=a,b line in
                         nfsug_config.txt picks which (Mods=off: none).

Command line -- the same work without a window:

  nfsug-3ds setup --pc "<PC game folder>" --gamedir "<SD>/NFSUG"
  nfsug-3ds setup --pc "<PC game folder>" --gamedir "<SD>/NFSUG" --list
  nfsug-3ds setup --pc "<PC game folder>" --gamedir "<SD>/NFSUG" --prune
  nfsug-3ds mods --mod "<mod folder>" --pc "<PC game folder>" --gamedir "<SD>/NFSUG"
  nfsug-3ds gui setup        (or: gui mods) opens a window from the command line
  nfsug-3ds setup --help     every option

bin/ holds the outside programs the sound packer uses: dspenc (the 3DS's
ADPCM) and vgmstream-cli (EA audio), with their licences. source/ holds the
Python the app is built from (the project's tools/ folder): with Python 3.10+
and `pip install numpy capstone`, `python nfsug_app.py setup ...` does the
same (dspenc and vgmstream-cli on PATH; dspenc builds from source/src/dspenc.c).
--prune deletes only inside the folders Data Setup writes, never SAVE or mods.
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--zip", action="store_true", help="also zip the folder beside it")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    files = tool_files()
    mods = sorted(set(os.path.splitext(os.path.basename(f))[0] for f in files))
    work = tempfile.mkdtemp(prefix="nfsug_build_")
    icons = {k: os.path.join(ICONS, k + ".ico") for k in NAMES}
    icons = {k: p for k, p in icons.items() if os.path.isfile(p)}
    spec = os.path.join(work, "nfsug_apps.spec")
    with open(spec, "w", encoding="utf-8") as fh:
        fh.write(spec_text(icons, mods))
    print("build_apps: %d tool file(s); PyInstaller in %s" % (len(files), work), flush=True)
    r = subprocess.run([sys.executable, "-m", "PyInstaller", "--noconfirm", "--clean", "--log-level", "WARN",
                        "--distpath", os.path.join(work, "dist"), "--workpath", os.path.join(work, "build"),
                        spec], cwd=work)
    if r.returncode != 0:
        raise SystemExit("PyInstaller failed (%d)" % r.returncode)
    built = os.path.join(work, "dist", "app")
    old = out + ".old"
    shutil.rmtree(old, ignore_errors=True)
    if os.path.isdir(out):
        try:
            os.rename(out, old)
        except OSError as e:
            raise SystemExit("cannot replace %s (%s): close the app, and any console in that "
                             "folder, then build again" % (out, e))
    shutil.copytree(built, out)
    shutil.rmtree(old, ignore_errors=True)
    td = os.path.join(out, "_internal", "tools")
    src = os.path.join(out, "source")
    for f in files + [os.path.join(TOOLS, x) for x in SOURCE_EXTRA]:
        rel = os.path.relpath(f, TOOLS)
        for base in ((td, src) if f in files else (src,)):
            os.makedirs(os.path.dirname(os.path.join(base, rel)), exist_ok=True)
            shutil.copy2(f, os.path.join(base, rel))
    if os.path.isdir(ICONS):
        shutil.copytree(ICONS, os.path.join(src, "app_icons"), dirs_exist_ok=True)
    if os.name == "nt":
        copy_bins(out)
    with open(os.path.join(out, "README.txt"), "w", encoding="utf-8") as fh:
        fh.write(README)
    shutil.rmtree(work, ignore_errors=True)
    size = sum(os.path.getsize(os.path.join(dp, f)) for dp, _d, fs in os.walk(out) for f in fs)
    print("build_apps: %s (%.0f MB)" % (out, size / 1e6))
    if a.zip:
        z = shutil.make_archive(out + ("-win64" if os.name == "nt" else "-" + sys.platform), "zip",
                                os.path.dirname(out), os.path.basename(out))
        print("build_apps: %s (%.0f MB)" % (z, os.path.getsize(z) / 1e6))
    return 0


if __name__ == "__main__":
    sys.exit(main())
