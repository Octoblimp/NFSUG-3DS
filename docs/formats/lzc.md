# `.lzc` files (TASKS.md #21)

All 34 `.lzc` files in the UG1 PC install (`FrontEnd/FrontB.lzc`, `Global/GlobalB.lzc`,
`Global/InGameB.lzc` and `Tracks/TRACKB*.lzc`) are each **a single JDLZ block wrapped around a
normal bChunk stream**. None of them uses bWare `COMP` (the NFSHP2-3DS `lzc.c` format).

## Header (16 bytes, little-endian)

| Offset | Size | Value |
|---|---|---|
| 0x0 | 4 | `"JDLZ"` |
| 0x4 | 1 | 0x02 (major) |
| 0x5 | 1 | 0x10 (minor) |
| 0x6 | 2 | 0 |
| 0x8 | 4 | unpacked length |
| 0xC | 4 | packed length, header included |

Every one of the 34 files has `02 10 00 00` at offset 4.

## Decoder

`tools/jdlz.py` (copied from NFSU2-3DS): `decompress(data) -> (bytes, packed_len)`. It
decompresses all 34 files, and each result walks to its end as a chunk stream
(`tools/chunk_walk.py`; 0 unparsed). `GlobalB.lzc` unpacks byte-for-byte to the shipped
`Global/GLOBALB.BUN`. The 3DS side will use the NFSU2-3DS `jdlz.c`.

## How retail picks `.lzc` or `.BUN`

The GameCube game flow asks for the `.LZC` first. After queuing it, it copies the `.BUN` name over
the ResourceFile's name. Examples:

- `BeginGameFlowLoadingFrontEnd__Fv` (Speed.elf 0x80049338): `LoadResourceFile("FRONTEND\FRONTB.LZC", 2, 9, cb)`,
  then `bStrNCpy(file+0x18, "FRONTEND\FRONTB.BUN", 0x27)`.
- `BeginGameFlowLoadingTrackCommon__Fv` (Speed.elf 0x8004985c) does the same with
  `GLOBAL\INGAMEB.LZC` / `.BUN`.
- `BeginGameFlowLoadingTrackSpecific__Fv` (Speed.elf 0x80049c70) does the same with
  `TRACKS\TRACKB%d.LZC` / `.BUN`.

PC strings: `Speed.exe` carries both names for FRONTB and INGAMEB too.
