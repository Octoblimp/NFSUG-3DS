#!/usr/bin/env python3
"""Packs UG1's race intro / ending NIS scenes into GLOBAL/NIS.BIN for the 3DS (TASKS.md #104).

Retail (SpeedPS.elf):
  - The scenes are the track streams' special sections W1..W38 (2301..2338); every region stream
    (STREAML1RA/RB/RC...) holds the same ones. LoadNis 0x80086744 streams in 0x8fc (W0, the NIS
    textures) and the scene's section.
  - A scene section: one 0x00034035 NisScene header (LoaderNisSceneData 0x80086304), 1..5
    0x80134000 crowd characters, and 0x00E34010 EAGL anim banks (LoaderEAGLAnimations 0x80087fe4)
    with the camera cuts' and the cars' channels.
  - Header (+0 the description pointer once loaded, +4 the section, +8 camera count,
    +0xC[5] camera skeleton hashes, +0x20[5] / +0x34[5] / +0x48[5] each camera's t / q / s anim
    hash, +0x5C cars animate, +0x60 ending scene, +0x64 NIS end frame, +0x68 GO frame,
    +0x6C cars-done frame (30 a second), +0x70, +0x74 / +0x78 (EndingNisCameraCoordinator
    0x8008b790: +0x24 / +0x20 in seconds; Update 0x8008b9cc replays the cuts from +0x78 once they
    end), +0x7C description).
  - CreateCameraAnimationControllers 0x80086eb8: one CAnimCtrl per camera from its t / q / s
    anims, played one after another by AnimationControllerCameraMover (0x8009cfc4) at 30 frames a
    second (CAnimCtrl +0x5C = 1.0, r13-0x764c = 30).
  - CreateCarAnimationControllers 0x80087260: car_name_hash_t / _q per grid position ("ZPM_Car<n>"),
    two controllers at half speed (0.5: 15 frames a second), the second 1 s ahead.
  - The NisSceneMapper (0x00034036 in GLOBAL/INGAMEB.BUN, LoaderNisSceneMapperData 0x8008612c):
    12 counts, 12 list pointers (fixed up at load), then the lists of sections. LoadIntroNis
    0x80086890 picks a list by the race's car count and the player's grid position, LoadEndingNis
    0x80086cd4 lists 10 (win) / 11 (loss).

Each anim is sampled here at its whole frames with the EAGL evaluator (tools/eagl, from
NFSU2-3DS), bone 1's translation, rotation (quaternion) and scale x -- the camera's focal length
in mm (Update__30AnimationControllerCameraMover 0x8009d1f0: FOV = 2 atan(36.01 / (2 s))).

NIS.BIN (little endian):
  +0  'NIS2', u32 scene count, u32 mapper counts[12], then the mapper's u32 sections
  per scene: u32 section, u32 flags (1 cars animate, 2 ending), u32 end / go / cars-done frames,
             u32 header +0x70 / +0x74 / +0x78 (the ending's EndingNisCameraCoordinator: +0x78 the
             frame its camera loops back to, +0x74 its +0x24), u32 camera count, u32 car mask, char description[64],
             then each camera's track, then each car's (mask bit n: ZPM_Car<n+1>)
  track: u32 frames, then frames x 8 floats {t xyz, q xyzw, s x}

usage: python tools/nis_pack.py [--pc "PC Files"] --out <gamedir>
"""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "eagl"))
import scene_pack as sp  # noqa: E402
import track_pack as tp  # noqa: E402
from niself import chunks  # noqa: E402
from nisbank import load, u32, cstr  # noqa: E402
import nisanim as na  # noqa: E402

SCENE_TAG = 0x00034035
MAPPER_TAG = 0x00034036
BANK_TAG = 0x00E34010
FIRST, LAST = 2301, 2338


def bhash(s):  # bStringHash
    h = 0xFFFFFFFF
    for c in s.encode():
        h = (h * 33 + c) & 0xFFFFFFFF
    return h


def banks(d):
    """{name: (bank data, map offset)}: UG1's AnimBank keeps its maps at +0xC, names at +0x10."""
    out = []
    chunks(d, 0, len(d), 0, out)
    res = {}
    for _dp, cid, off, size in out:
        if cid == BANK_TAG:
            bd, syms = load(d, off + 8, size)
            bk = syms["__AnimationBank:::bank"]
            for i in range(u32(bd, bk + 4)):
                res[cstr(bd, u32(bd, u32(bd, bk + 0x10) + 4 * i))] = (bd, u32(bd, u32(bd, bk + 0xC) + 4 * i))
    return res


def frames_of(an, name):
    bd, m = an[name]
    return na.u16(bd, m + 0xA) if na.u16(bd, m) == 0xF else 1


def sample(an, t, q, s):
    """[(t xyz, q xyzw, s x)] at each whole frame of the longest of the three anims (bone 1)."""
    names = [n for n in (t, q, s) if n]
    n = max(frames_of(an, x) for x in names)
    out = []
    for f in range(n):
        pose = [0.0] * (12 * 8)
        for k in (12, 13, 14):
            pose[k] = 1.0  # scale's bind value where the anim leaves it
        for x in names:
            bd, m = an[x]
            na.eval_map(bd, m, float(f), pose)
        out.append(pose[20:23] + pose[16:20] + [pose[12]])
    return out


def scene_of(d):
    p = 0
    while p + 8 <= len(d):
        cid, sz = struct.unpack_from("<II", d, p)
        if cid == SCENE_TAG:
            return d[p + 8:p + 8 + sz]
        p += 8 + sz
    return None


def track(samples):
    b = struct.pack("<I", len(samples))
    for v in samples:
        b += struct.pack("<8f", *v)
    return b


def pack_scene(num, d, log):
    hdr = scene_of(d)
    if hdr is None:
        log("  %d: no NisScene header -- skipped" % num)
        return None
    an = banks(d)
    byhash = {bhash(k): k for k in an}
    ncam = struct.unpack_from("<I", hdr, 8)[0]
    cars_on, ending, f_end, f_go, f_cars, f_70, f_74, f_78 = struct.unpack_from("<8I", hdr, 0x5C)
    desc = hdr[0x7C:].split(b"\0")[0]
    body = b""
    cams = 0
    for i in range(min(ncam, 5)):
        th, qh, sh = (struct.unpack_from("<I", hdr, o + 4 * i)[0] for o in (0x20, 0x34, 0x48))
        names = [byhash.get(h) for h in (th, qh, sh)]
        if not names[0] or not names[1]:
            log("  %d: camera %d's anims are missing (%s) -- skipped" % (num, i, names))
            continue
        body += track(sample(an, *names))
        cams += 1
    mask = 0
    for c in range(4):
        t, q = "ZPM_Car%d_t" % (c + 1), "ZPM_Car%d_q" % (c + 1)
        if cars_on and t in an and q in an:
            body += track(sample(an, t, q, None))
            mask |= 1 << c
    flags = (1 if cars_on else 0) | (2 if ending else 0)
    log("  %d: %-45s cameras %d cars 0x%x frames end %d go %d cars %d, +0x70 %d +0x74 %d +0x78 %d" % (
        num, desc.decode("latin-1"), cams, mask, f_end, f_go, f_cars, f_70, f_74, f_78))
    return struct.pack("<10I64s", num, flags, f_end, f_go, f_cars, f_70, f_74, f_78, cams, mask,
                       desc[:63]) + body


def mapper(pc):
    b = open(sp.find_ci(pc, "Global/INGAMEB.BUN"), "rb").read()
    i = b.find(struct.pack("<I", MAPPER_TAG))
    while i >= 0:
        if i % 4 == 0:
            sz = struct.unpack_from("<I", b, i + 4)[0]
            d = b[i + 8:i + 8 + sz]
            cnt = struct.unpack_from("<12I", d, 0)
            if 0x60 + 4 * sum(cnt) <= sz:
                return cnt, list(struct.unpack_from("<%dI" % sum(cnt), d, 0x60))
        i = b.find(struct.pack("<I", MAPPER_TAG), i + 1)
    raise SystemExit("GLOBAL/INGAMEB.BUN has no NisSceneMapper (0x34036)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pc", default=tp.PC)
    ap.add_argument("--out", required=True, help="the game folder: writes GLOBAL/NIS.BIN")
    ap.add_argument("--stream", default="L1RA", help="the region stream to read W1..W38 from")
    ap.add_argument("-q", action="store_true")
    a = ap.parse_args()
    log = (lambda s: None) if a.q else print
    region_path = sp.find_ci(a.pc, "Tracks/STREAM%s.BUN" % a.stream)
    races = tp.stream_races(a.pc, os.path.getsize(region_path))
    if not races:
        raise SystemExit("no TRACKB names STREAM%s.BUN" % a.stream)
    region = open(region_path, "rb").read()
    tab = tp.read_section_table(races[min(races)])
    cnt, lists = mapper(a.pc)
    log("NisSceneMapper: %s" % (cnt,))
    scenes = []
    for _name, num, fi, off, ln in tab:
        if FIRST <= num <= LAST and fi == tp.FILE_REGION:
            s = pack_scene(num, region[off:off + ln], log)
            if s:
                scenes.append(s)
    out = b"NIS2" + struct.pack("<I12I", len(scenes), *cnt) + struct.pack("<%dI" % len(lists), *lists)
    for s in scenes:
        out += s
    dst = os.path.join(a.out, "GLOBAL", "NIS.BIN")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.isfile(dst) and open(dst, "rb").read() == out:
        log("%s is current (%d scenes, %d bytes)" % (dst, len(scenes), len(out)))
        return 0
    with open(dst, "wb") as f:
        f.write(out)
    log("wrote %s: %d scenes, %d bytes" % (dst, len(scenes), len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
