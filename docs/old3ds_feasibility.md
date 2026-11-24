# NFSUG-3DS on the Old 3DS / 2DS: feasibility without content cuts

Research only (2026-11-12). Nothing in the port was changed or built, and no emulator was started.
Every claim is tagged **VERIFIED** (read in a file or measured, with the location) or
**ESTIMATED** (my arithmetic or judgement, with the assumption stated).
Paths are relative to the repo root; `%APPDATA%\Azahar\sdmc\` is the emulator's SD card.
`../NFSHP2-3DS` and `../NFSU2-3DS` are the sibling projects.

## 1. Verdict: not feasible without cuts

**Not feasible as a no-cuts port; feasible only as a separate, reduced Old 3DS build (heavy work).**
A race here has to hold PC track data that is 289 MB on disk (98 files, `PC Files/Tracks`, sizes
only). The 3DS port decodes textures to 16-32 bit RGB on load and keeps them in the GPU-visible
linear heap. The best an Old 3DS can grant a CIA is 96 MB total (`SystemMode: 96MB`), with the
HOME Menu killed, and that has to cover code, the malloc heap, the linear heap, the audio and movie
buffers and the race's cars. The sibling NFSHP2-3DS measured this exact situation: its race needed
about 43 MB of heap plus 46 MB of linear heap, and that was already too much for 64 MB, with
"little to spare" at 96 MB. UG1 has more textures per track than HP2. The CPU gap is the second
blocker: 268 MHz with no L2 is about a third of the clock, and probably worse on memory-bound code
(ESTIMATED). The Old 3DS also has one usable game core against the two the port uses now.
The path that could work is texture re-compression (ETC1) plus streaming, but ETC1 is lossy,
so it is a texture-quality cut. The memory part is hard to do with zero visible loss, and the CPU
part has no hardware measurement behind it yet. Neither project has ever run a race on Old 3DS
hardware.

Two corrections to the task brief, both VERIFIED:

- The Old 3DS is **not** limited to 64 MB. `3DS Files/meta/app.rsf:66` asks for `SystemMode: 96MB`
  and the siblings logged a 98304 KB region on Old 3DS in Azahar's model
  (`../NFSU2-3DS/HANDOFF.md:5475`). Only the .3dsx under the Homebrew Launcher is stuck with the
  launcher's 64 MB (`../NFSHP2-3DS/docs/formats/new3ds-mode.md:95-101`). On a real Old 3DS the
  96 MB grant has never been confirmed (`../NFSU2-3DS/HANDOFF.md:5778-5783`, "unverified Old3DS half").
- The port does **not** use the MVD hardware decoder today. `mvd:STD` is only listed as a service
  (`app.rsf:223-226`); `grep -i mvd "3DS Files/source"` hits only a comment in `madplay.c`. Movies
  are a software EA MAD decoder plus Y2R colour conversion (`madplay.c:1-45`, `HANDOFF.md:128`
  "MVD (#86) stays on hold"). So a missing MVD is not a blocker. The decode cost is.

The port refuses an Old 3DS at boot: `main.c:1578-1590` (`APT_CheckNew3DS`, message, START to quit),
and `CONTINUE.MD:41` says "New 3DS only. No original 3DS / 2DS fallback".

## 2. Hardware gap table

| Feature | Old 3DS / 2DS | New 3DS | What the port relies on today (evidence) | Tag |
|---|---|---|---|---|
| App memory | 64 MB (prod), up to 96 MB (`96MB` dev1 mode, HOME Menu killed, 12 MB system) | 124 MB or 178 MB (`SystemModeExt`) | Requests 96 MB / 178 MB, `app.rsf:66,106`. The grant table is in `../NFSU2-3DS/HANDOFF.md:5418-5425`. A New 3DS XL really reported 178 MB (`../NFSU2-3DS/HANDOFF.md:5648`). | VERIFIED (New); Old 96 MB never seen on hardware |
| Heap split | same code | same code | `heapcfg.c:134` malloc heap asks for 28 MB. The linear heap takes the rest, capped at one 128 MB FCRAM bank, with a 4 MB step-down retry (`heapcfg.c:143-145`). Stock libctru would cap linear at 32 MB (`heapcfg.c:7-25`). | VERIFIED |
| CPU clock | 268 MHz | 804 MHz | `app.rsf:113` `CpuSpeed: 804MHz`, and `osSetSpeedupEnable(true)` at `main.c:1570`. Nothing in the port is written for 268 MHz. | VERIFIED |
| L2 cache | none | 2 MB | `app.rsf:114` `EnableL2Cache: true`. The siblings call it out as the New 3DS's own (`../NFSHP2-3DS/docs/formats/new3ds-mode.md:17`). | VERIFIED |
| Usable cores | core 0 (game) plus core 1 (syscore, capped; HP2 notes 80% via `APT_SetAppCpuTimeLimit`). No core 2/3. | cores 0, 1 plus core 2 (`CanAccessCore2`) | `app.rsf:73` `AffinityMask: 3`, `app.rsf:78` `MaxCpu: 80`, `app.rsf:120` `CanAccessCore2: true`. Core 2 runs the movie worker (`madplay.c:597-604`, `threadCreate(..., 2, ...)`) and the audio stream thread (`audio.c:1314`, falls back to `-1` if refused, `audio.c:1318`). The packet thread is on the game's core (`audio.c:926`, `-2`). | VERIFIED |
| Hardware video (MVD) | absent | present | Listed in `app.rsf:226` but unused. Software MAD + Y2R is used instead (`madplay.c:35-45`). Y2R exists on both models. | VERIFIED |
| C-stick | absent | present | `main.c:861` `hidCstickRead`, then `miniworld.c:414-425` (C-stick look, deadzone). **L/R already also turn the camera** (`miniworld.c:428-437`), so the backdrop has a fallback. `ZL`/`ZR`: none found in this port's sources yet (races are not ported). In UG2 they were the accelerate/brake slots (`../NFSU2-3DS/HANDOFF.md:11810-11824`), which is why that project decided "OG 3DS is prohibited". | VERIFIED |
| GPU (PICA200) | same | same | `docs`: HP2 states "The GPU is the same on both" (`../NFSHP2-3DS/docs/formats/new3ds-mode.md:102-103`). | VERIFIED (sibling doc) |

## 3. Memory budget

### 3.1 What exists now (front end), VERIFIED
Staged data in `%APPDATA%\Azahar\sdmc\3ds\NFSUG\` (du, 2026-11-12):

| Dir | Size | Notes |
|---|---|---|
| FRONTEND | 6.9 MB | `FRONTB.LZC` 4.18 MB, `FE_ROAD.NFSC` 2.38 MB, `FE_SKYLINE.NFSC` 0.51 MB |
| GLOBAL | 6.6 MB | `DYNTEX.BIN` 4.68 MB, `GLOBALB.LZC` 0.97 MB, `HUDTEX.BIN` 1.05 MB |
| MOVIES | 34 MB | the PC set is 189 MB (`PC Files/Movies`) |
| SNDSTREAMS | 134 MB | streamed from SD, not resident |
| LANGUAGES / SOUND | 0.7 / 0.1 MB | `FE_COMMON_MB.ABK` decodes to 404 KB PCM16 |

Boot log (`%APPDATA%\Azahar\sdmc\nfsug_debug.txt`, build 2026-11-12 23:48): the front end loads
FRONTB 537 textures, DYNTEX 102, HUDTEX 88, GLOBALB 83, plus the road, skydome, skyline and wheel
models. `FE_ROAD.NFSC` alone: 9216 verts, 63 textures, 1995 KB of textures.
The log has **no memory line**: no `appRegion` / `linearFree` figure is logged for this port yet, so
a peak front-end figure is not measured. (It is logged by the sibling's `initPlatformPerf`; this
port's copy may not print it. I did not run anything to check.)

### 3.2 How data is held (the multiplier), VERIFIED
- Front-end textures are decoded from DXT to RGBA8 or RGB8 (`texpack.c:704-810`, upload at
  `texpack.c:985`), with up to two mip levels (`texpack.c:960-975`). That is 4x (DXT1: 8 B per
  4x4 block, 0.5 B/texel → 4 B/texel RGBA8) to 8x larger than the DXT source for opaque art.
  RGB8 (3 B/texel) is used when no pixel has alpha (`texpack.c:960-964`).
- Baked models use RGB565 / RGBA4 (2 B/texel), `model3d.c:183`.
- Vertices are 32 bytes: `float3` position + `float3` colour + `float2` uv (`model3d.c:269-271`).
  FE_ROAD's 9216 verts = 288 KB; HP2 reported 176,505 indexed vertices on one track (≈5.6 MB at
  this layout) (`../NFSHP2-3DS/CONTINUE.md:2380`).
- Nothing is compressed on the GPU (no ETC1 anywhere): `grep ETC1 "3DS Files/source"` finds nothing
  that creates a texture.

### 3.3 What a race needs
PC track data in `PC Files/Tracks` (sizes only; I did not open the files):

| Group | Files | Total |
|---|---|---|
| `STREAML1R*.BUN` (route streaming bundles) | 36 | 246.6 MB (`STREAML1RA.BUN` alone is 92.4 MB; RB 30.7, RC 28.5, RE 21.2, RX 16.7) |
| `TEX*TRACK.BIN` (per-race textures) | 31 | 29.6 MB |
| `TRACKB*.lzc` (per-race geometry bundles) | 31 | 11.9 MB |

(VERIFIED sizes.) Only a part of one route is needed per race, but the table gives the scale: a
single route bundle is bigger than the Old 3DS's entire grant.

Estimates for one race (ESTIMATED; assumptions listed):

- **Track textures**: `TEX1001TRACK.BIN` is ~0.97 MB and the average is 0.96 MB (29.6 MB / 31) on disk.
  If these are DXT like the front-end packs and are decoded to RGBA8 the way `texpack.c` does,
  4-8x gives about 4-8 MB per route for the base set. UG2/HP2 tracks held much more because of the
  streamed section textures. HP2's scenery: 330 textures were 27.3 MB as RGBA8 (`../NFSHP2-3DS/CONTINUE.md:5445-5446`).
  UG1's streamed bundles are larger than the per-race bundle, so **20-30 MB of track textures is
  a plausible working set**. I have not parsed `STREAML1R*.BUN`, so this is a judgement.
- **Geometry**: HP2's 932 solids = 10.3 MB as triangle lists (same source). UG1's city scenes are
  denser: **8-15 MB**.
- **Cars**: `PC Files/Cars` is 505 MB for the whole game. A race needs the player plus up to 3
  opponents plus traffic, tens of MB if every texture is RGBA8 (car textures decoded the same way).
  Not measured here.
- **Audio**: engine banks and ndsp buffers in linear memory (`heapcfg.c:7-14` says ndsp lives in the
  linear heap). Unmeasured.
- **Fixed**: code + bss + libraries, C3D command buffers, render targets (top target has its own
  depth buffer, `main.c:1598`), Y2R movie textures, the 28 MB malloc heap.

**Comparison with what actually happened in HP2** (VERIFIED, `../NFSHP2-3DS/HANDOFF.md:14575-14583`
and `new3ds-mode.md:95-101`): the race needed ~43 MB heap + 46 MB linear = ~89 MB, a 64 MB
launcher run died in `bMalloc`, and a 96 MB CIA was judged as "little to spare once the AI's and
the cops' cars load". UG1 has no race implementation yet, so there is no UG1 figure at all. All of
the above says that **~96 MB, minus ~15-25 MB for code/system/audio, minus what HOME Menu
termination does not give back, is a tight or negative budget for a no-cuts UG1 race** (ESTIMATED).

NFSU2-3DS (the closest game) streams the world in sections with a purpose-built arena:
`linarena.c` takes one linear block "sized to its budget" (53.7 MB in Azahar,
`../NFSU2-3DS/HANDOFF.md:12753`). Its arena climbed 1.6 → 9.4 → 24.8 MB in the front end alone before a
fix (`../NFSU2-3DS/HANDOFF.md:7651`). A 53.7 MB world arena leaves ~40 MB on a 96 MB Old 3DS for
everything else. The UG2 port is New 3DS only; no UG2 Old 3DS track run exists. The `linarena`
here is the same code, copied (`linarena.h:1-3`), and is not yet used by a race.

## 4. CPU / GPU budget

### What is measured (VERIFIED, Azahar, host CPU)
- Front end and backdrop run at 60 fps in Azahar (`HANDOFF.md:55,154`).
- `na_boot.mad`: 512x256, 33.367 ms/frame (the clip's frame time), decoded on core 2, y2r into
  RGB565 (`nfsug_debug.txt`, `[movie]` line).
- Movie decode on the *main* thread cost **21 ms/frame on average, 36 ms worst** for `e3_title`
  out of a 33.4 ms frame, and 205 of 468 frames were dropped (`madplay.c:15-17`, Azahar 2026-11-12).
  With the worker on core 2: 0 of 390 dropped (na_boot), 0 of 544 (PSA), 0 of 2426 (e3_title), SD
  read ~2 ms/frame (`HANDOFF.md:127-128`).
- Sibling HP2's equivalent (VP-style software decode): 2.7 ms read + 17 ms decode + 5.4 ms convert
  on a main-menu frame, worst clip 29 ms, "on Azahar" (`../NFSHP2-3DS/CONTINUE.md:3305-3307`).
- **Azahar runs ARM11 code on the host CPU at host speed. These numbers do not predict real 3DS
  speed.** The port has no 804 MHz hardware measurement for UG1 at all (hardware "not yet tested",
  `HANDOFF.md:341`).

### Scaling to 268 MHz without L2 (ESTIMATED)
- Clock alone: ×3.0. Without L2, memory-bound code (video decode, DXT decode, memcpy, swizzle) is
  worse: I assume ×3 to ×5. This is a guess, not a measurement. The load probe in
  `main.c` (`initPlatformPerf`) would show L2 on/off on hardware (`app.rsf:110-112`).
- Movie decode: if 17-21 ms/frame on the host-scale number were the New 3DS figure, 268 MHz would
  give 50-100 ms/frame against a 33 ms budget. The Old 3DS has only one core free for the
  decoder (the app gets up to 80% of the syscore, i.e. ~27 ms of each 33 ms,
  `../NFSHP2-3DS/CONTINUE.md:3307`), and the audio decode and loader share it. So at 30 fps, a
  software MAD decoder would play at roughly **one third to one half speed** (ESTIMATED), or
  drop frames. The retail catch-up rule (`madplay.c:5-11`) is implemented and would drop frames
  rather than slow down, but the picture quality is then not "no cuts".
- Race frame: unknown. The race renderer does not exist yet. HP2's published numbers are 30 fps
  on a New 3DS race (`../NFSHP2-3DS/TASKS.md:5653`, "real hardware, and an Old 3DS's core 1, are
  unmeasured"). A CPU bound race at 30 fps on 804 MHz would need a 3-5x speed-up to hold 30 on an
  Old 3DS, which is not reachable without lowering what is drawn.
- GPU: the PICA200 is identical on both models (sibling doc, see table), so fill rate is not the
  gap. The CPU (command building, culling, animation, physics, AI, audio decoding) is.

### Work on extra cores today (VERIFIED)
| Work | Core | Evidence |
|---|---|---|
| Movie decode + Y2R | 2 (New 3DS only) | `madplay.c:597-604` |
| Audio stream/decode (music, EA-XA) | 2 | `audio.c:1314`, log line "audio: streaming thread on core 2" |
| Audio packet voices | game core | `audio.c:926` |
| Debug log writer | any (`-1`) | `dbglog.c:303` |
| Game, render, input | 0 | `app.rsf:67`, `IdealProcessor: 0` |

On an Old 3DS, core 2 refuses; the code falls back to `-1` (`madplay.c:605-608`,
`audio.c:1318`), which puts the movie decoder, audio decode and game on core 0/1 together.

## 5. Prior evidence from the sibling projects

### NFSHP2-3DS (VERIFIED, quoted from its docs)
- The user's Old 3DS ran the .3dsx. The launcher gave a 31.8 MB heap and a 31.8 MB linear heap.
  Holding R to start the race loaded TRACKB12, ran the heap out (bMalloc abort) and dropped back
  to the launcher. "The race needs about 43 MB of heap and 46 MB of linear heap."
  (`../NFSHP2-3DS/HANDOFF.md:14575-14583`; `docs/formats/new3ds-mode.md:80-103`).
- The CIA would not install on that Old 3DS either (same sources). The doc attributes that to
  memory/system mode but gives no cause beyond "that Old 3DS would not install the CIA".
- The 96 MB CIA mode was judged to have "little to spare once the AI's and the cops' cars load".
- Asked about a lower-detail mode for the Old 3DS, the user chose "New 3DS only, for good"
  (`HANDOFF.md:14582-14584`; `TASKS.md:2151-2157`; `CONTINUE.md:2374-2377`, 4600-4602).
  The boot gate was verified on that Old 3DS on 2026-10-19 (`TASKS.md:2156`).
- Track memory had been designed against the Old 3DS: "The track fits the Old 3DS's linear heap...
  about 68 MB", true before the race grew (`CONTINUE.md:5443-5448`).
- CPU: "268 MHz without the L2 cache, a third of the New 3DS's" and the dearest movie "will play a
  little slow there" (`new3ds-mode.md:102`, `CONTINUE.md:3307`). The Old 3DS CPU claim was never
  measured.
- Tuning note: "There is no larger mode [than 178 MB]" and the race used ~45 MB of malloc heap
  (`HANDOFF.md:17175-17181`).

### NFSU2-3DS (VERIFIED)
- It started as a both-models port: one build, 96 MB on Old and 178 MB on New "verified on both
  models" **in Azahar** (`HANDOFF.md:5412-5413`, `5473-5475`). The Old 3DS half was never confirmed
  on hardware (`HANDOFF.md:5778-5783`).
- It had Old 3DS branches: `texBaseLevel 1` (skips the top mip level) on Old 3DS
  (`HANDOFF.md:9617`), a decode thread pinned to core 0 on Old 3DS (`HANDOFF.md:2541-2545`) and
  `APT_SetAppCpuTimeLimit(80)`.
- The user then decided "OG 3DS is prohibited. N3DS-exclusive port" (`HANDOFF.md:11882-11890`),
  mostly over ZL/ZR on the controls, and set a standing rule (TASKS #264). Those Old 3DS branches
  are now "dead by policy".
- Its heap lesson applies: libctru would cap the linear heap at 32 MB; the port replaced
  `allocateHeaps` (`../NFSU2-3DS/HANDOFF.md:5445-5460`), and a world arena needs a single block
  (`linarena.h:9-34`).

## 6. What it would take without cuts

"No cuts" means: same tracks, cars, textures, draw distance, audio, movies. Where a technique below
changes pixels (ETC1) it is a quality cut and says so.

| Item | What it does | Effort | Risk | Blocker? |
|---|---|---|---|---|
| **Stream the world in sections** (UG2-style arena) | Keep only the nearby sections resident; `linarena.c` and its compaction already exist (`linarena.h:9-34`) | **High**: UG1 section format (`STREAML1R*.BUN`) not parsed yet (TASKS #55 open), plus a loader that must fit a 96 MB total | High: SD latency on a 3DS SD card, hitches (HP2 spent a whole session on mid-race hitches, `../NFSHP2-3DS/HANDOFF.md:17185`) | Possible blocker: draw distance is part of "no cuts". A shorter streaming radius is a draw distance cut. |
| **Keep textures compressed, ETC1 / ETC1A4** | 4 bpp (ETC1) or 8 bpp with alpha vs 32 bpp RGBA8: 4-8x less linear memory | Medium: offline transcoder in `tools/` (the port already has DXT→RGBA in `texpack.c:704`, `tools/dxt_transcode.py`), loader change, mip handling | Medium-high: **ETC1 is lossy and not the same as DXT**; users will see banding/blockiness on flat or alpha textures. HP2 explicitly rejected it for this reason (`../NFSHP2-3DS/HANDOFF.md:17170` "ETC1 is lossy"). | Not a hard blocker; **a visible texture-quality cut**. DXT is not a GPU format on PICA200, so some re-encode is unavoidable. RGB565/RGBA4 (what `model3d.c:183` uses) is also lossy. |
| **LZ4 / JDLZ on load** | Smaller disk reads, faster SD | Low: `lz4dec.c` and `jdlz.c` are already in the tree | Low | No. It helps load time, not RAM, because the output must still be resident. |
| **Smaller vertex formats** (`float3+float3+float2` = 32 B → `short`/`ubyte` = 12-16 B) | 2x less vertex memory and bandwidth | Medium: change `model3d.c:269-271`, the pica shader (`scene.v.pica`) and the baker | Low-medium: precision loss on large tracks unless chunk-local offsets are used | No, and it is lossless if quantisation is done in section-local space. |
| **Indexed meshes** | HP2 went from 401,385 list vertices to 176,505 | Low-medium | Low | No (already used by HP2, `../NFSHP2-3DS/CONTINUE.md:2380`). |
| **CPU optimisation** (NEON-less VFP/ARM11: culling, batching, fewer state changes, animation) | Needed: 3-5x on an Old 3DS is not just tuning | **Very high**, unbounded | Very high | **Likely hard blocker for a no-cuts 30 fps**: AI, traffic, physics, particles, audio at a third of the clock without L2 (ESTIMATED, no race exists to measure). |
| **Movie path** | Software MAD is already the only path (no MVD in use) | Medium: hand-optimise `mad.c` for ARM11 (HP2 did, `../NFSHP2-3DS/CONTINUE.md:3300-3305`), or transcode movies offline to a cheaper codec and re-encode | Medium: re-encoding is a quality change; hardware H.264 (MVD) is New 3DS only, so no hardware fallback exists | Probably a blocker for "same movies at same frame rate"; frame drops would be the cost. |
| **Alternate controls for C-stick / ZL / ZR** | L/R already turn the camera (`miniworld.c:428-437`) | Low: remap | Low | No, but ZL/ZR races on Old 3DS (accelerate/brake) need a binding policy (UG2 hit exactly this, `../NFSU2-3DS/HANDOFF.md:11824`). Circle Pad Pro is not an option for 2DS. |
| **Per-model memory config** | Already: `SystemMode 96MB` / `SystemModeExt 178MB` in one build | Done | Medium: the 96 MB mode kills HOME Menu; confirmed Old 3DS install failure in HP2 is unexplained | Open question (Section 7). |

Hard blockers (ESTIMATED):
1. **Working set versus 96 MB.** If a race's resident set (cars + textures at today's RGBA8-style
   decode + geometry + audio) exceeds about 70 MB, it cannot be loaded without ETC1/lower-resolution
   textures or a shorter draw distance. Either is a cut. HP2's 89 MB was already over.
2. **CPU.** 268 MHz, no L2, and one free core. No UG1 race exists, so the real figure is unknown, but
   the movie decode alone is the order of magnitude above budget.
3. **Process.** Both siblings explicitly dropped Old 3DS after trying.

## 7. Open questions that need a hardware test

Each needs an Old 3DS / 2DS and a build with logging; none can be answered from Azahar.

1. Does a CIA with `SystemMode: 96MB` install and run on a real Old 3DS? HP2's CIA would not
   install on the user's Old 3DS and the cause is not recorded
   (`../NFSHP2-3DS/docs/formats/new3ds-mode.md:100-101`). What does `RESLIMIT_COMMIT` report?
2. How much linear memory does `heapcfg.c` actually obtain on an Old 3DS (`g_heapInfo.linearGot`)?
   Needs the boot line this port should log.
3. Real decode ms/frame for `na_boot.mad`, `PSA.mad`, `e3_title.mad` on core 0 with 80% core 1, on
   Old 3DS versus New 3DS at 804 MHz. (Does the movie play at speed? `madplay.c` stats.)
4. Real New 3DS ms/frame for the front-end backdrop and a first race build, to scale from a
   hardware baseline instead of Azahar's.
5. The L2 on/off cost on the same code (the load-latency probe described at `app.rsf:110-112`),
   to replace my ×3-5 assumption.
6. Peak linear + malloc use of a full race (cars, track, audio) on New 3DS, with the numbers
   `linarena_*` already exposes: this decides whether 96 MB is in reach at all.
7. Whether killing the HOME Menu (12 MB system region) is acceptable on a 2DS (software keyboard,
   `../NFSU2-3DS/HANDOFF.md:1150`, #112).

## Summary of the recommendation
Do not promise an Old 3DS port with no cuts. If wanted later, treat it as a separate reduced
build, decided after (a) a New 3DS race measures its real working set and frame time, and (b) a
cheap hardware test (item 1 and 3 above) shows the CIA installs and the movie decoder's real
speed. Until then the existing boot gate (`main.c:1578`) is the honest behaviour.
