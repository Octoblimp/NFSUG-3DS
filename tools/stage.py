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
    python tools/stage.py --pc "D:/Games/NFS Underground"   # another PC copy
    python tools/stage.py --prune                 # also delete files the build no longer reads

    python tools/stage.py --mod <PC mod folder> [--mod-name NAME]   # pack a PC mod (below)

Mods (TASKS.md #9, the 3DS side is modfs.c): a PC mod is a folder laid out like the PC game's
(<mod>/CARS/SKYLINE/TEXTURES.BIN). pack_mod lays it over the PC copy (tools/mod_overlay.py), runs
only the steps its files feed (mod_plan) into a scratch folder, and keeps the outputs that differ
from the stock game data in <gamedir>/mods/<name>, where the game reads them over the stock files.

The PC apps (TASKS.md #9: tools/nfsug_app.py, tools/nfsug_gui.py, built by tools/build_apps.py)
call stage() and pack_mod() below. Frozen, a packer runs through the console program beside the exe
(`nfsug-3ds -u <packer>.py args`), so no Python is needed.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
FROZEN = bool(getattr(sys, "frozen", False))
# The repo's own PC copy; a built app has none to default to.
PC = None if FROZEN else os.path.join(ROOT, "PC Files")
NEVER = {"save", "scripts"}
# What runs a packer: this Python, or in the built apps the console program beside the exe, which
# takes `-u script.py args` as python.exe does (tools/nfsug_app.py).
PYTHON = sys.executable
if FROZEN:
    PYTHON = os.path.join(os.path.dirname(sys.executable), "nfsug-3ds" + (".exe" if os.name == "nt" else ""))
# The files a PC install must have for anything here to work (check_install).
REQUIRED = ("SPEED.EXE", "GLOBAL/GLOBALA.BUN", "GLOBAL/GLOBALB.LZC", "FRONTEND/FRONTA.BUN", "TRACKS",
            "CARS/TEXTURES.BIN", "SOUND")


class Stopped(Exception):
    """The window's Stop button."""


def default_gamedir():
    """Azahar's SD card, the .3dsx's folder (sdmc:/3ds/NFSUG)."""
    if os.name == "nt" and os.environ.get("APPDATA"):
        return os.path.join(os.environ["APPDATA"], "Azahar", "sdmc", "3ds", "NFSUG")
    return os.path.join(os.path.expanduser("~"), ".local", "share", "azahar-emu", "sdmc", "3ds", "NFSUG")


def check_install(pc):
    """The REQUIRED files a PC game folder lacks (an empty list: it looks like UG1's)."""
    return [r for r in REQUIRED if not find_ci(pc, r)]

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


SOUND_DIRS = ("NOS", "SKIDS", "TURBO", "IG_GLOBAL", "FE")  # beside SOUND/CAR_*: the banks staged


def _is_bank(rel):
    p = rel.split("/")
    return (len(p) >= 3 and p[0] == "SOUND" and rel.endswith(".ABK") and
            (p[1].startswith("CAR_") or p[1] in SOUND_DIRS))


def mod_plan(rels):
    """What a mod's files (retail paths, upper case, '/') feed: {"copy": the plain copies,
    "banks": the sound banks, "global": the five front-end / NIS / particle packers, "streams":
    the world streams to repack}, and the files nothing reads."""
    plain = {r for r, _ in FILES + CARS_FILES}
    plan = {"copy": set(), "banks": set(), "global": False, "streams": set()}
    unused = []
    for rel in rels:
        p = rel.split("/")
        hit = False
        if rel in plain:
            plan["copy"].add(rel)
            hit = True
        if _is_bank(rel):
            plan["banks"].add(rel)
            hit = True
        if p[0] in ("GLOBAL", "FRONTEND", "TRACKS") and rel not in plain:
            # scene_pack (FrontB, ROAD_SEGMENT), lightmat / particle (Global), nis / crowd (the
            # NIS banks and the streams): rerun whole; collect() keeps only what changed.
            plan["global"] = True
            hit = True
        if p[0] == "TRACKS" and len(p) == 2:
            m = re.match(r"STREAM(L1R[A-Z])(_\d+)?\.BUN$", p[1])
            if m and m.group(1) in STREAMS:
                plan["streams"].add(m.group(1))
            elif p[1].startswith("TRACKB") or (p[1].startswith("TEX") and p[1].endswith("TRACK.BIN")):
                plan["copy"].add(rel)
                plan["streams"].update(STREAMS)  # track_pack reads every TRACKB
        if not hit:
            unused.append(rel)
    return plan, unused


def stage(pc, gamedir, prune=False, log=print, progress=None, stop=None, only=None):
    """Makes the game data folder from the PC game. log(line) gets every line; progress(done,
    total, what) each step; stop() returning True stops at the next step (raises Stopped).
    only: a mod_plan() -- just those steps, and no unused-file report."""
    sys.path.insert(0, TOOLS)
    import toolbin
    env = dict(os.environ, PATH=toolbin.path_with_bins(os.environ.get("PATH", "")),
               PYTHONUNBUFFERED="1")
    steps = [0, 6 + len(STREAMS) * 3 + 1]  # copy, 5 packers, 3 per stream, the sound banks

    def step(what):
        if stop and stop():
            raise Stopped()
        if progress:
            progress(steps[0], steps[1], what)
        steps[0] += 1

    def packer(name, args, fail):
        """tools/<name> as `python -u`, its output line by line into log."""
        if stop and stop():
            raise Stopped()
        pr = subprocess.Popen([PYTHON, "-u", os.path.join(TOOLS, name)] + args, env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                              errors="replace", cwd=TOOLS,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        for line in pr.stdout:
            log(line.rstrip())
            if stop and stop():
                pr.kill()
                pr.wait()
                raise Stopped()
        if pr.wait():
            log(fail)
            return False
        return True

    def keep(*parts):
        wanted.add(os.path.normcase(os.path.abspath(os.path.join(*parts))))

    missing = check_install(pc) if pc and os.path.isdir(pc) else ["the folder"]
    if missing:
        log("not a Need for Speed Underground PC folder (%s missing): %s" % (", ".join(missing), pc))
        return 1
    os.makedirs(gamedir, exist_ok=True)
    wanted = set()
    copied = skipped = 0
    step("copying the game files")
    for rel, why in FILES + CARS_FILES:
        if only is not None and rel not in only["copy"]:
            continue
        src = find_ci(pc, rel)
        if not src or not os.path.isfile(src):
            log(f"MISSING  {rel}  ({why})")
            continue
        size = os.path.getsize(src)
        if size == 0:
            log(f"empty    {rel}  (skipped: empty in retail)")
            continue
        dst = os.path.join(gamedir, *rel.split("/"))
        keep(dst)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.isfile(dst) and os.path.getsize(dst) == size and \
                os.path.getmtime(dst) >= os.path.getmtime(src):
            skipped += 1
            continue
        shutil.copy2(src, dst)
        copied += 1
        log(f"copied   {rel}  {size:,} bytes")
    log(f"{copied} copied, {skipped} up to date -> {gamedir}")

    # The 3D backdrop (#93): scene_pack.py writes only what changed.
    fe = os.path.join(gamedir, "FRONTEND")
    glob_on = only is None or only["global"]
    step("the main menu's backdrop")
    if glob_on:
        packer("scene_pack.py", ["--pc", pc, "--out-dir", fe],
               "scene_pack.py failed -- the main menu has no 3D backdrop")
    for fn in ("FE_ROAD.NFSC", "FE_ROAD_Y.NFSC", "FE_SKYDOME.NFSC", "FE_ROAD.FLR", "FE_FLARES.NFSC"):
        keep(fe, fn)
    step("the light materials")
    glob_on and packer("lightmat_pack.py", ["--pc", pc, "--out", gamedir],
           "lightmat_pack.py failed -- the car is not drawn")
    keep(gamedir, "GLOBAL", "LIGHTMATS.nfsl")
    # The race intro NIS scenes' camera cuts and car moves (#104).
    step("the race intro scenes")
    glob_on and packer("nis_pack.py", ["--pc", pc, "--out", gamedir, "-q"],
           "nis_pack.py failed -- races start without their intro NIS")
    keep(gamedir, "GLOBAL", "NIS.BIN")
    # The NIS scenes' people (#104, crowd.c).
    step("the scenes' people")
    glob_on and packer("crowd_pack.py", ["--pc", pc, "--out", gamedir, "-q"],
           "crowd_pack.py failed -- the NIS scenes play without their people")
    keep(gamedir, "GLOBAL", "NISCROWD.BIN")
    # The particle effects' textures (#100, particles.c).
    step("the particle effects")
    glob_on and packer("particle_pack.py", ["--pc", pc, "--out", gamedir],
           "particle_pack.py failed -- the races draw no particles")
    keep(gamedir, "GLOBAL", "PARTICLES.NFSC")

    # The races' worlds (#67): every TRACKB as it is (trackworld.c reads its VisibleSections) and
    # every TEX<race>TRACK.BIN as it is (GameFlowLoadingTrackSpecificPart4 0x80049a3c loads
    # "TRACKS\TEX%dTRACK.BIN": the race's TRACK<race>_MAP for the HUD's track map, its skies),
    # then each stream packed by track_pack.py into TRACKS/<stream>/ (a WORLD<race>.NFSX for each
    # of its races + one .nfsc a section). It skips a stream whose indices are newer than its inputs.
    tracks = os.path.join(gamedir, "TRACKS")
    tdir = find_ci(pc, "TRACKS")
    for fn in sorted(os.listdir(tdir)) if tdir else []:
        u = fn.upper()
        if not ((u.startswith("TRACKB") and u.endswith(".LZC")) or
                (u.startswith("TEX") and u.endswith("TRACK.BIN"))):
            continue
        if only is not None and "TRACKS/" + u not in only["copy"]:
            continue
        src, dst = os.path.join(tdir, fn), os.path.join(tracks, fn.upper())
        keep(dst)
        os.makedirs(tracks, exist_ok=True)
        if not (os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src) and
                os.path.getmtime(dst) >= os.path.getmtime(src)):
            shutil.copy2(src, dst)
            log(f"copied   TRACKS/{fn.upper()}")
    for stream in STREAMS:
        out = os.path.join(tracks, stream)
        if only is not None and stream not in only["streams"]:
            steps[0] += 3
            continue
        step(f"the {stream} world")
        if not packer("track_pack.py", ["--pc", pc, "--out-dir", out, "--stream", stream],
                      f"track_pack.py failed -- {stream}'s races have no world"):
            steps[0] += 2
            continue
        # The world objects' models and anims (tools/worldobj_pack.py, #106; worldobj.c).
        step(f"the {stream} world objects")
        if packer("worldobj_pack.py", ["--pc", pc, "--out-dir", out, "--stream", stream],
                  f"worldobj_pack.py failed -- {stream}'s races draw no world objects") and \
                os.path.isfile(os.path.join(out, "PROPS.BIN")):
            keep(out, "PROPS.BIN")
        # The smokeables' models and the instances track_pack.py leaves out (#107; smokeable.c).
        step(f"the {stream} signs and barriers")
        if packer("smoke_pack.py", ["--pc", pc, "--out-dir", out, "--stream", stream],
                  f"smoke_pack.py failed -- {stream}'s races draw no signs, posts or barrels") and \
                os.path.isfile(os.path.join(out, "SMOKE.BIN")):
            keep(out, "SMOKE.BIN")
        if os.path.isfile(os.path.join(out, "TEXANIM.BIN")):  # the texture animations (model3d.c)
            keep(out, "TEXANIM.BIN")
        for fn in sorted(os.listdir(out)):
            if fn.upper().startswith("WORLD") and fn.upper().endswith(".NFSX") and fn[5:-5].isdigit():
                keep(out, fn)
                for stem in world_stems(os.path.join(out, fn)):
                    keep(out, stem + ".nfsc")

    # The in-game sound banks (#75): every AEMS bank the cars and the race world play (the engines
    # SOUND/CAR_<class>/ENG_UG_<upgrade>, nitrous, skids, turbos, the world's, the garage's FE_MB) converted by
    # abk3ds.py into an .AEM beside its name (aems.c runs them). Skips a bank whose .AEM is newer
    # than both the .abk and abk3ds.py.
    step("the sound banks")
    sdir = find_ci(pc, "SOUND")
    abk3ds = os.path.join(TOOLS, "abk3ds.py")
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
                if only is not None and "SOUND/" + rel[:-4] + ".ABK" not in only["banks"]:
                    continue
                dst = os.path.join(gamedir, "SOUND", *rel.split("/"))
                keep(dst)
                banks += 1
                if os.path.isfile(dst) and os.path.getmtime(dst) >= max(
                        os.path.getmtime(src), os.path.getmtime(abk3ds)):
                    continue
                if stop and stop():
                    raise Stopped()
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                r = subprocess.run([PYTHON, abk3ds, src, "-o", dst], env=env, cwd=TOOLS,
                                   capture_output=True, text=True, errors="replace",
                                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                if r.returncode or not os.path.isfile(dst):
                    log(f"abk3ds.py failed on SOUND/{rel}: {(r.stderr or r.stdout).strip()[-300:]}")
                    continue
                log(f"packed   SOUND/{rel}  {os.path.getsize(dst):,} bytes")
    log(f"{banks} sound bank(s) staged")

    if only is not None:
        if progress:
            progress(steps[1], steps[1], "done")
        return 0
    extra = []
    for dp, dns, fns in os.walk(gamedir):
        if os.path.normcase(os.path.abspath(dp)) == os.path.normcase(os.path.abspath(gamedir)):
            dns[:] = [d for d in dns if d.lower() != "save"]  # the profiles: never pruned
        for fn in fns:
            p = os.path.normcase(os.path.abspath(os.path.join(dp, fn)))
            if p not in wanted and fn.lower() != "nfsug_config.txt":
                extra.append(p)
    for p in extra:
        if prune:
            os.remove(p)
            log(f"pruned   {p}")
        else:
            log(f"unused   {p}  (--prune deletes it)")
    if progress:
        progress(steps[1], steps[1], "done")
    log("done: copy %s to the SD card (/NFSUG for the CIA, /3ds/NFSUG for the .3dsx)" % gamedir)
    return 0


def pack_mod(pc, gamedir, mod_dir, name=None, log=print, progress=None, stop=None):
    """Packs a PC mod into <gamedir>/mods/<name> (the module's help). Returns (files written,
    the mod's files the port does not read)."""
    import mod_overlay
    mod_dir = os.path.abspath(mod_dir)
    if not os.path.isdir(mod_dir):
        raise SystemExit("no mod folder: " + mod_dir)
    name = name or os.path.basename(mod_dir.rstrip("\\/"))
    if not re.match(r"^[A-Za-z0-9 _.-]{1,63}$", name):
        raise SystemExit("a mod's name is letters, digits, space, '_', '.' and '-', at most 63: " + name)
    missing = check_install(pc) if pc and os.path.isdir(pc) else ["the folder"]
    if missing:
        raise SystemExit("not a Need for Speed Underground PC folder (%s missing): %s"
                         % (", ".join(missing), pc))
    out = os.path.join(gamedir, "mods", name)
    if os.path.isdir(out) and not os.path.isfile(os.path.join(out, "MODPACK.TXT")):
        raise SystemExit("%s is there and was not made by this tool; pick another name" % out)
    work = tempfile.mkdtemp(prefix="nfsug_mod_")
    ov, staged, lst = os.path.join(work, "pc"), os.path.join(work, "out"), os.path.join(work, "modfiles.txt")
    try:
        log("mod: %s -> %s" % (os.path.basename(mod_dir), out))
        mod_overlay.create(pc, mod_dir, ov, lst)
        rels = []
        for line in open(lst, encoding="utf-8"):
            if "\t" in line:
                rels.append(line.rstrip("\n").split("\t", 1)[1].replace("\\", "/").upper())
        plan, unused = mod_plan(rels)
        log("mod: %d file(s): %d copied as they are, %d sound bank(s), %s, %d world stream(s)" % (
            len(rels), len(plan["copy"]), len(plan["banks"]),
            "the front-end / NIS / particle packs" if plan["global"] else "no global packs",
            len(plan["streams"])))
        if len(unused) < len(rels):
            stage(ov, staged, log=log, progress=progress, stop=stop, only=plan)
        if os.path.isdir(out):
            shutil.rmtree(out)  # a folder this tool made: packed again whole
        n = 0
        if os.path.isdir(staged):
            n = mod_overlay.collect(staged, gamedir if os.path.isdir(gamedir) else None, out, mod_dir)
            # The scratch folder's leftovers the game does not read.
            for fn in ("nfsug_config.txt",):
                if os.path.isfile(os.path.join(out, fn)):
                    os.remove(os.path.join(out, fn))
        for rel in unused:
            log("mod: not read by the port: %s" % rel)
        if unused:
            log("mod: .asi plugins and Speed.exe patches are PC code the 3DS cannot run.")
        log("mod: %d file(s) in %s" % (n, out) if n else
            "mod: nothing to install -- the port reads none of this mod's files, or they match the stock data")
        if n == 0 and os.path.isdir(out) and os.listdir(out) == ["MODPACK.TXT"]:
            shutil.rmtree(out)
        return n, unused
    finally:
        mod_overlay.remove(ov)
        shutil.rmtree(work, ignore_errors=True)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Makes the 3DS port's game data from your PC copy.")
    ap.add_argument("--pc", default=PC, required=PC is None,
                    help="the PC game's folder (the one Speed.exe is in)")
    ap.add_argument("--gamedir", default=default_gamedir(), help="the data folder to make")
    ap.add_argument("--prune", action="store_true", help="also delete files the build no longer reads")
    ap.add_argument("--mod", help="pack this PC mod folder into <gamedir>/mods instead")
    ap.add_argument("--mod-name", help="the mod's folder name under mods/ (default: the mod folder's)")
    a = ap.parse_args(argv)
    try:
        if a.mod:
            pack_mod(a.pc, a.gamedir, a.mod, a.mod_name)
            return 0
        return stage(a.pc, a.gamedir, a.prune)
    except KeyboardInterrupt:
        print("stopped")
        return 1


if __name__ == "__main__":
    sys.exit(main())
