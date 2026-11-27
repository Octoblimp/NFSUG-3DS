# Retail sound mixer (EAXMixMgr)

Every in-game sound's volume goes through `EAXMixMgr::AdjustVolume` with a channel type. That
call scales the volume by the channel's current level. A *mix type* sets every channel's level,
fading to it. An *envelope* swells or ducks one channel for a moment. Addresses are SpeedPS.elf
(GameCube, with symbols). The port is `3DS Files/source/mixmgr.c`.

## Channels

- An EAXChannel is 0x150 bytes:

  | Offset | Field |
  |---|---|
  | +0 | the level |
  | +4 | the volume that AdjustVolume uses |
  | +0x34 | the envelope's cInterpLine (its value at +0xb8) |
  | +0xc0 | the mix fade's cInterpLine (its value at +0x144, done at +0x148) |

- **Initialize 0x8014efc4** sets the level and the volume to 0x3fe6.
- **UpdateChannel 0x8014f414** computes the volume as `(level + fade) × (1 + envelope / 100)`,
  clamped to 0x7fff.
- **AdjustVolume 0x8014f520** computes `vol × volume >> 15`. Channel 0 is left unchanged.
- **Pausing and loading.** The pause flag, or the race coordinator in Loading (1) or Pause (7),
  gives 0. The global FE channel (5) is not affected.
- **Car channels (SND_CHANNEL_TYPE_CAR).** There is one set per player.

  | Channel | Sounds |
  |---|---|
  | 1 | engine (UpdateEngineVol), PostShiftFX, the shifting one-shots |
  | 2 | nitrous |
  | 3 | turbo |
  | 4 | skids |
  | 5 | none: no AdjustVolume call in the sound code (0x80130000..0x8015ffff, direct or virtual) passes 5 |
  | 6 | wind |
  | 7 | collisions, bottom-out |
  | 8 | road noise |
  | 9 | sound objects, traffic horns and drive-bys, the tunnel woosh, the trolley, lampposts |
  | 10 | AI engines, the landing after a jump |

- **Global channels (SND_CHANNEL_TYPE_GLOBAL):**

  | Channel | Sounds |
  |---|---|
  | 1 | music |
  | 2 | the ambience's stereo bed |
  | 3 | the ambience's mono point source |
  | 4 | the TCM stream |
  | 5 | the front end's and EAXCommon's sounds |
  | 6 | speech |

## Mix types

MixTypes is at 0x80343280: 12 types of 0xa4 bytes each, in .bss. InitializeEnvelopes 0x80150060
fills it. Each type holds:

| Offset | Field |
|---|---|
| +0 | priority |
| +4 | fade-in (s) |
| +8 | fade-out (s) |
| +0xc | 11 car-channel levels |
| +0x38 | 8 global-channel levels |

mixmgr.c `k_types` has the full table.

| Type | Use | Priority | Fade in / out (s) |
|---|---|---|---|
| 0 | none | 0 | 1.5 / 1.5 |
| 1 | drift race | 1 | 1.5 / 1.5 |
| 2 | drag race | 1 | 1.5 / 1.5 |
| 3 | any other race | 1 | 1.5 / 1.5 |
| 4 | tunnel (InitializeReflection .. DestroyReflection) | 5 | 0.1 / 0.3 |
| 5 | nitrous (UpdateNitrous) | 10 | 0 / 0.5 |
| 7 | the jump camera: MixUpdate, the player's zone (+0x60) 6 or 7 ([retail_jump_camera.md](retail_jump_camera.md)) | 50 | 0 / 0.2 |
| 8 | the front end and the pause menu | 100 | 0 / 0 |
| 9 | speech (PlaySpeechStream, speech volume over 0.2) | 101 | 0.75 / 1.0 |
| 10 | flat out | 3 | 5 / 0.5 |
| 11 | stopped | 2 | 4 / 3 |

The race types set the global FE channel (5) to 0.

- **SetMixType 0x8014fa78** (fade, type, force):
  - It runs when the type is not the current one, and when the type is 0, `force` is set, or
    the current type's priority is ≤ the new one's.
  - It sets prev = cur, cur = type and active[type] = 1.
  - A fade below 0 means the type's own fade-in.
  - Each channel gets ReceiveMixEvent 0x8014f018: the level becomes the new one, and a fade line
    runs from (old − new) to 0 over the fade.
- **EndMixType 0x8014fc0c** clears active[type]. If the type was current, the mix goes back to the
  highest-priority type still active (0 if none). It uses the ending type's fade-out, with force.
- **The global variants.** SetGlobalMixType 0x8014f988 and EndGlobalMixType 0x8014fa14 do the same
  for the global mixer. The port has one mixer.
- **StartingRace 0x80133fac** sets the race type: drift 1, drag 2, otherwise 3.
- **LoadAemsFrontEnd** sets type 8.
- **Speech (type 9).** PlaySpeechStream 0x80131168 sets it (SetGlobalMixType(9, −1), so its own
  0.75 s fade-in) when the speech setting (EAXSound settings +4) is over 0.2 (DAT_8027ebfc).
  UpdateGlobalMixes 0x80131110, from EAXSound::Update, ends it when the global type (mixer +0x3aa4) is
  9 and IsSpeechDone. Type 9 has the music at 9800 and the speech at 32767; type 8 has them at 22500
  and 0, so the line fades in from silence as the music drops.

## MixUpdate 0x801427f4

Each update sets or ends types 10, 11 and 7:

- **Type 10 (flat out).** Set when all of these hold:
  - the throttle was pressed after its last release;
  - it has been held more than 6 s;
  - more than 6 s since the last shift;
  - normalised RPM over 6000;
  - gear ≥ 6 (0 is R, 1 is N, 2 is first);
  - speed × 2.237 over 150 mph.
- **Type 11 (stopped).** Under 6 mph latches the time, and over 6 mph clears the latch. The type is
  set when the latch is more than 3 s old and the race time (Race +0x14 × 0.00025) is over 3 s.
- **Type 7.** Set when car +0x18 (the Player) → +0x60, the zone, is 6 or 7: the jump camera.

## Envelopes (ReceiveTrigger 0x8014fdb8)

- **sEnvelope** is {type, t1..t5 (ms), v1 %, v2 %}.
- **GenerateEnvelope 0x8014f240** starts its stages from the envelope's current value:
  - **Types 1 and 2:** to v1 over t1, hold for t2, to v2 over t3, hold for t4, then to 0 over t5.
  - **Types 3 and 4:** to v1 over t1.
  - **Type 5:** to 0 over t1.

| Envelope | Type | t (ms) | v1 | Fired by |
|---|---|---|---|---|
| Env_FastAttack 0x803431a0 | 1 | 0, 100, 400 | 30 | collisions (v1 = 35) on channel 7 |
| Env_Duck 0x803431c0 | 2 | 0, 100, 400 | −25 | collisions (v1 = −50) on channels 1–6 and 8 |
| Env_ShiftAttack 0x80343240 | 1 | 0, 100, 550 | 30 | UpdateGearShiftState 1, the upshift engage, on channel 1 |
| the road noise's (SendEnvelopeToMixer) | 1 | 0, 1000, 2000 | 40 | a side changing to a new terrain loop, on channel 8 |

The collision envelope fires from BeginMixerEnvelope. ShouldBeginMixerEnvelope requires all of
these:

- +0x34c bit 0 is clear;
- a car is involved;
- float +0x338 is at least 80;
- the intensity (+0x240) is at least 120;
- vt+0xcc returns 0 for a car hit, or 4 for a world hit (the glancing types).

A smokeable hit never qualifies.

## Post-race

The AdjustVolume of EAXTunerCar, EAXSkids, EAXTurbo and EAXRoadNoise gives 0 when the race
coordinator's state is 8 (PostRace). Through the same virtual, this also silences the AI engines,
the shifting and the nitrous.

## The music's duck and amp

UpdateMasterVolume 0x8014f67c runs from ReInitMasterVolumes, on every volume change
(UpdateVolumes) and at the front-end and in-game bank loads.

- **The setting.** +0x4530 is the Music Volume (cAudioSettings +8, the Options and pause menus'
  ScrollMusicVol) × 32767. It is 0 in a drift or drag race (TheRaceParameters +0x60 / +0x64,
  bIsDriftRace / bIsDragRace).
- **The duck (+0x4528)** is `0x7fff − pow[0x1ff − idx]`, with idx = the setting × 512 / 32767,
  clamped to 0..511. pow is g_nArrayQ15PowerTable 0x802c123c (32767 × cos(i / 511 × π/2)).
  - It is 0 at full music and 0x7fff with no music. At the default 0.9 it is 402 (1.2%, −38 dB).
  - AdjustVolDuckForMusic applies it, after the channel's AdjustVolume, to the road noise (both
    layers), the wind (both sources) and the ambience (the stereo bed and the mono point source).
- **The amp (+0x452c)** is `setting × 0x2a0f >> 15 + 22000`: 31689 at 0.9, 22000 with none.
  - AdjustVolAmpForMusic applies it to the impacts (BeginImpact), the traffic's drive-bys
    (UpdateDriveBy) and the vertical cylinders (the lampposts and pillars).

## The port

- **mixmgr.c** has the table, the channels, the fades, the envelopes and the priorities.
- **ugengine.c** sends every car sound through `mixv` (channel only) or `tunerv` (channel, plus 0
  in post-race). It also handles:
  - the shift, road and collision envelopes;
  - the nitrous and tunnel mixes;
  - MixUpdate's types 10 and 11;
  - pause (`ugengine_mute`), which sets and ends type 8;
  - the jump camera's type 7 (`ugengine_jump_zone`, from jumpcam.c's zone);
  - the music's duck and amp (`mixmgr_master_volume` each frame, from the music bus's setting;
    mixmgr_init's drift and drag types count as no music);
  - global channels 1 and 6 for the streams (`audioSetMixLevels`): the music buses play at channel
    1's level and the speech stream at channel 6's.
- **fespeech.c** sets type 9 when a line starts and ends it when the line is done
  (`fespeech_mix`, each front-end frame).
- **ambstream.c** sets the bed slots' pan to channel 2 and multiplies the point source by
  channel 3. These replace the old by-ear scales.
- **fesound.c** plays at channel 5's level.
  - PORT: where channel 5 is 0 (the race types, which reach the post-race screens), it uses the
    front end's 12500.
- **racescene.c** sets the race type at the start, type 8 at the free, the race time, and the
  post-race flag.
- **Not ported:**
  - the +0x34c and +0x338 gates of the collision envelope;
  - the AdjustVolume mutes for loading and pause. The callers' own mutes stand in for them.
- The movie voice is not a speech stream and keeps the speech bus alone.
