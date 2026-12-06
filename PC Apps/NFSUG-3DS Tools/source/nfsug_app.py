#!/usr/bin/env python3
"""
The NFSUG-3DS PC app's one entry point (TASKS.md #9), as Python or as the exes
tools/build_apps.py makes (no Python needed for those). Copied from NFSU2-3DS
tools/nfsu2_app.py.

  nfsug-3ds setup [stage.py's options]      the game data, in the console
  nfsug-3ds mods --mod <folder> [options]   pack a PC mod, in the console
  nfsug-3ds gui setup                       the Data Setup window
  nfsug-3ds gui mods                        the Mod Packer window

The built folder has three programs over one shared _internal folder:
"NFSUG-3DS Data Setup" and "NFSUG-3DS Mod Packer" open their window (no
console), and nfsug-3ds is the command line above. Without the exes, the same
from Python on any system: `python tools/nfsug_app.py setup --pc ...`, or the
windows through tools/nfsug_setup.pyw and tools/nfsug_mods.pyw.

`nfsug-3ds [-u] <script>.py args` runs one of the bundled packers the way
python.exe would; stage.py starts its packers like that, so a frozen app needs
no Python beside it.
"""
import multiprocessing
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WINDOWS = {"mods": "mods", "mod": "mods", "setup": "setup"}


def tools_dir():
    if getattr(sys, "frozen", False):
        return os.path.join(sys._MEIPASS, "tools")
    return HERE


def run_script(path, args):
    """A packer run as its own __main__, the way `python path args` would. run_module (not
    run_path) gives __main__ a real module name, so a packer's worker processes can re-import it."""
    import runpy
    d = os.path.dirname(os.path.abspath(path))
    stem = os.path.splitext(os.path.basename(path))[0]
    sys.path[:0] = [d, os.path.join(tools_dir(), "eagl")]
    sys.argv = [path] + list(args)
    runpy.run_module(stem, run_name="__main__", alter_sys=True)
    return 0


def gui(mode):
    sys.path.insert(0, tools_dir())
    import nfsug_gui
    nfsug_gui.main(mode)
    return 0


def usage(code):
    prog = os.path.splitext(os.path.basename(sys.argv[0]))[0]
    print(__doc__.replace("nfsug-3ds ", prog + " ", 4).strip())
    return code


def main(argv):
    # The bundled vgmstream-cli / dspenc / ffmpeg ahead of anything installed, for this process
    # and every packer it starts (tools/toolbin.py).
    sys.path.insert(0, tools_dir())
    import toolbin
    os.environ["PATH"] = toolbin.path_with_bins(os.environ.get("PATH", ""))
    # Line by line even into a file or a pipe (`nfsug-3ds setup > log.txt`). stage.py reads a
    # packer's output as UTF-8 and says so in PYTHONIOENCODING, which a frozen exe does not apply
    # by itself: without this, a path with letters outside the ANSI code page (a Cyrillic user
    # folder) would stop a packer at its first print.
    utf8 = os.environ.get("PYTHONIOENCODING", "").lower().replace("-", "").startswith("utf8")
    for f in (sys.stdout, sys.stderr):
        try:
            if utf8:
                f.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)
            else:
                f.reconfigure(line_buffering=True)
        except Exception:
            pass
    exe = os.path.splitext(os.path.basename(sys.executable if getattr(sys, "frozen", False)
                                            else sys.argv[0]))[0].lower()
    if getattr(sys, "frozen", False) and not argv:
        if "mod" in exe:
            return gui("mods")
        if "setup" in exe:
            return gui("setup")
    a = list(argv)
    if a and a[0] == "-u":                      # as python.exe takes it
        a = a[1:]
    if a and a[0].lower().endswith(".py"):
        return run_script(a[0], a[1:])
    if not a or a[0] in ("-h", "--help", "help"):
        return usage(0 if a else 2)
    cmd, rest = a[0].lower(), a[1:]
    if cmd == "gui":
        return gui(WINDOWS.get((rest or ["setup"])[0].lower(), "setup"))
    if cmd in ("setup", "mods", "mod"):
        import stage
        if cmd != "setup":
            if "--mod" not in rest and rest and not rest[0].startswith("-"):
                rest = ["--mod"] + rest         # `nfsug-3ds mods <folder>`
            if "--mod" not in rest:
                print("mods: name the mod's folder: %s mods --mod <folder> --pc <PC game folder>" % exe)
                return 2
        return stage.main(rest)
    print("unknown command: %s" % a[0])
    return usage(2)


if __name__ == "__main__":
    # A process-pool worker of a frozen packer starts here: let it run.
    multiprocessing.freeze_support()
    sys.exit(main(sys.argv[1:]))
