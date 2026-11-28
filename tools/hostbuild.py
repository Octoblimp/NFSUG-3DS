#!/usr/bin/env python3
"""Builds and runs every host self-test in tools/src/*_test.c against the real PC files (TASKS.md #35).

New for NFSUG-3DS (NFSU2-3DS's tools/hostbuild.py did this for its own parsers). Each test's
header comment holds its build command ("build (...):" up to "run:"). This tool reads that
command, compiles it into out/host/ and runs the test with the arguments in RUNS below. It then
prints one row per test: built, the exit code, the time taken and the test's last line of output.
The tests' own checks set their exit code, so a non-zero exit is a failure.

The gcc is devkitPro's msys2 gcc, run through its own login shell (it finds its headers only
there; the same as tools/carbuild_check.py), else `gcc` on PATH.

    python tools/hostbuild.py                 # build and run all
    python tools/hostbuild.py --only carsim_test,race_test
    python tools/hostbuild.py --no-run        # build only (a compile check of the shared sources)
    python tools/hostbuild.py --save <name>_autosave.ugd   # also runs rideinfo_test on that save
    python tools/hostbuild.py --list          # the tests, their sources and run arguments

These tests have no build line of their own: tools/eaxa_check.py builds and runs bnk_test and
eaxa_test, and both need ffmpeg as the reference.
"""
import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "tools", "src")
OUT = os.path.join(ROOT, "out", "host")
MSYS_BASH = r"C:\devkitPro\msys2\usr\bin\bash.exe"
PC = "PC Files"
TRACKB = PC + "/Tracks/TRACKB1001.lzc"

# The run arguments per test: the defaults, or a short run where the test's checks allow one
# (traffic_test 20 s). {out} is out/host.
# None: the test needs something this tool does not have (see the docstring).
RUNS = {
    "ai_test": [PC],  # its own checks need its default run (race 1001, the lap)
    "carbuild_test": [PC, "{out}/carbuild_FE_SKYLINE"],
    "carsim_test": [PC],
    "collision_test": [PC],
    "collision_world_test": [PC],
    "cvc_test": [PC],
    "drivecam_test": [],
    "mad_test": [PC + "/Movies/na_boot.mad", "{out}/na_boot.yuv"],
    "opponents_test": [PC, "0", "3", "1"],
    "race_test": [TRACKB, "2", "0"],
    "rideinfo_test": None,  # a PC save: --save
    "topology_test": [TRACKB],
    "trackpath_test": [TRACKB],
    "trackroute_test": [TRACKB],
    "traffic_test": [PC, "1001", "20"],
}
TIMEOUT = 600


def posix(p):
    p = os.path.abspath(p).replace("\\", "/")
    return "/" + p[0].lower() + p[2:] if len(p) > 1 and p[1] == ":" else p


def build_command(path):
    """The gcc argument list from the test's header ("build ...:" to "run:"), or None."""
    lines, on = [], False
    for ln in open(path, encoding="utf-8", errors="replace"):
        s = ln.strip()
        if not on and re.match(r"^\*\s+build\b.*:\s*$", s):
            on = True
            continue
        if on:
            if re.match(r"^\*\s+run:", s) or s.startswith("*/"):
                break
            lines.append(s.lstrip("*").strip().rstrip("\\").strip())
    if not lines:
        return None
    args = shlex.split(" ".join(lines))
    if not args or args[0] != "gcc":
        return None
    return args[1:]


def tests():
    out = {}
    for name in sorted(os.listdir(SRC)):
        if name.endswith("_test.c"):
            out[name[:-2]] = build_command(os.path.join(SRC, name))
    return out


def compile_test(name, args, gcc):
    exe = os.path.join(OUT, name + ".exe")
    a = list(args)
    if "-o" in a:
        a[a.index("-o") + 1] = posix(exe) if gcc is None else exe
    else:
        a += ["-o", posix(exe) if gcc is None else exe]
    if gcc is None:
        cmd = "cd %s && gcc %s" % (shlex.quote(posix(ROOT)), " ".join(shlex.quote(x) for x in a))
        r = subprocess.run([MSYS_BASH, "-lc", cmd], capture_output=True, text=True)
    else:
        r = subprocess.run([gcc] + a, cwd=ROOT, capture_output=True, text=True)
    return r.returncode == 0 and os.path.isfile(exe), (r.stdout + r.stderr).strip(), exe


def last_line(text):
    lines = [x for x in text.strip().splitlines() if x.strip()]
    return lines[-1].strip() if lines else ""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--only", help="comma-separated test names")
    ap.add_argument("--no-run", action="store_true")
    ap.add_argument("--save", help="a PC save for rideinfo_test")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("-v", action="store_true", help="print each test's whole output")
    a = ap.parse_args()

    found = tests()
    if a.only:
        want = [x.strip() for x in a.only.split(",") if x.strip()]
        unknown = [x for x in want if x not in found]
        if unknown:
            sys.exit("no such test: " + ", ".join(unknown))
        found = {k: found[k] for k in want}
    if a.list:
        for k, v in found.items():
            srcs = [x for x in (v or []) if x.endswith(".c")]
            print("%-22s %s" % (k, "no build line" if v is None else " ".join(srcs)))
            print("%-22s run: %s" % ("", RUNS.get(k)))
        return 0

    gcc = None if os.path.isfile(MSYS_BASH) else shutil.which("gcc")
    if gcc is None and not os.path.isfile(MSYS_BASH):
        sys.exit("no gcc: install devkitPro's msys2 gcc or put gcc on PATH")
    os.makedirs(OUT, exist_ok=True)
    rows, failed = [], 0
    for name, args in found.items():
        if args is None:
            rows.append((name, "-", "-", "-", "no build line (tools/eaxa_check.py builds it)"))
            continue
        ok, log, exe = compile_test(name, args, gcc)
        if not ok:
            failed += 1
            rows.append((name, "FAIL", "-", "-", last_line(log)))
            if a.v:
                print(log)
            continue
        run = RUNS.get(name, [])
        if name == "rideinfo_test" and a.save:
            run = [PC, a.save]
        if a.no_run or run is None:
            rows.append((name, "ok", "-", "-", "not run" + ("" if a.no_run else " (needs --save)")))
            continue
        run = [x.replace("{out}", OUT) for x in run]
        for x in run:  # an output directory argument
            if x.startswith(OUT) and "." not in os.path.basename(x):
                os.makedirs(x, exist_ok=True)
        t = time.time()
        try:
            r = subprocess.run([exe] + run, cwd=ROOT, capture_output=True, text=True,
                               errors="replace", timeout=TIMEOUT)
            code, text = r.returncode, r.stdout + r.stderr
        except subprocess.TimeoutExpired:
            code, text = "timeout", ""
        if code != 0:
            failed += 1
        if a.v:
            print("==== %s\n%s" % (name, text))
        rows.append((name, "ok", str(code), "%.1f" % (time.time() - t), last_line(text)[:90]))

    print("%-22s %-5s %-7s %-6s %s" % ("test", "build", "exit", "s", "last line"))
    for r in rows:
        print("%-22s %-5s %-7s %-6s %s" % r)
    print("%d of %d failed" % (failed, len(rows)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
