#!/usr/bin/env python3
"""Checks the port's EA-XA v2 decoder (`3DS Files/source/eaxa.c`) against ffmpeg (TASKS.md #31).

Builds tools/src/eaxa_test.c with the host gcc, decodes the sound of an EA chunk file (.mad
movie, .ast stream) with it and with ffmpeg (adpcm_ea_r2), and compares the s16le output:
sample count, the number of samples that differ, the largest difference and the SNR.

usage: python tools/eaxa_check.py "PC Files/Movies/PSA.mad" [--first-stream] [--keep DIR]
       python tools/eaxa_check.py --bnk "PC Files/Sound/GLOBAL/FE_COMMON_MB.abk"
--first-stream stops at the second SCHl (ffmpeg reads only the first stream of an .ast).
--bnk checks an .abk's BNKl sounds (tools/src/bnk_test.c, the reader fesound.c uses) against
vgmstream (tools/bin/vgmstream), sound by sound; ffmpeg does not read BNK banks.
"""
import argparse
import array
import math
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "3DS Files", "source")


def msys(path):
    path = os.path.abspath(path).replace("\\", "/")
    return "/" + path[0].lower() + path[2:] if path[1:2] == ":" else path


def build(work, test, gcc):
    exe = os.path.join(work, test + ".exe")
    script = os.path.join(work, "build_%s.sh" % test)
    # devkitPro's msys2 gcc finds its headers only inside the msys2 login shell (as mad_check.py).
    with open(script, "w", newline="\n") as fh:
        fh.write("set -e\nexport TMPDIR=/tmp\ngcc -O2 -Wall -Wextra -I '%s' '%s' '%s' -o '%s'\n" % (
            msys(SRC), msys(os.path.join(ROOT, "tools", "src", test + ".c")), msys(os.path.join(SRC, "eaxa.c")),
            msys(exe)))
    subprocess.check_call([os.path.join(os.path.dirname(gcc), "bash.exe"), "-l", msys(script)])
    return exe


def wav_samples(path):
    d = open(path, "rb").read()
    i = 12
    while i + 8 <= len(d):
        tag, n = d[i:i + 4], int.from_bytes(d[i + 4:i + 8], "little")
        if tag == b"data":
            return array.array("h", d[i + 8:i + 8 + n])
        i += 8 + n + (n & 1)
    return array.array("h")


def check_bnk(a, gcc, work):
    exe = build(work, "bnk_test", gcc)
    out = subprocess.run([exe, a.file, work], capture_output=True, text=True)
    print(out.stdout.strip())
    vgm = os.path.join(ROOT, "tools", "bin", "vgmstream", "vgmstream-cli.exe")
    entries = [int(l.split()[1].rstrip(":")) for l in out.stdout.splitlines()
               if l.startswith("entry") and "empty" not in l]
    bad = 0
    # vgmstream numbers the bank's sounds 1.. in entry order, skipping empty entries.
    for s, e in enumerate(entries, 1):
        wav = os.path.join(work, "vgm_%d.wav" % s)
        subprocess.check_call([vgm, "-s", str(s), "-o", wav, a.file], stdout=subprocess.DEVNULL)
        A = array.array("h", open(os.path.join(work, "entry_%d.raw" % e), "rb").read())
        B = wav_samples(wav)
        diff = sum(1 for x, y in zip(A, B) if x != y)
        ok = not diff and len(A) == len(B)
        bad += not ok
        print(f"entry {e} vs vgmstream sound {s}: {len(A)} / {len(B)} samples, "
              + ("bit-exact" if ok else f"{diff} differ"))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("file")
    ap.add_argument("--first-stream", action="store_true")
    ap.add_argument("--bnk", action="store_true")
    ap.add_argument("--keep", help="directory for the outputs (default: a temp dir)")
    a = ap.parse_args()
    gcc = shutil.which("gcc")
    ffmpeg = shutil.which("ffmpeg")
    if not gcc or not ffmpeg:
        sys.exit("needs gcc and ffmpeg on PATH")
    work = a.keep or tempfile.mkdtemp(prefix="eaxacheck_")
    os.makedirs(work, exist_ok=True)
    if a.bnk:
        return check_bnk(a, gcc, work)
    exe = build(work, "eaxa_test", gcc)
    ours = os.path.join(work, "port.raw")
    ref = os.path.join(work, "ffmpeg.raw")
    cmd = [exe, a.file, ours] + (["--first-stream"] if a.first_stream else [])
    out = subprocess.run(cmd, capture_output=True, text=True)
    print(out.stdout.strip())
    if out.returncode:
        print(out.stderr.strip() or f"eaxa_test exit {out.returncode}")
    subprocess.check_call([ffmpeg, "-v", "error", "-y", "-i", a.file, "-map", "0:a:0", "-f", "s16le",
                           "-acodec", "pcm_s16le", ref])
    A = array.array("h", open(ours, "rb").read())
    B = array.array("h", open(ref, "rb").read())
    print(f"port {len(A)} values, ffmpeg {len(B)} values")
    n = min(len(A), len(B))
    diff = 0
    worst = (0, -1)
    sig = noise = 0
    for i in range(n):
        d = A[i] - B[i]
        if d:
            diff += 1
            if abs(d) > worst[0]:
                worst = (abs(d), i)
        sig += B[i] * B[i]
        noise += d * d
    if not diff:
        print("bit-exact over the common length")
    else:
        snr = 10 * math.log10(sig / noise) if noise and sig else float("inf")
        print(f"{diff} values differ, largest {worst[0]} at value {worst[1]}, SNR {snr:.1f} dB")
    return 0 if not diff and len(A) == len(B) else 1


if __name__ == "__main__":
    sys.exit(main())
