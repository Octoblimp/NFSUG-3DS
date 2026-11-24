#!/usr/bin/env python3
"""Checks the port's MAD decoder (`3DS Files/source/mad.c`) against ffmpeg's (TASKS.md #87).

Builds tools/src/mad_test.c with the host gcc, decodes a .mad with it and with ffmpeg
(`eamad`), and prints the PSNR of each plane over all frames, plus the worst frame. The
port follows the retail decoder in Speed.elf, not ffmpeg, so small rounding differences
are expected (IDCT, chroma motion rounding); a structural bug shows as PSNR far below 30 dB.

--bars prints the black bars the clip carries inside its frame: the rows at the top and
bottom that stay below Y=24 in every frame (the fixed crop in main.c's k_movieScreens).

usage: python tools/mad_check.py "PC Files/Movies/na_boot.mad" [--png 100] [--bars]
"""
import argparse
import math
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "3DS Files", "source")


def psnr(a, b):
    if len(a) != len(b):
        return float("nan")
    se = sum((x - y) * (x - y) for x, y in zip(a, b))
    if se == 0:
        return float("inf")
    return 10 * math.log10(255 * 255 / (se / len(a)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mad")
    ap.add_argument("--png", type=int, default=-1, help="also write frame N from both decoders")
    ap.add_argument("--keep", help="directory for the outputs (default: a temp dir)")
    ap.add_argument("--bars", action="store_true", help="measure the black bars inside the frame")
    a = ap.parse_args()
    gcc = shutil.which("gcc")
    ffmpeg = shutil.which("ffmpeg")
    if not gcc or not ffmpeg:
        sys.exit("needs gcc and ffmpeg on PATH")
    work = a.keep or tempfile.mkdtemp(prefix="madcheck_")
    os.makedirs(work, exist_ok=True)
    exe = os.path.join(work, "mad_test.exe")
    # The only host compiler here is devkitPro's msys2 gcc, which finds its own headers
    # only inside the msys2 login shell (the same workaround as NFSU2-3DS tools/hostbuild.py).
    def msys(path):
        path = os.path.abspath(path).replace("\\", "/")
        return "/" + path[0].lower() + path[2:] if path[1:2] == ":" else path
    script = os.path.join(work, "build.sh")
    with open(script, "w", newline="\n") as fh:
        fh.write("set -e\nexport TMPDIR=/tmp\ngcc -O2 -Wall -I '%s' '%s' '%s' -o '%s'\n" % (
            msys(SRC), msys(os.path.join(ROOT, "tools", "src", "mad_test.c")), msys(os.path.join(SRC, "mad.c")),
            msys(exe)))
    bash = os.path.join(os.path.dirname(gcc), "bash.exe")
    subprocess.check_call([bash, "-l", msys(script)])
    ours = os.path.join(work, "port.yuv")
    ref = os.path.join(work, "ffmpeg.yuv")
    out = subprocess.run([exe, a.mad, ours], capture_output=True, text=True)
    print(out.stdout.strip())
    if out.returncode:
        print(out.stderr)
    subprocess.check_call([ffmpeg, "-v", "error", "-y", "-i", a.mad, "-f", "rawvideo", "-pix_fmt", "yuv420p", ref])
    info = subprocess.run([ffmpeg, "-i", a.mad], capture_output=True, text=True).stderr
    size = None
    for tok in info.replace(",", " ").split():
        if "x" in tok and tok.split("x")[0].isdigit() and tok.split("x")[1].isdigit():
            size = tuple(int(v) for v in tok.split("x"))
            break
    w, h = size
    fs = w * h * 3 // 2
    A = open(ours, "rb").read()
    B = open(ref, "rb").read()
    print(f"port {len(A) // fs} frames, ffmpeg {len(B) // fs} frames")
    nf = min(len(A), len(B)) // fs
    worst = (float("inf"), -1)
    tot = [0.0, 0.0, 0.0]
    cnt = [0, 0, 0]
    planes = [(0, w * h), (w * h, w * h // 4), (w * h * 5 // 4, w * h // 4)]
    step = max(1, nf // 60)  # pure Python: sample frames
    for i in range(0, nf, step):
        fa = A[i * fs:(i + 1) * fs]
        fb = B[i * fs:(i + 1) * fs]
        for k, (o, n) in enumerate(planes):
            v = psnr(fa[o:o + n], fb[o:o + n])
            if v != float("inf"):
                tot[k] += v
                cnt[k] += 1
            if k == 0 and v < worst[0]:
                worst = (v, i)
    for k, name in enumerate("YUV"):
        print(f"{name}: mean PSNR {tot[k] / cnt[k]:.2f} dB" if cnt[k] else f"{name}: identical")
    print(f"worst Y frame {worst[1]}: {worst[0]:.2f} dB (sampled every {step} frames)")
    if a.bars:
        rowmax = [0] * h
        for i in range(nf):
            f = A[i * fs:i * fs + w * h]
            for y in range(h):
                rowmax[y] = max(rowmax[y], max(f[y * w:(y + 1) * w]))
        rows = [y for y in range(h) if rowmax[y] > 24]
        if rows:
            print(f"bars: top {rows[0]} rows, bottom {h - 1 - rows[-1]} rows")
    if a.png >= 0:
        for name, path in (("port", ours), ("ffmpeg", ref)):
            subprocess.check_call([ffmpeg, "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "yuv420p",
                                   "-s", f"{w}x{h}", "-i", path, "-vf", f"select=eq(n\\,{a.png})", "-frames:v",
                                   "1", os.path.join(work, f"{name}_{a.png}.png")])
        print("pngs in", work)
    return 0


if __name__ == "__main__":
    sys.exit(main())
