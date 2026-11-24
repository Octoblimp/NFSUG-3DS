# The zero-byte PC files (TASKS.md #24)

**Verdict: all of them are empty in retail by design. Nothing is missing or corrupt, and no
replacement data is needed.**

The UG1 PC install has 20 zero-byte files: the 19 listed in `pc_chunk_inventory.md` plus a stray
root file named `foobar`.

## `Tracks/STREAML1RA_<track>.BUN` (16 files): confirmed by the track data itself

`GameFlowLoadingTrackSpecificPart1__Fi` (Speed.elf 0x80049bb0) builds two names from the
TrackInfo and passes both to `TrackStreamer::Init(const char*, const char*)` (Speed.elf
0x80043110):

- `TRACKS\STREAM%s.BUN`: the shared region stream, for example `STREAML1RA.BUN`.
- `TRACKS\STREAM%s_%d.BUN`: the per-track stream, `%d` being TrackInfo+0x6C.

`TrackStreamer::LoadSection` (Speed.elf 0x80043248) picks the file name at
`this + 0x14 + 64*section.FileIndex`, so each section names the file it lives in.

Every `TRACKB*.lzc` holds chunk `0x00034108`, which `TrackStreamer::Loader` (Speed.elf
0x80042b94) keeps beside the section table (`0x00034107`). On PC it is three u32s:
`{?, size of STREAM<region>.BUN, size of STREAM<region>_<track>.BUN}`.

Checked for all 31 tracks: both sizes match the files on disk exactly, with 0 mismatches. For
the 16 L1RA tracks (1001–1008, 1102–1109) the stored per-track size is **0**. The track data
expects those files to be empty: everything for those tracks lives in the 92 MB
`STREAML1RA.BUN`. The other regions (L1RB, L1RC, L1RE, L1RX) have real per-track files, and their
sizes match too.

How retail handles a size-0 file: the `ResourceFile` constructor (Speed.elf 0x80048360) clamps
`bFileSize` to 0 when the file is missing or empty. With size 0, `AllocateMemory` (0x80048478)
allocates nothing and `BeginLoading` (0x80048518) queues nothing.

## `FrontEnd/FRONTA.BUN`, `Global/INGAMEA.BUN`: loaded by retail, empty by design

- `BeginGameFlowLoadingFrontEnd__Fv` (Speed.elf 0x80049338) calls
  `LoadResourceFile("FRONTEND\FRONTA.BUN", 2, 0, NULL, …)` with no callback.
- `BeginGameFlowLoadingTrackCommon__Fv` (Speed.elf 0x8004985c) calls
  `LoadResourceFile("GLOBAL\INGAMEA.BUN", 3, 0, NULL, …)` with no callback. It then spins on
  `IsResourceLoadingComplete` (0x80048a90).

`IsResourceLoadingComplete` returns true when the r13 counter at -0x7984 is 0. Only
`BeginLoading` raises that counter, and only for a file with a non-zero size. So an empty
"A" file completes at once, and no callback is skipped. The "B" halves (`FRONTB.LZC`,
`INGAMEB.LZC`) carry the data. `Speed.exe` names both files as well (strings at 0x2c9d70 and
0x2c9cac). The UG2 PC retail install likewise ships a zero-byte `FRONTEND/FRONTA.BUN`.

## `Global/CHARACTERSA.BIN`, `foobar`: never opened

Neither `Speed.elf` nor `Speed.exe` contains the strings `CHARACTERS` or `foobar`. Both are
build leftovers, and `stage.py` skips them.

## What the port does

The port loads exactly as retail does: an empty or missing file has size 0 and is a no-op. The
staging step does not copy zero-byte files to the SD card.
