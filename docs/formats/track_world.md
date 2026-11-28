# Track world formats (UG1 PC data, checked against Speed.elf)

What a race needs from `Tracks/`: the resident TRACKB, the region and per-race streams, and
what the port makes of them. TASKS.md #67. Code: `tools/track_pack.py` (packer, its docstring
has the scenery records in full), `3DS Files/source/trackworld.c` (paging, visibility, the grid),
`3DS Files/source/topology.c` (the road surface). Checked 2026-11-14.

## TRACKB&lt;race&gt;.lzc

One JDLZ block (docs/formats/lzc.md) around a chunk stream; PC is little-endian. The chunks
the port reads:

| Chunk | Loader (Speed.elf) | What |
|---|---|---|
| 0x34107 | TrackStreamer::Loader 0x80042b94 | section table, 0x38-byte TrackStreamingSection (GC 0x34) |
| 0x34108 | TrackStreamer | three u32 sizes: TRACKB's resident part, STREAM&lt;region&gt;.BUN, STREAM&lt;region&gt;_&lt;race&gt;.BUN |
| 0x34130..0x34134 | TopologyTree::Loader 0x8003d0e0 | the road surface (below) |
| 0x34146 | LoaderTrackGeometry 0x8003dddc | TrackPositionMarkers (below) |
| 0x80034150 | VisibleSectionManager::Loader 0x80046d90 | boundaries, drivable sections and what each sees (trackworld.c's header) |

### TrackStreamingSection (0x38)

+0x00 char[8] name ("A1"; letter = hundreds, A1 = 101, Z17 = 2617), +0x08 u16 number, +0x0a u16
(unknown), +0x0c status, +0x10 u32 **file index**, +0x14 offset, +0x18 length, +0x1c resident
length, +0x20 id. Record 0 is "--" (index 0). The file index picks TrackStreamer's name at
this + 0x14 + 0x40 * index (LoadSection 0x80043248); Init 0x80043110 copies the region stream's
name to index 1 and the per-race stream's to index 2. L1RA's 400 sections are all index 1; every
other region has exactly one index-2 section (Y0, number 2500) in `STREAM<region>_<race>.BUN`,
holding only a TPK (0xb3300000) and a 0xb0300100 chunk.

A stream's races are the TRACKBs whose 0x34108 second size equals the stream's size:

| Stream | Races |
|---|---|
| L1RA | 1001-1008, 1102-1109 (400 sections, all region) |
| L1RB | 1201, 1206, 1210, 1214, 1301-1304 (110 region sections) |
| L1RC | 1202, 1305-1308 (72) |
| L1RE | 1207 (80) |
| L1RX | 1099 |

(`tools/stage.py` STREAMS lists each stream's races.) Within a region, no texture hash has
different pixels in different races, so a region's textures are shared.

### TrackPositionMarker (0x34146)

0x30 each from (chunk + 0x17) & ~0xf; the chunk is nested (recurse into IDs with the top bit).
+0x08 u32 NameHash (bStringHash: h = h * 33 + c from 0xffffffff), +0x0c Param (the grid slot),
+0x10 bVector3 position, +0x20 u16 bAngle (65536 a turn; heading (cos, sin)).
CalculateRacerPositions 0x80020d34 (InitCars 0x80021128 asks for 4) takes
"ForwardStartingPosition" (TheRaceParameters +4 == 0) or "BackwardStartingPosition" markers by
Param 0..3; if any is missing it lays all four out along the track path instead (not yet). With
TheRaceParameters +0x58 (or r13 - 0x7a54) set it moves the players' slots along the track path
(+0xd8; not yet). Then each slot's z is TopologyCoordinate::GetElevation (one coordinate for
all four). InitCars gives start position p (DriverInfo +3, 1..4) marker p - 1; the player's p is
TheRaceParameters +0x40 (4), swapped by RandomizePlayerStartPositions 0x800c27b0 with driver
bRandom(1 + opponents). Race 1001 forward slot 0: (1685.4,
-456.4, 63.5), bAngle 3112; the road under it is 63.527.

Other marker names (GetTrackPositionMarker(name, i) 0x8003b7e0 = the i-th of that name in file
order): Race::FigureOutBoundaries 0x80035ed4 takes "ForwardStartLine" / "BackwardStartLine",
"SplitTimeBoundary1".."3" and, on point-to-point races (TheRaceParameters +0x24 = TrackInfo
+0x69: sprints and drags), "ForwardFinishLine" / "BackwardFinishLine" (the one whose Param is
TheRaceParameters +0x54, the drag length, else the first); each line is the track path percent
(x 100) at the marker, or a fixed percent if it has none (start 5, splits start + 33 / + 66,
finish start + 95). PC 1001 / 1003: both start lines and splits 1-2; sprints add finish lines;
drags (1201) have finish lines at Param 0 and 1; drift 1301 only ForwardStartLine.

### 0x80034147: track paths (TrackPathManager::Loader 0x80040c14; trackpath.c)

A nested chunk with three children back to back (the loader does not check their ids). Each
child's data starts right after its 8-byte header (no 0x10 alignment); counts = size / record.
1. TrackPath[] (0x28): +0 u8 ?, +1 u8 closed (a loop: cyclic spline, else extrapolated ends),
   +2 s16 first point, +4 s16 end (one past the last), +6 s16 count, +8 f32 distance at the
   path's start, +0xc f32 track length (path 0's is the race length), +0x10 f32 track metres per
   spline metre, +0x14 vec2 first point, +0x1c vec2 last point, +0x24 u32 0 (QuickSpline* at run
   time). A closed path's points are followed by one more, a copy of the first at distance 0.
2. TrackPathPoint[] (0x14): +0 vec2 pos, +8 s8 path, +9 u8 ?, +0xa s16[3] neighbour points (-1
   none), +0x10 f32 track distance.
3. TrackPathZone[] (0xb4), sorted by type: +0 s32 type (0 NO_WRONG_WAY, 1 WRONG_WAY, 2 RESET,
   3 RESET_TO_POINT, 4 TRAFFIC_DENSITY, 5 TUNNEL, 6 DRIFT_GATE, 7 DRIFT_HOT_SPOT, 8 TUTORIAL,
   9 SHORTCUT, 10 STREAMER_PREDICTION; names at 0x802b6658), +4 vec2 reset position, +0xc vec2
   reset heading, +0x14 f32 resets only below this speed (0 always), +0x18 s8 race direction (0
   forward, 1 backward, -1 both), +0x19 u8 ?, +0x1a u16 visit info (run time), +0x1c f32[3]
   track distances (length - d on reverse races), +0x28 / +0x30 vec2 bbox min / max, +0x38 s32
   vertex count, +0x3c vec2[8] outline, +0x7c s32[14] per type (TRAFFIC_DENSITY: min / max
   distance pairs per density).
Init 0x80040964 builds one QuickSpline per path through its points (Overhauser basis),
calibrated with 16 chords a span; distance = spline arc length x (+0x10) + (+0x8), and
percent = distance / length. SetReverseTrackDirection 0x8004114c (TheRaceParameters +4) mirrors
the distances. PC 1001: 1 closed path, 4410.57 m, 100 points, 45 zones; 1003: 3318.27 m, 31
points, 36 zones; the sprints and drags are open paths; every PC race has one path.

### The road surface: TopologyTree (0x34130..0x34134)

| Chunk | Start | Record | Contents |
|---|---|---|---|
| 0x34130 | (chunk + 0x17) & ~0xf | 8 | quadtree node: u16 child[4], node 0 the root |
| 0x34131 | aligned | 0x10 | 32 m square: bVector2 corner, u32 first, u32 count (into 0x34133) |
| 0x34132 | chunk + 8 | 0x20 | TopologyTreePolygon |
| 0x34133 | chunk + 8 | 2 | u16 polygon index |
| 0x34134 | aligned | 0x20 | bounds: bVector3 min, bVector3 max (padded to 0x10 each) |

TopologyTreePolygon (0x20): +0 u8 "collected" (runtime), +1 u8 box selector (min x =
x[s & 3], min y = y[(s >> 2) & 3], max x = x[(s >> 4) & 3], max y = y[(s >> 6) & 3]), +2 s8
TerrainType, +3 u8 flags, +4 s16 z base, +6 s16 slot (runtime; the loader sets 0xffff),
+8 s16 x[4], +0x10 s16 y[4], +0x18 s16 z[4].
- x, y = (s16 &lt;&lt; 13) / 65536 = s16 / 8 m. z = (z16 * 0x100 + base * 0x10000) / 65536,
  times 4 with flag 0x04.
- Flag 0x10: a quad (4 vertices), else a triangle. Flags 0x02 and 0x08 put a polygon in the
  second and third groups of a coordinate's list; GetElevation reads only the first (neither).
  Flag 0x01: never cached as the polygon stood on.
- Normal = normalise((v1 - v0) x (v2 - v0)), d = n . v0 (TrackPolygon::__ct 0x8003b814).

The quadtree covers -16384..16384 m from (-16384, -16384), ten levels; at level L the split is
(1 &lt;&lt; L) * 16 m from the node's corner (bit 0 x, bit 1 y), level 1's children are squares
(GetSquare 0x8003d5c8). Race 1001: 315 nodes, 516 squares, 12,253 polygons, 17,158 indices.

TopologyCoordinate (0x2c0, one per asker) keeps the polygons near its last point:
SetInterestBBox 0x8003c268 rebuilds the list (at most 160, BuildTrackPolygons 0x8003da2c over
every 32 m square of the box) when the point's +-8 m box leaves the +-8.5 m box it was built for.
GetElevation 0x8003c598: the polygon last stood on while strictly inside it (GetAmountOutside
0x8003bb94 &lt; 0, the largest edge function); otherwise the highest road polygon under (x, y)
below z + 1, else the highest at all; the polygon found moves to the front of the list. A miss
returns z unchanged, terrain 1 and normal (0, 0, -1). Wheel::CheckTerrain 0x80193f70 turns a
miss into -10000 and then a distance of -100 (terrain 0).

The road polygons cover the drivable streets only: walking off a street misses.
`tools/src/topology_test.c` runs GetElevation on a PC TRACKB on the host.

## The port's files (tools/track_pack.py, run by tools/stage.py)

- `TRACKS/TRACKB<race>.LZC`: copied as is (trackworld.c reads the chunks above from it).
- `TRACKS/<stream>/<stem>.nfsc`: each section's scenery as one .nfsc v3 model (scene_pack.py's
  container), batches in three runs: always, forward races only, reverse races only. A
  race's own section is `<name>_<race>`; a section past u16 indices splits into `<stem>.1.nfsc`...
- `TRACKS/<stream>/WORLD<race>.NFSX`, one per race (little-endian):
  - header 0x40: "NFSW", u32 version 1, u32 count, u32 record size 0x40, f32 bbmin[3],
    bbmax[3], char[8] stream, u32 race, u32 reserved[3]
  - record 0x40: char[16] stem, s32 section number, f32 bbmin[3], bbmax[3], u32 file size,
    u32 vertices, u32 batches, u32 fwdFirst, u32 revFirst

Sizes after packing (64 px textures): L1RA 343 files / 222.7 MB, L1RB 73 / 40.9 MB, L1RC 35 /
30.9 MB, L1RE 45 / 26.5 MB, L1RX 4 / 3.9 MB (L1RX's TRN_GUARDRAIL_01 solid claims 0xffffb004
vertices and is left out, logged).

Section numbers (2026-11-23, the user: "some buildings still look to be missing"): LoaderScenery
(0x800447a0) files each scenery group (0x80034100) by its own 0x34101 header's number -- the u32
at +0xc of the header's 16-aligned data -- not by the stream table's (0x34107) number. In L1RA
every section's groups carry its own number except X99 (2499): 85 small groups filed as 101..1316
(the visibility lists' numbers that have no stream-table entry), the backdrop buildings beside the
roads. track_pack.py packs such a group as `<stem>_<number>.nfsc` and indexes it under that number;
before this, X99 was indexed as 2499, which no visibility list names, so none of it was drawn.

The sky (SkyRender.cpp, 2026-11-23): the SKYDOME solid 0xbe43edbb's instance in Z0 (2600) is baked
alone into `SKY_<race>.nfsc` (same .nfsc format, 128 px textures from TEX<race>TRACK.BIN, GLOBALB,
the sections) and listed in the index under section 2600 so stage.py copies it; trackworld.c
never streams 2600, skyrender.c loads it with the race and draws it before the scenery (StuffSky
0x801772c0 from eDisplayFrame 0x80004fc0). Global/InGameB.lzc is a texture source after GLOBALB
(the barrier frames and chevrons).

Per-instance LOD (2026-11-23): DrawAScenery 0x800458bc draws an instance when its pixel size
P = R*H/(d-R) (R = SceneryInfo Radius +0x44 + 4, H = 256/tan(fov/2), d to the instance) is >= 2,
with the first model i of 0..3 whose FarClipSize[i] (+0x18, s16) <= P. track_pack.py bakes
every LOD and files its geometry in groups keyed by (run, 64 m cell of the instance's box
centre, distance band): the band is where P picks that model at H = 256/tan 40 deg, rounded out
to a ladder 16 * 1.25^k. After the blob (4-aligned) comes "GRPS", u32 count, then 0x28-byte
records <6f2fHHB3x>: box min, box max, near, far (1e9 = open), first batch, batch count, run
(0 always, 1 forward, 2 reverse; 3..5 the reflection view's, mirrored; 6..8 the env views'); the
table's offset is at header +0x3c. trackworld.c draws a
group when the eye's distance to its box times 256/tan40 / H is in (near, far] and the box is
inside the clip planes.

The views' own runs (2026-11-28): SetupSceneryCullInfo 0x8015ad2c gives every view Exclude 0x10,
the player views (eView 1, 2) 0x02, the reflection view (cull flag 0x800) 0x40 and the env views
(eView 10..15, cull flag 0x1000) 0x20 | 0x100; DrawAScenery's ((flags & 0xff) ^ 0x60) & Exclude
makes 0x40 / 0x20 the bits an instance needs to be in the reflection / env views. The env views
draw NameHash[5] while P >= FarClipSize[5] (+0x22) and lift a 0x100 instance by 2.0 in z
(DAT_8026c014). Runs 6..8 hold them; trackworld_draw_env draws them into the env faces at
H = 256 (90 degrees) for WORLDENVMAP. Requiring 0x40 shrank the reflection runs enough that
L1RA with the env runs is 302.3 MB, against 298.4 MB before.

Streaming (2026-11-23): GetPredictedZone 0x8004366c / DetermineCurrentZones 0x80043f64 /
DetermineStreamingSections 0x80043a50 -- see trackworld.c. 0x80034150's 0x34153 (0x110 each: +8
s32 race, +0xc s32 count, +0x10 s16[128]) is the race's drivable sections, the check on a
predicted point past the car. TrackPathZone type 10 (STREAMER_PREDICTION): +0x0c heading,
+0x7c section, +0x80.. race numbers (0-ended, none = every race).

Not yet: shared textures per region, the sky's envmap model 0x72923c81, MobileTopology (cars as ground), the track-path grid
fallback.
