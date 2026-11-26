# Retail post-race Style and Rewards screens (StyleAnimator.fng, RewardPopup.fng)

Porting reference for the two post-race screens the port does not have yet. Sources: GC `Speed.elf`
(debug symbols; `SpeedPS.elf` for paired-single float code), PC `Speed.exe` (no symbols), the PC
`Global/InGameB.lzc` packages (tools/fng_extract.py + fng_parse.py), `Languages/English.bin`, and
GLOBALB chunk 0x34a08. r13 = 0x803c86c0. Times are `RealTimer` (r13-0x5510, 0x803c31b0) ticks;
every timer below converts with `ticks * 0.00025` (4000 ticks/s).

## 1. Where they sit: cPostRaceScreenManager

`cPostRaceScreenManager` ctor 0x800abd40 (object: +0x00/+0x04 list head/tail of bPNodes whose +8
is a package name, +0x08 current node, +0x0c the `RewardNotifier`, +0x1c vtable;
`pInstance` r13-0x74d0 = 0x803c11f0). It **first constructs the RewardNotifier (+0x0c)**, which
builds the whole reward list (section 4), then appends, in order:

| Package | sdata | Added when |
|---|---|---|
| `PostRaceResults.fng` | r13-0x74c8 (POSTRACE_RESULTS) | NeedToSeePostRaceResults 0x800abb08: not (mode == 1 and event number == 0) |
| `StyleAnimator.fng` | r13-0x74c0 (POSTRACE_STYLE) | NeedToSeePostRaceStyle 0x800abbd8 (below) |
| `RewardPopup.fng` | r13-0x74c4 (POSTRACE_REWARDS) | NeedToSeePostRaceRewards 0x800abb58 (below) |
| `PostRaceMenu.fng` | r13-0x74bc (POSTRACE_MENU) | NeedToSeePostRaceMenu 0x800abc80: not (mode == 1 and event unofficially won and event number == 0) |

mode = major mode `DAT_8033c38c` (1 Underground career, 2 quick race, 8 online, 4 = an
unidentified mode that gets neither style nor style rewards). Event = `FERaceEvent*` `DAT_8032bf6c`;
its +0x589c.. is a copy of the 0x140-byte GC EventDesc (SetEventDescription 0x801b7da4), so
+0x589c = desc+0x00 event number, +0x58a0 = desc+0x04 kind, +0x58c4 = desc+0x28 purses[3],
+0x58d0 = desc+0x34 RankDesc, +0x58d4 = desc+0x38 RewardDesc[n] (12 bytes each), +0x5910 =
desc+0x74 reward count (port: `career_event_desc`, EVENT_DESC_SIZE notes).

- **NeedToSeePostRaceStyle 0x800abbd8**: false if (mode == 1 and event number == 0) or mode == 4;
  else `(int)stats.+0xbc != 0` for `GetStatsForDriver(cFinishedRaceStats 0x8033c510,
  GetDriverNumber(TheRaceParameters, 0))`.
- **NeedToSeePostRaceRewards 0x800abb58**: false if (mode == 1 and event number == 0 and
  HasEventUnofficiallyBeenWon) or the RewardNotifier list is empty; else true.
- Empty manager list: SkippingEndOfRaceMenus 0x800abcec (first FE screen after quit, NotifyExitRace,
  RCPostMessage(10)). Every listed package gets `FEngSetUseIdleList(pkg, 1)` (0 in the dtor 0x800abe88).
- ChangeToNextScreen 0x800aba18 / ChangeToPrevScreen 0x800aba90: no-op at the end / root; else move
  the current node and, **if the new package is RewardPopup.fng** (bStrICmp against r13-0x74c4),
  `RewardNotifier::AssumeControl` 0x800acb54 = `FEngSwitchPackages(from, "RewardPopup.fng")`;
  otherwise `FEngSwitchPackages(from, new)`. Suspend/Resume 0x800abf6c/0x800abf94 stop/start
  interaction on the current package.

PC (Speed.exe ctor 0x49e100) builds the same list from 0x6fb98c..0x6fb998 (results, rewards, style,
menu name pointers) with the same conditions; its "event number" reads are FERaceEvent +0x58a0
(PC layout is shifted). Style check 0x49e0b0, next/prev 0x49dfd0/0x49e040, notifier ctor 0x49ed00.
Screen-table factories: StyleAnimator 0x49fac0 (malloc 0x78), RewardPopup 0x49ef50 (malloc 0x40).

## 2. What the screens read

- `FinishedRaceStatsEntry` (Construct 0x800ba1ec): human driver: **+0xbc** =
  `StylePointsAccumulator::GetRaceStylePoints(Player+0x984, false)` (0x800ba2f8);
  **+0xc0** = `max(DriverInfo +0x730, 1.0)` (0x800ba30c, constant 1.0 at 0x802740e8). AI: both 0.0.
  DriverInfo +0x730 is set by every `RaceStarter::Setup*` (Circuit 0x800c3054, Sprint, LapKO,
  FreeRun, Tournament, Drag, Drift, StartUndergroundModeRace 0x800c4b68) to
  `CalculateRideReputationPoints(ride)` 0x801b5c9c (the ride's 0..5 "stars"); the DriverInfo ctor
  gives 0 (0x8018c55c). So the **multiplier is the car's reputation, at least 1** ("Reputation
  Multiplier" on screen). Port: `ri_reputation()` exists; racestats.c leaves +0xbc/+0xc0 zero and
  `race_commit_high_scores` passes mult 1.0 -- both need filling.
- Style moments: player 0's (`*Player::pPlayersByNumber`, r13-0x7abc) StylePointsAccumulator at
  Player +0x984: 31 StyleMoment pointers (+0x984..+0x9fc). Per moment: +0x0c type, +0x14 enabled,
  +0x2c the race total (float). Name: `GetTranslatedString(StyleMomentTable[type].+0x00)`
  (StyleMomentTable r13-0x7a40, 0x20-byte records). Port: `style_moment_total(type)`,
  `style_name(type)`, enabled = `style_moment_set_enabled` state (style.c).
- Profile: UserProfile 0x8031d00c: **+0x28c** total style points (`DAT_8031d298`, port UP_S_28C),
  **+0x290** 0x80 bytes, one per style reward, 1 = unlocked (port UP_S_290).
- StyleRewardDesc table (LoaderStyleRewardChunk 0x801b50e8, GLOBALB chunk **0x34a08**, records
  from the chunk start's 16-byte boundary `(chunk + 0x17) & ~0xf`, count = len >> 5; PC GLOBALB has
  114): +0x00 cost (style points), +0x04 s16 type (0 vinyl group, 1 named, 2 single vinyl,
  3 car), +0x06 u8, +0x07 u8 level, +0x08 hash, +0x0c name (type 1), +0x1c language hash
  (e.g. 0x93a4f982 "the Tear Level 1 Vinyls.", 0x10c970e8 "Eddie's Nissan Skyline.").
  Port: unlocks.c `unl_init` already loads it.
- `DebugStylePoints` r13-0x74b0 / `TweakStylePoints` r13-0x74ac (both 0 in retail): with Tweak
  set, UnlockStyleRewardsToBuffer compares costs against DebugStylePoints instead.

## 3. StyleAnimator.fng (screen class StyleRewardAnimator)

Classes: `StyleRewardAnimator` (MenuScreen, 0x74 bytes; factory 0x800ad800, ctor 0x800ad838,
vtable 0x802deb50, dtor 0x800dd670) embeds a `PostRaceStyleAnimator` at +0x3c (ctor 0x800ad6a4).
`_vt.13StyleAnimator` 0x802deba0 is only a dtor-only base (0x802600f4); there is no separate
StyleAnimator NotificationMessage.

### 3.1 Objects (StyleAnimator.fng; obj hash = bStringHash(upper(name)))

| Object | Hash | Type | Text / use |
|---|---|---|---|
| Style_Ttitle | 0x57377985 | String | 0xb2863e2b "Race Style Points" (static) |
| Style_Point | 0xa5423099 | String | 0xa47ee8b1 "Style Event" (static heading) |
| UserName | 0x996ca13f | String | ctor: FEPrintf "%s" GetName(Player pPlayersByNumber) |
| StyleCategory | 0xb0116b0e | String | current moment name; script Flashy 1200 ms |
| StyleCategoryPoints | 0x46409e4b | String | current moment's counting points; Flashy 600 ms |
| SubTotalHeading | 0x94ece83d | String | 0x0b155cbb "Sub Total"; Flashy 1200 ms (not driven by code) |
| CountingStylePoints | 0x5eb6cef4 | String | running subtotal; Flashy 600 ms |
| StyleMultiplierGroup | 0xbb462f64 | Group | shown from state 1 |
| StyleMultiplierHeading | 0xd3300807 | String | 0x39f11054 "Reputation Multiplier"; Flashy 1200 ms |
| StyleMultiplier | 0x618eb2d7 | String | "%d" multiplier; Flashy 600 ms |
| TotalPointsGroup | 0x1ac732cd | Group | shown from state 2 |
| TotalPointsHeading | 0x16ff89b0 | String | 0x07828ace "Total Points"; Flashy 900 ms |
| TotalPointsAnimate | 0x11bbe03f | String | counting total; Flashy 800 ms (flags 1 = loops) |
| RewardStyleBar | 0x282d2c0a | Image | the progress bar (pos (23,133), size 406.4 x 19.7) |
| Style points rewards gauge | 0xbf61088e | String | 0x4a2a1434 "Style points gauge" |
| RewardBlurb | 0x7c34f6db | Group | INIT chains to AnimateIn (0x375cfff5, 600 ms); unused by code |
| BlackScreenBack | 0x8b66200d | Image | MsgR: PAD_ACCEPT 0x406415e3 and PAD_BACK 0x911ab364 each forwarded to the screen code (response type 2) |
| font_ArialBlack19 / OptionsIcon / back / TRIANGLE BUTTON | 0x352d3b45 / 0x4ec2f614 / 0x001335f0 / 0xd4fcd971 | String | button help: NEXT, JOY_EVENT_FENG_SELECT, BACK, JOY_EVENT_FENG_CANCEL |

Script "Flashy" = 0x5bd334e6, INIT = 0x001744b3. Format strings: 0x802725c8 "%d", 0x80272148 "%s",
0x802720b4 "".

### 3.2 PostRaceStyleAnimator layout and ctor (0x800ad6a4)

```
+0x00/+0x04 item list head/tail     +0x08 state (screen +0x44)   +0x0c current item
+0x10 package name                  +0x14 bar full width 406.0   +0x18 bar left x -180.0
+0x1c state-1 start tick            +0x20 state-2 start tick
+0x24 mult = (int)stats.+0xc0       +0x28 running subtotal (finished items)
+0x30 sum of all item points        +0x34 profile style points before the race (UP +0x28c)
```
For each of the 31 moments (Player+0x984..+0x9fc, in type order): `pts = enabled(+0x14) ?
(int)moment.+0x2c : 0`; if pts != 0, append a `PostRaceStyleItem` (0x50 bytes, ctor 0x800acd1c:
+0x08 start tick, +0x0c name[0x40] = translated moment name, +0x4c pts) and add pts to +0x30. Then
state 0, current = head, `Start(head)` (0x800acd64: start tick = now, StyleCategory 0xb0116b0e
"Flashy"), +0x28 = 0, +0x34 = profile points, bar constants 406.0 (0x80272b38) / -180.0
(0x80272b3c). Retail does not guard an empty list (head would be the animator itself); the screen
only opens when (int)+0xbc != 0, but a port should guard anyway.

### 3.3 Item count-up (PostRaceStyleItem::Update 0x800acda4, IsFinished 0x800acf2c)

t = (now - item.start) * 0.00025 s. Constants 0x80272ac0..0x80272ad8:

| t | text written | return |
|---|---|---|
| 0 < t < 0.5 | "" | 0 |
| 0.5 < t < 1.75 | "%d" of v = (int)(pts * (1 - (1.75 - t) / 1.25) + 0.5) | v |
| 1.75 < t < 2.55 | "%d" pts | pts |
| otherwise (t <= 0, the exact edges, t >= 2.55) | "%d" pts | 0 |

IsFinished: t > 2.55 (0x80272aec). So each moment takes 2.55 s.

### 3.4 Animator update (Update 0x800acf88, run by the tick message)

State 0 (moments): `s = item.Update(buf)`; if the item IsFinished: +0x28 += item.pts; if it was the
last item: state 1, +0x1c = now, Flashy on StyleMultiplier 0x618eb2d7 and StyleMultiplierHeading
0xd3300807; else current = next, `Start(next)` (Flashy StyleCategory), Flashy on
CountingStylePoints 0x5eb6cef4 and StyleCategory 0xb0116b0e. Then every frame: StyleCategory =
"%s" name, StyleCategoryPoints = "%s" buf, CountingStylePoints = "%d" (+0x28 + s), both groups
0xbb462f64 / 0x1ac732cd invisible, bar at +0x34.

State 1 (multiplier): StyleMultiplierGroup visible, TotalPointsGroup invisible, StyleMultiplier =
"%d" +0x24; after t > 0.5 s (0x80272afc) from +0x1c: +0x20 = now, state 2, Flashy on
TotalPointsAnimate 0x11bbe03f. Bar at +0x34.

State 2 (total count-up), t from +0x20, T = sum(+0x30) * mult(+0x24): TotalPointsGroup visible;
- 0 < t < 0.5: text "%d" +0x28 (the subtotal), bar unchanged;
- 0.5 < t < 3.0: v = (int)(T * (1 - (3.0 - t) / 2.5) + 0.5) (0x80272b00 3.0, 0x80272b08 2.5),
  text v, bar at v + profile;
- else (t >= 3.0 or the edges): text T, state 3, bar at T + profile, Flashy TotalPointsAnimate.
  TotalPointsAnimate = "%s" text; returns without the common bar call.

State 3 (final, also SkipAnimation's target): both groups visible; StyleCategory = last item name,
StyleCategoryPoints = "%d" last item pts, CountingStylePoints = "%d" sum, StyleMultiplier = "%d"
mult, TotalPointsAnimate = "%d" T, bar at T + profile. Note the screen's T uses the item sum;
the profile commit (section 5) uses (int)+0xbc instead -- equal unless a moment's total is not
counted in GetRaceStylePoints.

SkipAnimation 0x800ad640: state 3, Flashy on TotalPointsAnimate and StyleMultiplier.

### 3.5 Progress bar (ShowRewardProgressBar 0x800ad4b4, SpeedPS.elf)

`GetBoundingStyleRewards(points, &next, &prev)` 0x801b5054: next = the reward with the smallest
cost > points, prev = the largest cost < points (an exact match is written then overwritten, so
it counts as neither). frac = 1.0 (0x80272b20) when there is no next; else with a prev
`(points - prev.cost) / (next.cost - prev.cost)`, without `points / next.cost`; clamped below at
0.0 (0x80272b10), not above. RewardStyleBar 0x282d2c0a: `SetSize(frac * 406.0, keep height)`,
`SetTopLeft(-180.0, keep y)` (left-anchored bar).

### 3.6 Input and sound (NotificationMessage 0x800ad8ac)

- 0x406415e3 (PAD_ACCEPT, from the package's MsgR): state == 3 -> ChangeToNextScreen; else
  SkipAnimation.
- 0x911ab364 (PAD_BACK): ChangeToPrevScreen.
- 0xc98356ba (the tick): Update.
NotifySoundMessage 0x800dd6f0 = FilterSoundForBrowser 0x801060d8: front-end sound events 1..4
become 0 (silent); others pass. No sound is started by the code itself.

PC (vtable 0x6c7598, handler 0x49fbc0, animator ctor 0x49f8b0, Start 0x49f120, skip 0x49f7a0,
update 0x49f2e0): same logic and constants (406.0 / -180.0); state at screen +0x48 (MenuScreen is
4 bytes bigger); moments at Player +0x960, enabled a byte; the tick also resets a mouse-cursor
field when no object is under the cursor; UserName comes from the profile or, online, the online
name (0x49fb20).

## 4. RewardPopup.fng (RewardNotifier + RewardPopupScreen)

### 4.1 List entries

RewardNotifier (manager +0x0c): +0x00/+0x04 list head/tail, +0x08 current, +0x0c vtable
(0x802dec48). Entry: 0x108 bytes: +0x00 next, +0x04 prev, **+0x08 title language hash**,
**+0x0c text[0xfc]** (FEngSNPrintf of a localized format). Titles: 0x2ccb70aa "Race Victory
Reward", 0x6a765215 "Style Reward".

### 4.2 Build order (ctor 0x800ac93c)

1. **Style rewards** (mode != 4), AddStyleRewards 0x800ac5c8: `new = UP+0x28c + (int)((int)stats.+0xbc
   * floor(stats.+0xc0))`; copy UP+0x290 twice, run UnlockStyleRewardsToBuffer(copy, new)
   0x800b771c (sets byte i when cost_i <= new); clear UnlockTeller (0x80324a44) +0x08..+0x18.
   For i = 0..0x7f where the byte changed: entry title 0x6a765215, text = 0x32f16f00
   "Congratulations!^You have unlocked...^%s" with GetTranslatedString(reward.+0x1c); then
   type 0 -> `UnlockTeller::SetVinylGroupNewlyStyleUnlocked(hash +8, level +7)` 0x801b932c,
   type 2 -> `SetSingleVinylNewlyStyleUnlocked(hash +8)` 0x801b9258 (garage "new" markers).
   Nothing is committed to the profile here.
2. Mode 1, event != NULL, HasEventUnofficiallyBeenWon and IsEventComplete: **task magazines**,
   AddMagazineTaskRewards 0x800ac81c (also needs AreThereTaskMagazinesWonButNotViewed 0x80129330):
   for magazines 0x0b..0x1a: won (career byte 0x80327a01 + k*0x454) and not viewed
   (0x8032bf40[m]): title 0x6a765215, text = GetTranslatedString(TaskMagazineRewardLanguageHashes
   0x802bb354[k]) (e.g. 0x08b85c11 "Your car's featured in Autopress!"); magazines 0x17..0x1a are
   marked viewed here. Port: `mag_task_won_not_viewed` / MAG_VIEWED.
   (Mode 8 calls GetFinisher(1) and discards it.)
3. Mode 1 only:
   - Won and complete, and event +0x59dc == 0 (the "already won" latch set by CommitResultsEvent
     0x801b8960 and by NotifyRestartCurrentRace 0x801b8400 after an unofficial win):
     a. **Purse**: AddPurseDisplayEntry 0x800ac380: text 0x477a6f0e "Congratulations!  You have %d
        added to your Bank." with (int)desc.purse[difficulty DAT_80323a04]; title 0x2ccb70aa.
     b. Each RewardDesc i < count, in order; a type-0 reward with level (+8) == 4 is skipped and
        flags "unique"; others AddDisplayEntry 0x800ac148 (title 0x2ccb70aa, text =
        sprintf(GetLocalizedString(fmt), GetLocalizedString(key))):

        | RewardDesc {type, a, b} | key | fmt |
        |---|---|---|
        | 0 upgrade a, level b | "EVENT_REWARD_%s_LEVEL_%d" (UpgradeNameTable 0x802bb298[a]: PAINT..WIDE_BODY 0..15, PERF_* 16..24) | a 16..24: 0xa512f58c "...Performance Upgrade...^%s"; a < 16: 0x43eeb333 "...Visual Upgrade...^%s"; else none |
        | 1 magazine a | GetMagazineName(a) 0x800ac114 (MapMagazineToName, 11 pairs) | 0x7357569f "Race Victory!^%s puts you on the^cover of their magazine." |
        | 2 car a | "EVENT_REWARD_CAR_%s%s" (CarTypeInfo name; type 0xf -> "HYUNDAI" + region suffix _USA(0)/_KOREA(2)/_EUROPE(1); type 0xe -> _EUROPE(region 1) else _USA) | 0x32f16f00 |
        | 3 track a, dir b | "EVENT_REWARD_TRACK_%d%s", "_FORWARD"(0)/"_BACKWARD"(1)/"" | 0x32f16f00 |
        | 4 | no entry | |

     c. Kind (+0x58a0) == 6: **rank** AddDisplayEntry(RankDesc) 0x800ac508: RankDesc {s16 race
        type, s16 rank}; text 0x1258c9f5 "Congratulations!^You are now ranked %d%s in %s race
        mode." with rank, GetLocalizedOrdinal(rank) 0x801b4220, RankLabels 0x8027845c[type]
        (Circuit 0x280e96fe, Sprint 0xd1b2b7ab, Drag 0xe55c93a9, Drift 0x90ef2b04).
     d. Unique flagged: AddUniqueEntry 0x800ac480: text "EVENT_REWARD_EVENT_%d_UNIQUE" with the
        event number (exists for events 7, 15, 26, 47, 68, 77, 97, 111).
   - Not won: HasEventUnofficiallyBeenCompleted 0x801b8a4c (every track state >= 3) ->
     AddTryAgainEntry 0x800ac404: 0x91f8c75d "Sorry, you lost this event.  Please try again."
     (title 0x2ccb70aa).
4. current = head.

PC (0x49ed00 and 0x49e420 / 0x49e7e0): same order and hashes; the car suffix also maps regions 4
and 5 to _EUROPE.

### 4.3 Objects

| Object | Hash | Use |
|---|---|---|
| RewardBlurb | 0x7c34f6db | Group; script AnimateIn 0x375cfff5 (600 ms) restarted per entry |
| RewardBlurbString | 0xeb61dd92 | FEPrintf "%s"-style of entry +0x0c |
| Victory_Title | 0xe4fd6ad0 | FEngSetLanguageHash(entry +0x08) (default 0x2ccb70aa) |
| BlackScreenBack | 0x8b66200d | MsgR: forwards PAD_ACCEPT / PAD_BACK to the code |
| font_ArialBlack19, OptionsIcon, back, TRIANGLE BUTTON | as section 3.1 | button help |

### 4.4 Screen (RewardPopupScreen: factory 0x800acb80 malloc 0x3c, ctor 0x800acbb8, vtable 0x802deb78)

SummonCurrentReward 0x800acbfc (ctor and every page): FEngSetScript(RewardBlurb, "AnimateIn",
1); RewardBlurbString = current.+0x0c; Victory_Title language hash = current.+0x08.
NotificationMessage 0x800acc7c: 0x406415e3 -> MaybeNextReward 0x800ac0bc (false at the tail) ?
Summon : ChangeToNextScreen; 0x911ab364 -> MaybePrevReward 0x800ac0e8 (false at the head) ?
Summon : ChangeToPrevScreen. No tick handling. NotifySoundMessage 0x800dd648 =
FilterSoundForBrowser (as 3.6). PC: handler 0x49f0c0, summon 0x49f000 (same; restarts AnimateIn
by script lookup).

## 5. Committing (not part of these screens)

The screens only display. `PostRaceMenuScreen::UserHasChosenToCommitResults` 0x800a7378 (quit),
DoRestartRace 0x800a7730 (+0x188) and DoNextRaceInEvent (+0x180) do, for mode != 4 and each human
player i: `pts*mult = (int)+0xbc * floor(+0xc0)`; if > 0.0 (0x8027250c) or TweakStylePoints:
UserProfile[i] +0x28c += it (clamped >= 0), then CommitUnlockStyleRewards 0x800b77b0
(UnlockStyleRewardsToBuffer into +0x290). The event purse is CommitWinEvent's (port
`career_commit_win`, already done).

## 6. Port status / what is missing

**2026-11-25: ported** (main.c, before `post_open`): `rw_build` (RewardNotifier's ctor: style
rewards, task magazines, purse, RewardDescs, rank, unique, try again), `post_open_rewards` /
`rw_summon` (RewardPopupScreen), `post_open_style` / `sty_update` / `sty_bar`
(StyleRewardAnimator + PostRaceStyleAnimator), `post_commit_style` (quit, restart, next race),
`post_change_screen` (ChangeToNext/PrevScreen over the manager's list). racescene.c fills
stats +0xbc / +0xc0 (`racescene_set_player_reputation` from `ri_reputation` at RaceStarter);
unlocks.c `unl_style_rewards_to_buffer` / `unl_bounding_style_rewards`; style.c
`style_moment_enabled`. The "already won" latch is `g_postWonLatch` (set on a restart after an
unofficial win). UnlockTeller's newly-unlocked vinyl bits: main.c `teller_clear_style`,
`teller_set_vinyl_group`, `teller_set_single_vinyl` (StyleRewardToShiftBits 0x80351610: 85
entries {bStringHash(name), word 0..2 = +0x10/+0x14/+0x18, shift}, built by the static
initializer 0x801ba210), `teller_single_vinyl_newly` (IsSingleVinylNewlyUnlocked 0x801b986c,
IsBodyVinyl 0x801b9770 maps <car>_BODY_<n> to ALLCARS_BODY_<n>). The text below is the state
before the port.

Have: PostRaceResults/PostRaceMenu screens, the manager's order (main.c ~14112), MsgR forwarding
and scripts (fescript.c), style moments with per-type totals and names (style.c), reputation
(`ri_reputation`), style reward table (`unl_init`), profile words UP_S_28C / UP_S_290, task
magazine flags (magazine.c), the event desc, purse and language lookup.
Missing: stats +0xbc/+0xc0 (racestats.c sets 0; fill from `style_race_points()` and
`max(ri_reputation, 1)`), the post-race style commit to UP_S_28C/UP_S_290, a reward-list builder
(UnlockStyleRewardsToBuffer, GetBoundingStyleRewards), UnlockTeller's newly-style-unlocked bits,
the "already won" latch (+0x59dc) and GetLocalizedOrdinal/RankDesc for kind-6 events.

## 7. Open questions

- Major mode 4 is not identified (it skips style screen and style rewards).
- Whether `GetRaceStylePoints(false)` always equals the sum of enabled moments' +0x2c (the
  screen's total vs the committed total).
- UnlockTeller's bit layout (GetVinylGroupUnlockBits 0x801b91d8, GetVinylUnlockBits 0x801b921c,
  StyleRewardToShiftBits 0x80351610) was not decompiled.
