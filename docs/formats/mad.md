# Movies: EA MAD (`.mad`) and the boot flow (TASKS.md #27)

Checked 2026-11-12 against the NFSU2-3DS (UG2) boot and FMV path, before reusing its MVD
hardware decoder.

**Verdict:**

- The boot process works the same way as UG2: BootFlowManager, `LS_*` FEng movie screens and
  the RCMP movie player. So the MVD hardware path carries over.
- The codec is different. UG1 uses **EA MAD**, not VP6, on PC and on GameCube alike. That
  changes two things:
  - the packer's input, which ffmpeg already decodes;
  - the software fallback. UG2's fallback was a VP6 decoder; UG1's will be the retail MAD
    decoder recovered from `Speed.elf`.

## Boot flow (Speed.elf)

`BootFlowManager::BootFlowManager` (Speed.elf 0x800ecafc) builds the screen list from one of two
tables. `ChangeToNextBootFlowScreen(const char*)` (0x800ecd98) steps through it with
`MaybeMoveForward` and `AtLastScreen`, then calls `FEngSwitchPackages`. This is the same
mechanism NFSU2-3DS follows.

| Table | Screens, in order |
|---|---|
| NTSC (0x802bc76c, 5 entries) | `MemCardBoot.fng`, `LS_EAlogo.fng`, `LS_PSAMovie.fng`, `LS_IntroFMV.fng`, `LS_Splash.fng` |
| PAL (0x802bc784, 6 entries) | `MemCardBoot.fng`, `LS_EAlogo.fng`, `LS_THXMovie.fng`, `LS_Disclaimer.fng`, `LS_IntroFMV.fng`, `LS_Splash.fng` |

The movie behind each screen:

- **LS_EAlogo**: `EAlogoBumperScreen::CalculateBumperMovieFilename` (0x800ed0dc) returns the
  string at 0x80279180 (`na_boot`), or a `GetLocalizedMovieFilename` variant when
  `GetBuildRegion() != 0`.
- **LS_PSAMovie** (`PSAMovieScreen`) and **LS_THXMovie** (`THXMovieScreen`): `PSA.mad` and
  `THX_logo.mad`.
- **LS_IntroFMV**: `IntroFMVScreen` (0x800ecf80). Its `NotificationMessage` (0x800ecfe4) moves on
  through `ChangeToNextBootFlowScreen`. If it was opened from the main menu
  (`IntroFMVFromMainMenu`), it goes back with `FEngSwitchPackages` instead.

Paths are built as `%sMOVIES\%s%s` with `.mad` (strings at 0x802788dc and 0x802788d4).

## Container

A plain EA chunk stream: `char tag[4]`, `u32 size` (little-endian, header included). It walks
to the exact end on every file checked (`na_boot`, `THX_logo`, `PSA`, `e3_title`).

| Tag | What |
|---|---|
| `SCHl` | audio header (`PT` patch block), once |
| `SCCl` | audio chunk count, once |
| `SCDl` | audio data, interleaved with the video |
| `SCEl` | audio end |
| `MADk` | video key frame |
| `MADm` | video P frame (predicted from the previous frame) |
| `MADe` | video P frame (`e` variant) |

Video chunk payload (after the 8-byte header):

- +0x0 u32 0
- +0x4 u32, whose high u16 is the frame time in ms (0x21 = 33 ms, so 30.30 fps)
- +0x8 u16 width
- +0xA u16 height

Examples: 512x256 for `na_boot`, `THX_logo` and `PSA`; 512x512 for `e3_title`. One video chunk is
one frame: `na_boot` has 26 + 182 + 182 = 390 chunks, and ffmpeg decodes 390 frames.

ffmpeg (the NFSU2-3DS bundled build) reads it as demuxer `ea`, video `mad (eamad)` yuv420p at
30.30 fps, audio `adpcm_ea_r2` stereo. It decodes all frames with no errors. The audio rate
is per clip (SCHl tag 0x84): `na_boot` 48 kHz; `PSA`, `THX_logo` and `e3_title` 44.1 kHz.

### Audio chunks (#31)

- `SCHl`: `PT` + two bytes, then records `tag (u8), length (u8), value (big-endian, length
  bytes)`; 0xFC/0xFD/0xFE are markers with no length, 0xFF ends the header. Read: 0x80 version
  (2), 0x82 channels (2), 0x84 rate, 0x85 samples per channel.
- `SCDl`: u32 LE samples in this chunk (1484 in PSA), then one u32 LE offset per channel,
  counted from the end of that table, then each channel's EA-XA v2 frames. The decoder history
  carries over from one SCDl to the next.
- EA-XA v2 frame: byte 0xEE + two BE s16 history + 28 BE s16 samples (61 bytes), or a byte
  `coef << 4 | shift` + 14 bytes of nibbles, high first (15 bytes). `3DS Files/source/eaxa.c`;
  bit-exact against ffmpeg (`tools/eaxa_check.py`). The `.ast` streams use the same chunks.

## Retail decoder in Speed.elf (for the software fallback)

- RCMP player: `RCMP::AV_PLAYER`, `RCMP::DECODER`, `RCMP::STREAMER` (71 `RCMP` symbols).
- `MAD_CODEC_INTERNAL`: `Init`, `DecodeChunk` (0x80202cb0, 980 bytes), `GetFrame`, `CreateKorM`,
  `CreateE`.
- `RCMP::MAD_CODEC_create`, `RCMP::MAD_CODEC_is_chunk_for_codec` (0x802033ac).
- Bitstream: `MAD_initdecode(const u16*, int, int)` (0x80203af0) and
  `MAD_decodemacroblock(...)` (0x80203bc8, 824 bytes).
- Front-end API: `MovieStart(const char*, bool, int)` (0x801bba38), `MovieUpdate`, `MovieStop`,
  `GetMovieTexture`, `FEngMovieStarter`/`Stopper`, `cFEngRender::RenderMovie`.

## Port plan

Decision (2026-11-12): the software MAD decoder comes first. MVD is used only if MAD turns out
too slow; Azahar is enough to measure that.

1. Recover the software MAD decoder from `MAD_CODEC_INTERNAL` / `MAD_decodemacroblock`
   (Speed.elf) and play the real `.mad` files from the SD card. (#87, done.) The `adpcm_ea_r2`
   audio is decoded alongside the video on the 3DS (#31, done).
2. Measure the decode time per frame in Azahar against the 33 ms frame budget.
3. **Only if it runs poorly:** copy `mvd_player.c` and `movie.c` from NFSU2-3DS, and adapt
   `tools/fmv_mvd_pack.py` to take `.mad` input (ffmpeg `eamad` -> libx264 baseline -> `.mvd`).
   (#86, on hold)
4. Boot flow: port `BootFlowManager` with the NTSC table (PC English), driving the `LS_*`
   packages. (#50)
