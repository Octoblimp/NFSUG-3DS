#!/usr/bin/env python3
"""Stages the UG1 PC data the 3DS build reads onto an SD card folder (TASKS.md #40, #41).

Copies only what the boot to the main menu loads (the boot movies included), in retail order
(docs/retail_boot_flow.md). Files are copied under their retail names (upper case, as
Speed.exe spells them). Zero-byte files are skipped: they are empty in retail by design
(docs/formats/empty_files.md).

Never staged: PC Files/SAVE (a personal profile) and PC Files/scripts (third-party mods).

Made here, not copied (PORT): FRONTEND/FE_ROAD.NFSC and FE_SKYDOME.NFSC, the main menu's 3D
backdrop, packed from FrontB's solids and FRONTEND/ROAD_SEGMENT.BIN by tools/scene_pack.py (#93),
GLOBAL/LIGHTMATS.nfsl (tools/lightmat_pack.py), GLOBAL/NIS.BIN (tools/nis_pack.py, #104), GLOBAL/NISCROWD.BIN (tools/crowd_pack.py, #104), TRACKS/<stream>/PROPS.BIN (tools/worldobj_pack.py, #106), TRACKS/<stream>/SMOKE.BIN (tools/smoke_pack.py, #107) and GLOBAL/PARTICLES.NFSC (tools/particle_pack.py, #100). The backdrop's car is built at run time from
the raw CARS files (3DS Files/source/carbuild.c, #93 step B), copied as they are. The races'
worlds, TRACKS/<stream>/WORLD<race>.NFSX and the .nfsc sections they name, are baked from the STREAM*.BUN files
by tools/track_pack.py (#67); the TRACKB*.lzc files are copied as they are.

Compression: GLOBALB/FRONTB already ship as JDLZ (.lzc); the other packs go across as-is
for now. LZ4/ETC1 staging (the NFSU2-3DS default) comes with the load-time measurements.

usage:
    python tools/stage.py                         # to Azahar's sdmc:/3ds/NFSUG
    python tools/stage.py --gamedir E:/3ds/NFSUG  # to an SD card
    python tools/stage.py --prune                 # also delete files the build no longer reads
"""
import argparse
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PC = os.path.join(ROOT, "PC Files")
NEVER = {"save", "scripts"}

# (retail name on the SD, why) in the order the build loads them.
FILES = [
    ("GLOBAL/GLOBALA.BUN", "LoadGlobalAChunks 0x80048f8c (GC embeds it)"),
    ("LANGUAGES/ENGLISH.BIN", "LoadCurrentLanguage 0x801b3f58"),
    ("LANGUAGES/LANGUAGETEXTURES.BIN", "font glyph pages"),
    ("GLOBAL/GLOBALB.LZC", "LoadGlobalChunks 0x80048fe4"),
    ("GLOBAL/DYNTEX.BIN", "LoadGlobalChunks"),
    ("GLOBAL/HUDTEX.BIN", "LoadGlobalChunks"),
    ("FRONTEND/FRONTB.LZC", "BeginGameFlowLoadingFrontEnd 0x80049338"),
    ("GLOBAL/INGAMEB.LZC", "BeginGameFlowLoadingTrackCommon 0x8004985c: the in-game FE packages"),
    ("GLOBAL/INGAMEB.BUN", "the same load's textures file (InGameTextures: the HUD's)"),
    ("FRONTEND/MAGAZINE_TEXTURES.BIN", "LoadMagazineTextures 0x80128288: the career magazine covers (MagazineScreen, #66)"),
    ("MOVIES/NA_BOOT.MAD", "LS_EAlogo, EAlogoBumperScreen 0x800ed06c"),
    ("MOVIES/PSA.MAD", "LS_PSAMovie, PSAMovieScreen 0x800ed190"),
    ("MOVIES/E3_TITLE.MAD", "LS_IntroFMV, IntroFMVScreen 0x800ecf80"),
    ("MOVIES/NASCAR.MAD", "TrailerMovie, TrailerScreen 0x800e4e38 (Options > Game Trailers)"),
] + [
    ("MOVIES/%s.MAD" % m, "the career's story movies (UndergroundNewCareerFMV / ExtroFMV: EventDesc +0xac / +0xb8 / +0xc4)")
    for m in ("01_DAY", "02_FAN_S", "02_FAN_E", "04_GUM_S", "04_GUM_E", "05_ENG", "06_SAM", "07_GOD", "08_EDD",
              "09_GBE", "11_PNK", "12_BUD", "13_KIT", "14_MUT", "15_DIK", "16_RES", "17_MET", "19_FIN")
] + [
    ("MOVIES/DRIFT.MAD", "UndergroundTheatreViewer 0x800d2560: Quick Race's drift tutorial"),
    ("MOVIES/ENG_DRAG.MAD", "UndergroundTheatreViewer 0x800d2560: Quick Race's drag tutorial"),
] + [
    ("SOUND/GLOBAL/FE_COMMON_MB.ABK", "EAXCommon's bank: the menu sounds (fesound.c, #31)"),
    ("SOUND/STRMBANK/STRM_MUSIC_UG0_MB.ABK", "the music streams' offsets (femusic.c, #31)"),
    ("SNDSTREAMS/STRM_MUSIC_UG0_MB.AST", "EA Trax: the music, 27 streams, 133 MB (femusic.c, #31)"),
    ("SOUND/STRMBANK/STRM_ENGLISH_SPEECH_MB.ABK", "the speech streams' offsets (fespeech.c, #75)"),
    ("SPEECHSTREAMS/STRM_ENGLISH_SPEECH_MB.AST", "the front end's speech, 277 streams, 18 MB (fespeech.c, #75; "
     "the PC ships only English)"),
    ("SOUND/STRMBANK/STRM_AMB_STEREO_MB.ABK", "the race ambience beds' offsets (ambstream.c, #97)"),
    ("SNDSTREAMS/STRM_AMB_STEREO_MB.AST", "EAXS_AmbStereoStream: the race ambience beds, 320 streams, 108 MB "
     "(ambstream.c, #97)"),
    ("SOUND/STRMBANK/STRM_AMB_MONOPOINT_MB.ABK", "the ambience point sources' offsets (ambstream.c, #97)"),
    ("SNDSTREAMS/STRM_AMB_MONOPOINT_MB.AST", "EAXS_AmbMonoStream: the ambience point sources, 92 streams, 9 MB "
     "(ambstream.c, #97)"),
    ("SOUND/STRMBANK/STRM_SPECIALSTREAM_MB.ABK", "the special streams' offsets (ambstream.c, #98)"),
    ("SNDSTREAMS/STRM_SPECIALSTREAM_MB.AST", "a drag race's special streams (blown engine, totalled, the train), "
     "33 streams, 5 MB (ambstream.c, #98)"),
]

# The car files carbuild.c reads (#93 step B): the shared ones, then each player car's (the 20
# CarTypeInfos of usage 0: the Customize browser, #93 step D, can show any of them), then the traffic
# cars' (the 15 of usage 2, CarTypeInfo indices 20-34: RaceStarter::AddTrafficCars 0x800c1ad0 picks
# them with GenerateRandomCarType 0x80188b8c; only six weigh more than 0 at UG1's tracks, all 15
# are copied, 1.3 MB). BRAKES/EXHAUST/PLATES TEXTURES.BIN are 4616-byte TPKs holding no textures in
# retail; they are copied anyway (carbuild.c reads them as the game does and logs them as empty).
CARS_CARS = ("GOLF", "FOCUS", "MIATA", "NEON", "CIVIC", "PEUGOT", "CELICA", "ECLIPSE", "RX7", "SUPRA",
             "S2000", "RSX", "IMPREZA", "LANCER", "INTEGRA", "TIBURON", "350Z", "SENTRA", "240SX",
             "SKYLINE",
             "TAXI", "4DR_SEDAN02", "AMBULANCE", "TAXI02", "PANELVAN", "COUPE", "FIRETRUCK", "PARCELVAN",
             "PICKUP", "4DR_SEDAN", "BUS", "SUV", "MINIVAN", "HATCHBACK", "HATCHBACK02")
CARS_FILES = (
    [("CARS/TEXTURES.BIN", "CarRenderInfo's shared car textures")] +
    [("CARS/%s/%s.BIN" % (d, f), "the %s parts' %s" % (d.lower(), f.lower()))
     for d in ("WHEELS", "BRAKES", "EXHAUST", "PLATES") for f in ("GEOMETRY", "TEXTURES")] +
    [("CARS/%s/%s.BIN" % (c, f), "the %s's %s" % (c, f.lower()))
     for c in CARS_CARS for f in ("GEOMETRY", "TEXTURES", "VINYLS")])


# The five world streams. track_pack.py finds each one's races (a TRACKB's 0x34108 holds its
# region stream's size): L1RA 1001-1008 and 1102-1109; L1RB 1201 1206 1210 1214 1301-1304;
# L1RC 1202 1305-1308; L1RE 1207; L1RX 1099.
STREAMS = ("L1RA", "L1RB", "L1RC", "L1RE", "L1RX")


def world_stems(path):
    """The section files a WORLD<race>.NFSX names (tools/track_pack.py's index: 0x40 header, 0x40 records)."""
    import struct
    try:
        d = open(path, "rb").read()
    except OSError:
        return []
    n, rs = struct.unpack_from("<II", d, 8)
    return [d[0x40 + i * rs:0x50 + i * rs].split(b"\0")[0].decode("ascii") for i in range(n)]


def find_ci(base, rel):
    """The PC file for a retail name, matched case-insensitively (the install is mixed case)."""
    cur = base
    for part in rel.split("/"):
        if part.lower() in NEVER:
            return None
        try:
            names = os.listdir(cur)
        except OSError:
            return None
        hit = next((n for n in names if n.lower() == part.lower()), None)
        if hit is None:
            return None
        cur = os.path.join(cur, hit)
    return cur


def main():
    ap = argparse.ArgumentParser()
    default = os.path.join(os.environ.get("APPDATA", ""), "Azahar", "sdmc", "3ds", "NFSUG")
    ap.add_argument("--pc", default=PC)
    ap.add_argument("--gamedir", default=default)
    ap.add_argument("--prune", action="store_true")
    a = ap.parse_args()

    os.makedirs(a.gamedir, exist_ok=True)
    wanted = set()
    copied = skipped = 0
    for rel, why in FILES + CARS_FILES:
        src = find_ci(a.pc, rel)
        if not src or not os.path.isfile(src):
            print(f"MISSING  {rel}  ({why})")
            continue
        size = os.path.getsize(src)
        if size == 0:
            print(f"empty    {rel}  (skipped: empty in retail)")
            continue
        dst = os.path.join(a.gamedir, *rel.split("/"))
        wanted.add(os.path.normcase(os.path.abspath(dst)))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.isfile(dst) and os.path.getsize(dst) == size and \
                os.path.getmtime(dst) >= os.path.getmtime(src):
            skipped += 1
            continue
        shutil.copy2(src, dst)
        copied += 1
        print(f"copied   {rel}  {size:,} bytes")
    print(f"{copied} copied, {skipped} up to date -> {a.gamedir}")

    # The 3D backdrop (#93): scene_pack.py writes only what changed.
    fe = os.path.join(a.gamedir, "FRONTEND")
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "scene_pack.py"), "--pc", a.pc,
                        "--out-dir", fe])
    if r.returncode:
        print("scene_pack.py failed -- the main menu has no 3D backdrop")
    for fn in ("FE_ROAD.NFSC", "FE_ROAD_Y.NFSC", "FE_SKYDOME.NFSC", "FE_ROAD.FLR", "FE_FLARES.NFSC"):
        wanted.add(os.path.normcase(os.path.abspath(os.path.join(fe, fn))))
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "lightmat_pack.py"), "--pc", a.pc,
                        "--out", a.gamedir])
    if r.returncode:
        print("lightmat_pack.py failed -- the car is not drawn")
    wanted.add(os.path.normcase(os.path.abspath(os.path.join(a.gamedir, "GLOBAL", "LIGHTMATS.nfsl"))))
    # The race intro NIS scenes' camera cuts and car moves (#104).
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "nis_pack.py"), "--pc", a.pc,
                        "--out", a.gamedir, "-q"])
    if r.returncode:
        print("nis_pack.py failed -- races start without their intro NIS")
    wanted.add(os.path.normcase(os.path.abspath(os.path.join(a.gamedir, "GLOBAL", "NIS.BIN"))))
    # The NIS scenes' people (#104, crowd.c).
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "crowd_pack.py"), "--pc", a.pc,
                        "--out", a.gamedir, "-q"])
    if r.returncode:
        print("crowd_pack.py failed -- the NIS scenes play without their people")
    wanted.add(os.path.normcase(os.path.abspath(os.path.join(a.gamedir, "GLOBAL", "NISCROWD.BIN"))))
    # The particle effects' textures (#100, particles.c).
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "particle_pack.py"), "--pc", a.pc,
                        "--out", a.gamedir])
    if r.returncode:
        print("particle_pack.py failed -- the races draw no particles")
    wanted.add(os.path.normcase(os.path.abspath(os.path.join(a.gamedir, "GLOBAL", "PARTICLES.NFSC"))))

    # The races' worlds (#67): every TRACKB as it is (trackworld.c reads its VisibleSections) and
    # every TEX<race>TRACK.BIN as it is (GameFlowLoadingTrackSpecificPart4 0x80049a3c loads
    # "TRACKS\TEX%dTRACK.BIN": the race's TRACK<race>_MAP for the HUD's track map, its skies),
    # then each stream packed by track_pack.py into TRACKS/<stream>/ (a WORLD<race>.NFSX for each
    # of its races + one .nfsc a section). It skips a stream whose indices are newer than its inputs.
    tracks = os.path.join(a.gamedir, "TRACKS")
    tdir = find_ci(a.pc, "TRACKS")
    for fn in sorted(os.listdir(tdir)) if tdir else []:
        u = fn.upper()
        if not ((u.startswith("TRACKB") and u.endswith(".LZC")) or
                (u.startswith("TEX") and u.endswith("TRACK.BIN"))):
            continue
        src, dst = os.path.join(tdir, fn), os.path.join(tracks, fn.upper())
        wanted.add(os.path.normcase(os.path.abspath(dst)))
        os.makedirs(tracks, exist_ok=True)
        if not (os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src) and
                os.path.getmtime(dst) >= os.path.getmtime(src)):
            shutil.copy2(src, dst)
            print(f"copied   TRACKS/{fn.upper()}")
    for stream in STREAMS:
        out = os.path.join(tracks, stream)
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "track_pack.py"), "--pc", a.pc,
                            "--out-dir", out, "--stream", stream])
        if r.returncode:
            print(f"track_pack.py failed -- {stream}'s races have no world")
            continue
        # The world objects' models and anims (tools/worldobj_pack.py, #106; worldobj.c).
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "worldobj_pack.py"), "--pc", a.pc,
                            "--out-dir", out, "--stream", stream])
        if r.returncode:
            print(f"worldobj_pack.py failed -- {stream}'s races draw no world objects")
        elif os.path.isfile(os.path.join(out, "PROPS.BIN")):
            wanted.add(os.path.normcase(os.path.abspath(os.path.join(out, "PROPS.BIN"))))
        # The smokeables' models and the instances track_pack.py leaves out (#107; smokeable.c).
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "smoke_pack.py"), "--pc", a.pc,
                            "--out-dir", out, "--stream", stream])
        if r.returncode:
            print(f"smoke_pack.py failed -- {stream}'s races draw no signs, posts or barrels")
        elif os.path.isfile(os.path.join(out, "SMOKE.BIN")):
            wanted.add(os.path.normcase(os.path.abspath(os.path.join(out, "SMOKE.BIN"))))
        if os.path.isfile(os.path.join(out, "TEXANIM.BIN")):  # the texture animations (model3d.c)
            wanted.add(os.path.normcase(os.path.abspath(os.path.join(out, "TEXANIM.BIN"))))
        for fn in sorted(os.listdir(out)):
            if fn.upper().startswith("WORLD") and fn.upper().endswith(".NFSX") and fn[5:-5].isdigit():
                wanted.add(os.path.normcase(os.path.abspath(os.path.join(out, fn))))
                for stem in world_stems(os.path.join(out, fn)):
                    wanted.add(os.path.normcase(os.path.abspath(os.path.join(out, stem + ".nfsc"))))

    # The in-game sound banks (#75): every AEMS bank the cars and the race world play (the engines
    # SOUND/CAR_<class>/ENG_UG_<upgrade>, nitrous, skids, turbos, the world's, the garage's FE_MB) converted by
    # abk3ds.py into an .AEM beside its name (aems.c runs them). Skips a bank whose .AEM is newer
    # than both the .abk and abk3ds.py.
    sdir = find_ci(a.pc, "SOUND")
    abk3ds = os.path.join(ROOT, "tools", "abk3ds.py")
    banks = 0
    for sub in sorted(os.listdir(sdir)) if sdir else []:
        u = sub.upper()
        if not (u.startswith("CAR_") or u in ("NOS", "SKIDS", "TURBO", "IG_GLOBAL", "FE")):
            continue
        for dp, _, fns in os.walk(os.path.join(sdir, sub)):
            for fn in sorted(fns):
                if not fn.lower().endswith(".abk"):
                    continue
                src = os.path.join(dp, fn)
                rel = os.path.relpath(src, sdir).replace("\\", "/").upper()[:-4] + ".AEM"
                dst = os.path.join(a.gamedir, "SOUND", *rel.split("/"))
                wanted.add(os.path.normcase(os.path.abspath(dst)))
                banks += 1
                if os.path.isfile(dst) and os.path.getmtime(dst) >= max(
                        os.path.getmtime(src), os.path.getmtime(abk3ds)):
                    continue
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                r = subprocess.run([sys.executable, abk3ds, src, "-o", dst],
                                   capture_output=True, text=True)
                if r.returncode or not os.path.isfile(dst):
                    print(f"abk3ds.py failed on SOUND/{rel}: {(r.stderr or r.stdout).strip()[-300:]}")
                    continue
                print(f"packed   SOUND/{rel}  {os.path.getsize(dst):,} bytes")
    print(f"{banks} sound bank(s) staged")

    extra = []
    for dp, _, fns in os.walk(a.gamedir):
        for fn in fns:
            p = os.path.normcase(os.path.abspath(os.path.join(dp, fn)))
            if p not in wanted and fn.lower() != "nfsug_config.txt":
                extra.append(p)
    for p in extra:
        if a.prune:
            os.remove(p)
            print(f"pruned   {p}")
        else:
            print(f"unused   {p}  (--prune deletes it)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
