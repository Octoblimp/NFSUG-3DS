#!/usr/bin/env python3
"""Checks that 3DS Files/source/carbuild.c and tools/car_pack.py build the same car (TASKS.md #93).

New for NFSUG-3DS. Compiles carbuild.c on the host with tools/src/carbuild_test.c (gcc with
-ffp-contract=off, so that no multiply-add fuses where the 3DS build would not), runs it and
car_pack.build_car for a preset, and compares the six outputs byte for byte. On a difference it
names the first differing byte and, for an .nfsc, the part of the file it is in.

The gcc is $CARBUILD_GCC, else devkitPro's msys2 gcc run through its own bash (the msys2 gcc
needs its own environment for its headers), else `gcc` on PATH.

    python tools/carbuild_check.py [--pc "PC Files"] [--preset FE_SKYLINE] [--max-texture 128]
    python tools/carbuild_check.py --save <name>_autosave.ugd [--car career|car0..car19]

--save builds a car config from a PC save instead (FECarConfig::BuildRide; carparts.save_configs).
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import car_pack  # noqa: E402
import scene_pack as sp  # noqa: E402

SOURCES = ["tools/src/carbuild_test.c", "3DS Files/source/carbuild.c", "3DS Files/source/carparts.c",
           "3DS Files/source/texpack.c", "3DS Files/source/jdlz.c", "3DS Files/source/cardamage.c"]
MSYS_BASH = r"C:\devkitPro\msys2\usr\bin\bash.exe"


def posix(p):
    p = os.path.abspath(p).replace("\\", "/")
    return "/" + p[0].lower() + p[2:] if len(p) > 1 and p[1] == ":" else p


def compile_test(exe):
    flags = ["-O2", "-Wall", "-ffp-contract=off", "-Itools/src/host", "-I3DS Files/source"]
    gcc = os.environ.get("CARBUILD_GCC")
    if not gcc and os.path.isfile(MSYS_BASH):
        cmd = "cd '%s' && gcc %s %s -lm -o '%s'" % (posix(ROOT), " ".join("'%s'" % f for f in flags),
                                                     " ".join("'%s'" % s for s in SOURCES), posix(exe))
        return subprocess.run([MSYS_BASH, "-lc", cmd]).returncode == 0
    gcc = gcc or shutil.which("gcc")
    if not gcc:
        print("no gcc: set CARBUILD_GCC")
        return False
    return subprocess.run([gcc] + flags + SOURCES + ["-lm", "-o", exe], cwd=ROOT).returncode == 0


def nfsc_region(b, off):
    """Which part of an .nfsc `off` is in."""
    if len(b) < 0x40 or b[:4] != b"NFSC":
        return "?"
    nt, nb, nv, ni = struct.unpack_from("<4I", b, 8)
    tex_off = struct.unpack_from("<I", b, 0x30)[0]
    edges = [(0x40, "header"), (0x40 + 16 * nt, "texture entry %d" % ((off - 0x40) // 16)),
             (0x40 + 16 * nt + 16 * nb, "batch %d" % ((off - 0x40 - 16 * nt) // 16)),
             (0x40 + 16 * nt + 16 * nb + 32 * nv,
              "vertex %d float %d" % divmod((off - 0x40 - 16 * nt - 16 * nb) // 4, 8)),
             (tex_off, "indices"), (len(b), "texture pixels +0x%x" % (off - tex_off))]
    for end, what in edges:
        if off < end:
            return what
    return "past the end"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--pc", default=sp.PC)
    ap.add_argument("--preset", default="FE_SKYLINE")
    ap.add_argument("--max-texture", type=int, default=128)
    ap.add_argument("--save", help="a PC .ugd: build one of its car configs instead of a preset")
    ap.add_argument("--car", default="career", help="with --save: career or car0..car19")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    config = None
    if a.save:
        configs = dict(car_pack.cp.save_configs(open(a.save, "rb").read()))
        if a.car not in configs:
            print("%s has no %s (it has %s)" % (a.save, a.car, ", ".join(configs)))
            return 1
        config = configs[a.car]
        a.preset = a.car.upper()
    tmp = tempfile.mkdtemp(prefix="carbuild_check_")
    try:
        exe = os.path.join(tmp, "carbuild_test.exe")
        if not compile_test(exe):
            print("carbuild_test did not compile")
            return 1
        args = [exe, os.path.abspath(a.pc), tmp, a.preset, str(a.max_texture)]
        if config is not None:
            cfg_path = os.path.join(tmp, "config.bin")
            open(cfg_path, "wb").write(config)
            args.append(cfg_path)
        r = subprocess.run(args, capture_output=True, text=True)
        if a.verbose:
            print(r.stdout + r.stderr)
        if r.returncode:
            print("carbuild_test failed:\n" + r.stdout + r.stderr)
            return 1
        py = car_pack.build_car(a.pc, a.preset, a.max_texture, print if a.verbose else (lambda *x: None),
                                config=config)
        bad = 0
        for fn in ("%s.NFSC", "%s_WHEEL.NFSC", "%s_SHADOW.NFSC", "%s_NEON.NFSC", "%s.FLR", "%s.WHL"):
            fn %= a.preset
            path = os.path.join(tmp, fn)
            c = open(path, "rb").read() if os.path.isfile(path) else None
            p = py.get(fn)
            if c == p:
                print("same     %s (%s)" % (fn, "%d bytes" % len(c) if c is not None else "neither writes it"))
                continue
            bad += 1
            if c is None or p is None:
                print("DIFFERS  %s: only %s writes it" % (fn, "car_pack.py" if c is None else "carbuild.c"))
                continue
            n = min(len(c), len(p))
            i = next((k for k in range(n) if c[k] != p[k]), n)
            ndiff = sum(1 for k in range(n) if c[k] != p[k])
            where = nfsc_region(c, i) if fn.endswith(".NFSC") else "+0x%x" % i
            print("DIFFERS  %s: carbuild.c %d bytes, car_pack.py %d; first at 0x%x (%s), %d bytes differ"
                  % (fn, len(c), len(p), i, where, ndiff + abs(len(c) - len(p))))
        return 1 if bad else 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
