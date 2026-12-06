#!/usr/bin/env python3
"""Makes the 3DS port's game data folder from a UG1 PC install (TASKS.md #40, #41, #9).

Copies the retail files the game reads under their retail names (upper case, as Speed.exe
spells them), and packs the ones it reads in a 3DS form. Zero-byte files are skipped: they are
empty in retail by design (docs/formats/empty_files.md).

Never staged: PC Files/SAVE (a personal profile) and PC Files/scripts (third-party mods).

Made here, not copied (PORT): FRONTEND/FE_ROAD.NFSC, FE_ROAD_Y.NFSC, FE_SKYDOME.NFSC, FE_ROAD.FLR
and FE_FLARES.NFSC, the main menu's 3D backdrop (tools/scene_pack.py, #93); GLOBAL/LIGHTMATS.nfsl
(tools/lightmat_pack.py); GLOBAL/NIS.BIN (tools/nis_pack.py, #104); GLOBAL/NISCROWD.BIN
(tools/crowd_pack.py, #104); GLOBAL/PARTICLES.NFSC (tools/particle_pack.py, #100); the races'
worlds, TRACKS/<stream>/WORLD<race>.NFSX, the .nfsc sections they name (SKY_<race> among them)
and TEXANIM.BIN (tools/track_pack.py, #67); TRACKS/<stream>/PROPS.BIN (tools/worldobj_pack.py,
#106) and SMOKE.BIN (tools/smoke_pack.py, #107), where the stream has any; and SOUND/**/*.AEM, the
in-game sound banks (tools/abk3ds.py, #75). The cars are built at run time from the raw CARS
files (3DS Files/source/carbuild.c), copied as they are.

Only what is out of date is redone. A copy is redone when its size or time differs from the
retail file's (2 s of slack: FAT and exFAT SD cards round file times). A packer step is redone
when the packer's code (it and every tools/*.py it imports, by content), the PC files it reads
(GLOBAL, FRONTEND and TRACKS, by size and time) or its outputs (by size) changed since it last
ran here; nfsug_setup.json in the data folder records that. --force redoes everything.

usage:
    python tools/stage.py                         # to Azahar's sdmc:/3ds/NFSUG
    python tools/stage.py --gamedir E:/NFSUG      # to an SD card (CIA: /NFSUG)
    python tools/stage.py --pc "D:/Games/NFS Underground"   # another PC copy
    python tools/stage.py --list                  # what is out of date; changes nothing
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
import hashlib
import json
import os
import queue
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time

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
# The data folder's own files: what was packed from what (state()), and the game's config.
STAMP = "nfsug_setup.json"
KEEP_TOP = {STAMP.lower(), "nfsug_config.txt"}
# The folders this tool writes. --prune deletes only inside these: never SAVE (the profiles),
# mods/ (the Mod Packer's) or anything else the user keeps in the data folder.
DATA_DIRS = ("GLOBAL", "FRONTEND", "LANGUAGES", "MOVIES", "CARS", "TRACKS", "SOUND", "SNDSTREAMS",
             "SPEECHSTREAMS")
# The PC folders the packers read (a change anywhere in them redoes the packer steps).
PC_INPUT_DIRS = ("GLOBAL", "FRONTEND", "TRACKS")
# FAT keeps file times to 2 s, exFAT to 10 ms: a copy on the SD card is "the same time" within this.
TIME_SLACK = 2.0
# A packer quiet this long gets a "still working" line, so a long step never looks stuck.
HEARTBEAT = 15.0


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


def same_or_inside(a, b):
    """True when folder a is b or lies inside it."""
    a = os.path.normcase(os.path.realpath(a))
    b = os.path.normcase(os.path.realpath(b))
    return a == b or a.startswith(b.rstrip("\\/") + os.sep)


def check_folders(pc, gamedir):
    """Why these two folders cannot be used together, or None."""
    if not pc or not os.path.isdir(pc):
        return "not a Need for Speed Underground PC folder (the folder is missing): %s" % pc
    missing = check_install(pc)
    if missing:
        return "not a Need for Speed Underground PC folder (%s missing): %s" % (", ".join(missing), pc)
    if same_or_inside(gamedir, pc) or same_or_inside(pc, gamedir):
        # The data folder over the PC game would write (and --prune delete) retail files.
        return ("the game data folder must not be the PC game's folder, inside it or around it: "
                "pick another folder (on the SD card: /NFSUG)")
    return None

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

# The front-end / NIS / particle packers: (step key, progress label, script, extra args, the
# outputs under the data folder, what is lost when it fails). Every output is read by the game.
GLOBAL_PACKS = [
    ("scene", "the main menu's backdrop", "scene_pack.py", ["--out-dir", "{gd}/FRONTEND"],
     ["FRONTEND/FE_ROAD.NFSC", "FRONTEND/FE_ROAD_Y.NFSC", "FRONTEND/FE_SKYDOME.NFSC",
      "FRONTEND/FE_ROAD.FLR", "FRONTEND/FE_FLARES.NFSC"], "the main menu has no 3D backdrop"),
    ("lightmat", "the light materials", "lightmat_pack.py", ["--out", "{gd}"],
     ["GLOBAL/LIGHTMATS.nfsl"], "the cars are not drawn"),
    ("nis", "the race intro scenes", "nis_pack.py", ["--out", "{gd}", "-q"],
     ["GLOBAL/NIS.BIN"], "races start without their intro NIS"),
    ("crowd", "the scenes' people", "crowd_pack.py", ["--out", "{gd}", "-q"],
     ["GLOBAL/NISCROWD.BIN"], "the NIS scenes play without their people"),
    ("particle", "the particle effects", "particle_pack.py", ["--out", "{gd}"],
     ["GLOBAL/PARTICLES.NFSC"], "the races draw no particles"),
]
# Per stream, after its world: (key, label, script, the one output, written only when the stream
# has any, what is lost when it fails).
STREAM_EXTRAS = [
    ("props", "world objects", "worldobj_pack.py", "PROPS.BIN", "its races draw no world objects"),
    ("smoke", "signs and barriers", "smoke_pack.py", "SMOKE.BIN", "its races draw no signs, posts or barrels"),
]

SOUND_DIRS = ("NOS", "SKIDS", "TURBO", "IG_GLOBAL", "FE")  # beside SOUND/CAR_*: the banks staged


def world_stems(path):
    """The section files a WORLD<race>.NFSX names (tools/track_pack.py's index: 0x40 header, 0x40 records)."""
    try:
        d = open(path, "rb").read()
        n, rs = struct.unpack_from("<II", d, 8)
        return [d[0x40 + i * rs:0x50 + i * rs].split(b"\0")[0].decode("ascii") for i in range(n)]
    except (OSError, struct.error, UnicodeDecodeError):
        return []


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
        if p[0] in ("GLOBAL", "FRONTEND", "TRACKS"):
            # The packers read these folders, the copied files among them (FrontB.lzc: scene_pack;
            # GlobalB.lzc / InGameB.lzc / INGAMEB.BUN: lightmat, particle, nis, crowd, and every
            # stream's track / worldobj / smoke packs): rerun whole; collect() keeps only what
            # changed.
            plan["global"] = True
            hit = True
        if p[0] == "GLOBAL":
            plan["streams"].update(STREAMS)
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


# ---------------------------------------------------------------- what is out of date

_dep_cache = {}


def script_deps(name):
    """A packer and every tools/*.py (and tools/eagl/*.py) it imports, recursively."""
    if name in _dep_cache:
        return _dep_cache[name]
    seen, todo = {}, [name]
    while todo:
        n = todo.pop()
        if n in seen:
            continue
        p = next((os.path.join(d, n) for d in (TOOLS, os.path.join(TOOLS, "eagl"))
                  if os.path.isfile(os.path.join(d, n))), None)
        if p is None:
            continue
        seen[n] = p
        for line in open(p, encoding="utf-8", errors="replace"):
            m = re.match(r"\s*from\s+([A-Za-z_]\w*)\s+import\b", line)
            if m:
                todo.append(m.group(1) + ".py")
                continue
            m = re.match(r"\s*import\s+(.+)$", line)
            if m:
                for mod in m.group(1).split(","):
                    mod = mod.strip().split(" ")[0].split(".")[0] if mod.strip() else ""
                    if re.match(r"^[A-Za-z_]\w*$", mod):
                        todo.append(mod + ".py")
    _dep_cache[name] = [seen[k] for k in sorted(seen)]
    return _dep_cache[name]


_sig_cache = {}


def code_sig(script):
    """The packer's code by content: an updated app redoes a step however its files are dated."""
    if script not in _sig_cache:
        h = hashlib.sha1()
        for p in script_deps(script):
            h.update(os.path.basename(p).encode() + b"\0")
            with open(p, "rb") as f:
                h.update(f.read().replace(b"\r\n", b"\n"))
        _sig_cache[script] = h.hexdigest()
    return _sig_cache[script]


def input_sig(pc):
    """The PC files the packers read, by name, size and time: any change, also a mod copied in with
    an older date, redoes the packer steps."""
    key = ("inputs", os.path.normcase(os.path.abspath(pc)))
    if key not in _sig_cache:
        rows = []
        for top in PC_INPUT_DIRS:
            d = find_ci(pc, top)
            for dp, dns, fns in os.walk(d) if d else ():
                dns.sort()
                for fn in sorted(fns):
                    p = os.path.join(dp, fn)
                    st = os.stat(p)
                    rows.append("%s|%d|%d" % (os.path.relpath(p, pc).replace("\\", "/").upper(),
                                              st.st_size, st.st_mtime_ns))
        _sig_cache[key] = hashlib.sha1("\n".join(rows).encode("utf-8")).hexdigest()
    return _sig_cache[key]


def load_stamp(gamedir):
    try:
        with open(os.path.join(gamedir, STAMP), encoding="utf-8") as f:
            d = json.load(f)
        if isinstance(d, dict) and d.get("version") == 1 and isinstance(d.get("steps"), dict):
            return d
    except (OSError, ValueError):
        pass
    return {"version": 1, "steps": {}}


def save_stamp(gamedir, stamp):
    p = os.path.join(gamedir, STAMP)
    with open(p + ".tmp", "w", encoding="utf-8") as f:
        json.dump(stamp, f, indent=1, sort_keys=True)
    os.replace(p + ".tmp", p)


def outputs_state(gamedir, out):
    """None when every recorded output is there at its recorded size, else what is not."""
    for rel, size in sorted(out.items()):
        p = os.path.join(gamedir, *rel.split("/"))
        if not os.path.isfile(p):
            return "%s missing" % rel
        if os.path.getsize(p) != size:
            return "%s changed" % rel
    return None


def step_state(stamp, key, script, pc, gamedir):
    """"ok", or why a packer step has to run."""
    e = stamp["steps"].get(key)
    if not isinstance(e, dict) or not isinstance(e.get("out"), dict):
        return "not made yet"
    if e.get("code") != code_sig(script):
        return "the packer changed"
    if e.get("inputs") != input_sig(pc):
        return "the PC files changed"
    return outputs_state(gamedir, e["out"]) or "ok"


def copy_state(src, dst):
    """"ok", or why a retail file has to be copied again."""
    if not os.path.isfile(dst):
        return "missing"
    if os.path.getsize(dst) != os.path.getsize(src):
        return "size differs"
    if abs(os.path.getmtime(dst) - os.path.getmtime(src)) > TIME_SLACK:
        return "not the retail file's time"
    return "ok"


# ---------------------------------------------------------------- running

def child_env():
    import toolbin
    # UTF-8 both ways: a path with any letters in it (a user folder in Cyrillic) prints, and
    # comes back, as it is; the frozen console program honours it in nfsug_app.py.
    return dict(os.environ, PATH=toolbin.path_with_bins(os.environ.get("PATH", "")),
                PYTHONUNBUFFERED="1", PYTHONIOENCODING="utf-8", PYTHONUTF8="1")


def run_cmd(cmd, log, stop, quiet=False):
    """One command, its output to log line by line (or, quiet, kept and returned). Returns (exit
    code, the last lines). A long quiet stretch gets a "still working" line; Stop is heard within a
    second and kills the command."""
    p = subprocess.Popen(cmd, cwd=TOOLS, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         stdin=subprocess.DEVNULL, text=True, encoding="utf-8", errors="replace",
                         env=child_env(), creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    q = queue.Queue()

    def pump():
        for line in p.stdout:
            q.put(line)
        q.put(None)

    threading.Thread(target=pump, daemon=True).start()
    tail = []
    t0 = last = time.time()
    while True:
        try:
            line = q.get(timeout=1.0)
        except queue.Empty:
            line = ""
        if line is None:
            break
        if line:
            line = line.rstrip()
            tail = (tail + [line])[-8:]
            if not quiet:
                log(line)
            last = time.time()
        elif not quiet and time.time() - last >= HEARTBEAT:
            log("    ... still working (%d s)" % (time.time() - t0))
            last = time.time()
        if stop and stop():
            p.kill()
            p.wait()
            raise Stopped()
    return p.wait(), tail


def missing_tools(need_banks):
    """What this machine lacks to run the packers (an empty list: nothing)."""
    import importlib.util
    import toolbin
    out = []
    if not FROZEN:
        mods = ["numpy"] + (["capstone"] if need_banks else [])
        lack = [m for m in mods if importlib.util.find_spec(m) is None]
        if lack:
            out.append("Python modules %s (pip install %s)" % (", ".join(lack), " ".join(lack)))
    if need_banks:
        for prog in ("dspenc", "vgmstream-cli"):
            if not os.path.isfile(toolbin.find(prog)):
                out.append(prog + (" (build it: cc -O2 -o tools/bin/dspenc tools/src/dspenc.c -lm; the "
                                   "Windows app ships it in bin/)" if prog == "dspenc" else
                                   " (vgmstream.org; the Windows app ships it in bin/vgmstream)"))
    return out


def stage(pc, gamedir, prune=False, log=print, progress=None, stop=None, only=None, list_only=False,
          force=False):
    """Makes the game data folder from the PC game. log(line) gets every line; progress(done,
    total, what) each step; stop() returning True stops within a second (raises Stopped).
    only: a mod_plan() -- just those steps, run whatever their state, no record and no
    unused-file report. list_only: say what is out of date and change nothing.
    Returns 0 when everything the game reads is there and up to date, else 1."""
    sys.path.insert(0, TOOLS)
    # A window stays open between runs: the PC files are looked at afresh each time.
    for k in [k for k in _sig_cache if isinstance(k, tuple)]:
        del _sig_cache[k]
    gamedir = os.path.abspath(gamedir)
    why = check_folders(pc, gamedir)
    if why:
        log(why)
        return 1
    pc = os.path.abspath(pc)
    force = force or only is not None
    problems = []
    todo = []           # list_only: what a run would do
    wanted = set()
    stamp = load_stamp(gamedir) if only is None else {"version": 1, "steps": {}}
    n_steps = 2 + len(GLOBAL_PACKS) + len(STREAMS) * (1 + len(STREAM_EXTRAS))
    done = [0]

    def step(what):
        if stop and stop():
            raise Stopped()
        if progress:
            progress(done[0], n_steps, what)
        done[0] += 1

    def keep(rel):
        wanted.add(os.path.normcase(os.path.join(gamedir, *rel.split("/"))))

    def gd_path(rel):
        return os.path.join(gamedir, *rel.split("/"))

    def record(key, script, outs):
        """A packer step that ran clean: its outputs as they are now."""
        stamp["steps"][key] = {"code": code_sig(script), "inputs": input_sig(pc),
                               "out": {r: os.path.getsize(gd_path(r)) for r in outs}}
        if only is None:
            save_stamp(gamedir, stamp)

    def forget(key):
        if stamp["steps"].pop(key, None) is not None and only is None and not list_only:
            save_stamp(gamedir, stamp)

    def packer(key, label, script, args, required, optional, fail, listed_outs=None):
        """One packer step. required: outputs it must write; optional: outputs it writes when there
        is anything to write; listed_outs(): more outputs it names after it ran (a world's
        sections). Returns True when its outputs are good to use."""
        step(label)
        e = stamp["steps"].get(key)
        st = "forced" if force else step_state(stamp, key, script, pc, gamedir)
        if st == "ok":
            for r in e["out"]:
                keep(r)
            return True
        if list_only:
            todo.append("%s: %s" % (label, st))
            if e and isinstance(e.get("out"), dict):
                for r in e["out"]:
                    keep(r)
            return True
        log("[%s] %s (%s)" % (label, script, st))
        rc, _ = run_cmd([PYTHON, "-u", os.path.join(TOOLS, script), "--pc", pc] +
                        [a.format(gd=gamedir) for a in args], log, stop)
        outs = [r for r in required]
        outs += [r for r in optional if os.path.isfile(gd_path(r))]
        if rc == 0 and listed_outs:
            outs += listed_outs()
        lack = [r for r in required if not os.path.isfile(gd_path(r))]
        for r in outs:
            if os.path.isfile(gd_path(r)):
                keep(r)
        if rc != 0 or lack:
            forget(key)
            problems.append("%s failed (%s) -- %s" % (
                script, "exit %d" % rc if rc else "did not write " + ", ".join(lack), fail))
            log("FAILED   " + problems[-1])
            return False
        record(key, script, outs)
        return True

    if not list_only:
        os.makedirs(gamedir, exist_ok=True)

    # The retail files, as they are.
    step("copying the game files")
    copied = uptodate = 0
    copies = []
    for rel, why in FILES + CARS_FILES:
        if only is None or rel in only["copy"]:
            copies.append((rel, find_ci(pc, rel), why))
    # Every TRACKB as it is (trackworld.c reads its VisibleSections) and every TEX<race>TRACK.BIN
    # (GameFlowLoadingTrackSpecificPart4 0x80049a3c loads "TRACKS\TEX%dTRACK.BIN": the race's
    # TRACK<race>_MAP for the HUD's track map, its skies).
    tdir = find_ci(pc, "TRACKS")
    for fn in sorted(os.listdir(tdir)) if tdir else []:
        u = fn.upper()
        if (u.startswith("TRACKB") and u.endswith(".LZC")) or (u.startswith("TEX") and u.endswith("TRACK.BIN")):
            if only is None or "TRACKS/" + u in only["copy"]:
                copies.append(("TRACKS/" + u, os.path.join(tdir, fn), "a race's track file"))
    for rel, src, why in copies:
        if stop and stop():
            raise Stopped()
        if not src or not os.path.isfile(src):
            problems.append("missing from the PC install: %s (%s)" % (rel, why))
            log("MISSING  %s  (%s)" % (rel, why))
            continue
        size = os.path.getsize(src)
        if size == 0:
            log("empty    %s  (skipped: empty in retail)" % rel)
            continue
        dst = gd_path(rel)
        keep(rel)
        st = "forced" if force and only is None else copy_state(src, dst)
        if st == "ok":
            uptodate += 1
            continue
        if list_only:
            todo.append("copy %s: %s" % (rel, st))
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst + ".tmp")
        shutil.copystat(src, dst + ".tmp")     # the retail time: copy_state() compares it
        os.replace(dst + ".tmp", dst)
        copied += 1
        log("copied   %s  %s bytes" % (rel, format(size, ",")))
    if not list_only:
        log("%d copied, %d up to date -> %s" % (copied, uptodate, gamedir))

    # The front-end / NIS / particle packs.
    for key, label, script, args, outs, fail in GLOBAL_PACKS:
        if only is not None and not only["global"]:
            done[0] += 1
            continue
        packer(key, label, script, args, outs, [], fail)

    # The races' worlds (#67): each stream packed by track_pack.py into TRACKS/<stream>/ (a
    # WORLD<race>.NFSX for each of its races + one .nfsc a section, its skies among them, and the
    # stream's TEXANIM.BIN), then its world objects (#106) and smokeables (#107).
    for stream in STREAMS:
        if only is not None and stream not in only["streams"]:
            done[0] += 1 + len(STREAM_EXTRAS)
            continue
        sdir = "TRACKS/" + stream
        out = gd_path(sdir)

        def world_outs(out=out, sdir=sdir):
            rels = [sdir + "/TEXANIM.BIN"]
            for fn in sorted(os.listdir(out)) if os.path.isdir(out) else []:
                u = fn.upper()
                if u.startswith("WORLD") and u.endswith(".NFSX") and u[5:-5].isdigit():
                    rels.append("%s/%s" % (sdir, fn))
                    rels += ["%s/%s.nfsc" % (sdir, s) for s in world_stems(os.path.join(out, fn))]
            return rels
        # --force: the stamp, not track_pack's own dates, decides when it runs.
        ok = packer("world_" + stream, "the %s world" % stream, "track_pack.py",
                    ["--out-dir", out, "--stream", stream, "--force"], [sdir + "/TEXANIM.BIN"], [],
                    "%s's races have no world" % stream, world_outs)
        if ok and not list_only:
            e = stamp["steps"].get("world_" + stream)
            if e is not None and not any(r.upper().endswith(".NFSX") for r in e["out"]):
                forget("world_" + stream)
                problems.append("track_pack.py wrote no WORLD<race>.NFSX for %s" % stream)
                log("FAILED   " + problems[-1])
                ok = False
        for key, label, script, fn, fail in STREAM_EXTRAS:
            if not ok:
                done[0] += 1
                continue
            packer("%s_%s" % (key, stream), "the %s %s" % (stream, label), script,
                   ["--out-dir", out, "--stream", stream], [], ["%s/%s" % (sdir, fn)],
                   "%s %s" % (stream, fail))

    # The in-game sound banks (#75): every AEMS bank the cars and the race world play (the engines
    # SOUND/CAR_<class>/ENG_UG_<upgrade>, nitrous, skids, turbos, the world's, the garage's FE_MB),
    # converted by abk3ds.py into an .AEM beside its name (aems.c runs them). A bank is redone when
    # its .AEM is missing or changed, its .abk changed, or abk3ds.py (or what it imports) did.
    step("the sound banks")
    sdir = find_ci(pc, "SOUND")
    banks = []
    for sub in sorted(os.listdir(sdir)) if sdir else []:
        u = sub.upper()
        if not (u.startswith("CAR_") or u in SOUND_DIRS) or not os.path.isdir(os.path.join(sdir, sub)):
            continue
        for dp, dns, fns in os.walk(os.path.join(sdir, sub)):
            dns.sort()
            for fn in sorted(fns):
                if fn.lower().endswith(".abk"):
                    src = os.path.join(dp, fn)
                    rel = "SOUND/" + os.path.relpath(src, sdir).replace("\\", "/").upper()[:-4]
                    if only is None or rel + ".ABK" in only["banks"]:
                        banks.append((src, rel + ".AEM"))
    bstate = stamp["steps"].get("banks")
    if not isinstance(bstate, dict) or bstate.get("code") != code_sig("abk3ds.py") or \
            not isinstance(bstate.get("out"), dict):
        bstate = {"code": code_sig("abk3ds.py"), "out": {}, "src": {}}
    bstate.setdefault("src", {})
    redo = []
    for src, rel in banks:
        keep(rel)
        st = os.stat(src)
        sig = "%d|%d" % (st.st_size, st.st_mtime_ns)
        rec = bstate["out"].get(rel)
        dst = gd_path(rel)
        if force or rec is None or bstate["src"].get(rel) != sig or not os.path.isfile(dst) or \
                os.path.getsize(dst) != rec:
            redo.append((src, rel, sig))
    if list_only:
        if redo:
            todo.append("the sound banks: %d of %d to convert" % (len(redo), len(banks)))
    elif redo:
        lack = missing_tools(True)
        if lack:
            problems.append("the sound banks need %s" % "; ".join(lack))
            log("FAILED   " + problems[-1])
            redo = []
        for i, (src, rel, sig) in enumerate(redo):
            dst = gd_path(rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            rc, tail = run_cmd([PYTHON, "-u", os.path.join(TOOLS, "abk3ds.py"), src, "-o", dst],
                               log, stop, quiet=True)
            if rc or not os.path.isfile(dst):
                bstate["out"].pop(rel, None)
                problems.append("abk3ds.py failed on %s: %s" % (rel, " / ".join(tail[-3:])[-300:]))
                log("FAILED   " + problems[-1])
                continue
            bstate["out"][rel] = os.path.getsize(dst)
            bstate["src"][rel] = sig
            log("packed   %s  %s bytes" % (rel, format(os.path.getsize(dst), ",")))
            if only is None and (i % 10 == 9 or i == len(redo) - 1):
                stamp["steps"]["banks"] = bstate
                save_stamp(gamedir, stamp)
    if not list_only:
        log("%d sound bank(s): %d converted" % (len(banks), len(redo)))
        if only is None:
            stamp["steps"]["banks"] = bstate
            save_stamp(gamedir, stamp)

    if progress:
        progress(n_steps, n_steps, "done")
    if only is not None:
        return 1 if problems else 0

    # Files in the data folders that nothing here makes any more (old packs).
    extra = []
    for top in DATA_DIRS:
        d = find_ci(gamedir, top) if os.path.isdir(gamedir) else None
        for dp, _dns, fns in os.walk(d) if d else ():
            for fn in fns:
                p = os.path.join(dp, fn)
                if os.path.normcase(p) not in wanted:
                    extra.append(p)
    for p in sorted(extra):
        if prune and not list_only and not problems:
            os.remove(p)
            log("pruned   %s" % p)
        else:
            log("unused   %s%s" % (p, "" if prune else "  (--prune deletes it)"))
    if prune and problems and extra and not list_only:
        log("not pruned: fix the problems below first")

    if list_only:
        for t in todo:
            log("to do    " + t)
        log("%s (%s)" % ("%d thing(s) out of date" % len(todo) if todo else "everything is up to date",
                         gamedir))
    if problems:
        log("finished with %d problem(s):" % len(problems))
        for p in problems:
            log("  - " + p)
        return 1
    if not list_only:
        log("done: copy %s to the SD card (/NFSUG for the CIA, /3ds/NFSUG for the .3dsx)" % gamedir)
    return 0


def pack_mod(pc, gamedir, mod_dir, name=None, log=print, progress=None, stop=None):
    """Packs a PC mod into <gamedir>/mods/<name> (the module's help). Returns (files written,
    the mod's files the port does not read)."""
    sys.path.insert(0, TOOLS)
    import mod_overlay
    mod_dir = os.path.abspath(mod_dir)
    if not os.path.isdir(mod_dir):
        raise SystemExit("no mod folder: " + mod_dir)
    name = name or os.path.basename(mod_dir.rstrip("\\/"))
    if not re.match(r"^[A-Za-z0-9 _.-]{1,63}$", name) or name.strip(" .") != name or name in (".", ".."):
        raise SystemExit("a mod's name is letters, digits, space, '_', '.' and '-', at most 63, "
                         "not starting or ending with a space or '.': " + name)
    why = check_folders(pc, gamedir)
    if why:
        raise SystemExit(why)
    pc = os.path.abspath(pc)
    if same_or_inside(mod_dir, gamedir) or same_or_inside(gamedir, mod_dir):
        raise SystemExit("the mod folder must not be the game data folder, inside it or around it")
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
            if stage(ov, staged, log=log, progress=progress, stop=stop, only=plan):
                # The mod already on the card (if any) stays as it was.
                raise SystemExit("mod not installed: a step failed (see the log above)")
        if os.path.isdir(out):
            shutil.rmtree(out)  # a folder this tool made: packed again whole
        n = 0
        if os.path.isdir(staged):
            n = mod_overlay.collect(staged, gamedir if os.path.isdir(gamedir) else None, out, mod_dir)
            # The scratch folder's own files, which the game does not read from a mod.
            for fn in ("nfsug_config.txt", STAMP):
                if os.path.isfile(os.path.join(out, fn)):
                    os.remove(os.path.join(out, fn))
                    n -= 1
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
        try:
            mod_overlay.remove(ov)
        finally:
            shutil.rmtree(work, ignore_errors=True)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Makes the 3DS port's game data from your PC copy.")
    ap.add_argument("--pc", default=PC, required=PC is None,
                    help="the PC game's folder (the one Speed.exe is in)")
    ap.add_argument("--gamedir", default=default_gamedir(), help="the data folder to make")
    ap.add_argument("--list", action="store_true", help="say what is out of date and change nothing")
    ap.add_argument("--force", action="store_true", help="redo every step, up to date or not")
    ap.add_argument("--prune", action="store_true", help="also delete files the build no longer reads")
    ap.add_argument("--mod", help="pack this PC mod folder into <gamedir>/mods instead")
    ap.add_argument("--mod-name", help="the mod's folder name under mods/ (default: the mod folder's)")
    a = ap.parse_args(argv)
    for f in (sys.stdout, sys.stderr):
        try:
            if f.encoding and f.encoding.lower().replace("-", "") != "utf8":
                f.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
    try:
        if a.mod:
            pack_mod(a.pc, a.gamedir, a.mod, a.mod_name)
            return 0
        return stage(a.pc, a.gamedir, a.prune, list_only=a.list, force=a.force)
    except (KeyboardInterrupt, Stopped):
        print("stopped")
        return 1


if __name__ == "__main__":
    sys.exit(main())
