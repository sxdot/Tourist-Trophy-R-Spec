# Race clocks, timing gates, places and pace

**Measure the crossing before advancing the clock.** In a rolling start
a rider can take the line while the race clock still reads zero. TT
also uses the order from the preceding step to decide who can end a
timed race. Sorting by the new stations too early changes that decision.

The [native rules](../../src/tt/race_timing.cpp) and [direct comparisons](../../tools/tt_timing.cpp)
use [the bike layout and step](physics.md#2-race-step). Offsets and
addresses are hexadecimal. Times are in integer milliseconds or ticks
of 1/3000 s as indicated. Use EE floats for distances in metres,
interpolation and time scales. This implementation covers the common
dispatcher and Single Player scoring. Other modes choose their own
callbacks, especially [Free Run and license tests](#mode-dispatch).

## Changes from GT4

| Behavior | GT4 US | GT4 Online US | TT US | Reuse |
|---|---|---|---|---|
| Current and best sector | `3578B0` | `21A520` | `2FB768` | Online layout. One array holds times and a different array holds entrants. |
| Lap and goal | `357B98 / 357D00` | `21A860 / 21AA48` | `2FBA68 / 2FBBD0` | TT lap handler returns to 348 bytes, below Online's 476. |
| Clock | `357E80` | `21ABC8` | `2FBCD8` | Two counters with independent gates. |
| Markers | `358608` | `21B320` | `2FC418` | TT removes Online's extra recording path, retaining substep interpolation and mode callbacks. |
| Direction and warnings | `359008` | `21C048` | `2FCE50` | Use Online offsets. |
| End control | `343D78` | `2048B0` | `2E4EF0` | Open courses use Online's stop for modes 0 and 3. |
| Pace setup and pair | `365480 / 365790` | `229008 / 229388` | `30CEA0 / 30D220` | Extra four values in Online and TT. |
| Group pace | No paired body | `229498` | `30D330` | Also present in Online. Active in the TT Arcade race examined here. |
| Order and gaps | `3659E8 / 365BC0 / 365E80` | `229E88 / 22A0E0 / 22A3C0` | `30DD18 / 30DEF0 / 30E1D0` | TT's comparator returns to 472 bytes. Retain last order on ties. |

Use GT4R's [flow](../../engine/gt4r/src/gt4r/race/race_flow.cpp)
and [pace](../../engine/gt4r/docs/specs/ai.md#7-pace) as baselines.
A direct copy of the host flow would test lap count with ≥, start
sorting from slot order and lose the individual tick remainder. TT's
single-race callback checks a nonzero lap target by **equality**.

## Mode dispatch

Let `R=*(C)`, `E=C+238E0`, `O=C+2396C` (word indices in running
order), `N=C[23968]`. Read the virtual table pointer at `C+241CC`.
An eight-byte entry has a signed halfword adjustment for the receiver
and the implementation pointer four bytes later. Offsets here give
the **entry**, so e.g. virtual 21 is `+A8`.

| Conductor | Table | Clock +78 | Start +A0 | Lap +A8 | Goal +B8 | Laps +130 | Pace +148 |
|---|---|---|---|---|---|---|---|
| Single Player | `5C92A0` | `2E95A0` | `2E95B8` | `2FBA68` | `2E9648` | `2FB6A8` | `2E9548` |
| Free Run | `5D6380` | `3A3378` | `3A2E08` | `3A2F90` | `2FBBD0` | `3A2AC0` | `30CE98` |
| License | `5D6548` | `3A3E50` | `3A3A90` | `3A3B50` | `3A3DB8` | `3A3688` | `30CE98` |
| TT Challenge | `5D6AA0` | `3A3E50` | `3A3A90` | `3A3B50` | `3A3DB8` | `3A3688` | `3A4900` |

Battle 2P (`5D5FF0`) has lap `3A1E78`. Free Practice (`5D61B8`)
has lap `3A24F0` and a different order routine `3A26F8`.
Machine Test (`5D6710`) has lap `3A4228`. Mission (`5D68D8`) and
Training (`5D6C68`) share the challenge lap and pace dispatch.

## End of step

The ordinary pass at `2F298C` performs `30E838` and virtual `+70`,
then visits active slots in **slot** order for the current station
(virtual `+110`, skip when `B+854` is nonzero). The regular projector
`2FC400 → 2FC3B0 → 34B268` takes (F[0],F[8],−F[4]) and the road
reference F[4C8] and returns F[4C4]. Next, visit slots in **running**
order through `30DC08 → 2FCE50`. Course type `C+20A26=2` or a
positive hold at `R+BC` suppresses crossings. After the full pass:

1. Virtual `+08`, then `+78`. In the ordinary clock (`2FBCD8`),
   count 1 has a recording initialization branch before the hold test.
   A positive hold freezes both counters. Otherwise add 50 to
   `C[23964]` (simulation), then also to `C[23960]` (race) if
   `C+20A2B` is zero. Cap each unsigned result at `405F7DFD`.
2. `30E1D0` writes gaps, virtual `+18` ranks the bikes, `+C0` runs
   the mode's post-order callback, and `+148` selects pace. The time
   scale at `F[464]` affects the **next** step.
3. `2F86A8`, `3A0520`, `2F9560` and `2F0428` follow, with
   `3D78A8` after the main loops. The alternate partial pass does not
   repeat all common operations.

## Crossing algorithm

The runway at `U=*(C+20A20)` owns `A=*(*(U+4)+DC)`, the live RNW4.
Use `A[14]` for length L. With signed `U[B8]<0` read start and goal
from `A[18,1C]`, sector group count from `u16(A+38)`, groups at
`*(A+58)`. Otherwise index 32-byte entries at `*(A+9C)` by `U[B8]`
and use start, goal, count, groups at `0,4,8,14` within that entry.
Use the first group's word count and float array pointer at +4 when
present (`34AFD0 / 34B048`). Virtual `+158` returns min(16,count+1).
The last sector ends at the line.

Let p be the previous station passed to `2FC418`, q the current one,
h the stored previous station `F[908]`, b the unsigned reverse count
`F+4D0`, n the signed crossing count `F+4CC` and s the sector byte
`F+4CE`. `F+4D2` marks finished riders. Compute `F[66C]` for every
case, including completed riders.

| Test in order | Station speed | Actions |
|---|---|---|
| p ≤ q and p+L·0.5 < q | (q−(p+L))·60 | Reverse wrap. h += L, increment b capped at 250. Return reversing. |
| p ≤ q otherwise | (q−p)·60 | Only test gates if b=0, n≠0 and unfinished. |
| p > q and q+L·0.5 ≥ p | (q−p)·60 | Return reversing without changing b. |
| Remaining | ((q+L)−p)·60 | Forward wrap. h −= L. Consume one b if positive and stop. Otherwise ignore a finished bike. |

The reverse indication sets bit 0 of `F+4D1` and increments `u16(F+6BA)`
up to 3,600. The direction flag clears on forward movement. Above
`0x3FB1C71B` m/s in the horizontal plane a free player can receive
warning 2 via `300198` when `426F58` permits. Below `0x3F555554`
clear it. Driver 1 on sources 0/3 and unfinished also has warning
5 or 6 from `F+481`.

For any event use `u=trunc(fraction·50)`, `left=50−u`,
`ticks=C[23960]+u+virtual(+80,slot)`, `ms=floor(ticks/3)`,
`duration=ms−F[630]`. The offset is zero in Single Player and
`C[241D0+4·slot]` in Free Run. Fraction is evaluated in EE
arithmetic. Rounding the event to a rendered frame changes results.

- Straight movement tests `p < mark ≤ q` with fraction
  `(mark−p)/(q−p)`. At most the current sector is checked. At its
  boundary invoke `+90` with n−1,s,ms,duration if `+30` is false,
  then `+98` with n,s,ticks,ms,duration and increment s. The
  optional ghost checkpoint has its own `F+4D4` and recording
  calls `2FD958 / 2FDA78 / 2FD9C8`.
- A section start with `F+677=1` uses `+B0` with ms,left,fraction
  and sets this byte to 2. A goal uses `+B8` with n,ticks,ms,duration.
  A true return can record a final sector. Both stations must be
  within [1,L−1]. Sector, section and goal can all occur on one step.
- On a counted wrap save n and s, clear s, increment n and clear
  `F+5DD`. Use `fraction=(L−p)/((L−p)+q)`. If old n is zero call
  `+A0` with ms,left,fraction. Otherwise issue the final split at
  `+90` unless suppressed, then `+A8` with old n,ticks,ms,duration,
  left,fraction. Clear `F+4D4` at the wrap.


## Splits and finish

`2FB768` receives rider i, zero-based lap, sector s, and absolute ms.
Subtract `C[21468+4i]` before replacing it to get the split. With
`j=16i+s` store the duration at `C[21480+4j]` and update
`C[21600+4j]` and `s16(C+21780+2j)` for a strictly better unsigned
time. Times initialize to `157529FF`.

Each sector's current lap at `21248+2s` starts at −1. A newer lap
resets the entrant count `21268+s` and fixed prefix length `212A8+s`
and installs the first time and rider. An older lap sends the number
of laps behind via `306178`. Within one lap insert by ascending
unsigned ms after the fixed prefix at `20C48+24·s` (24 **decimal**
bytes per row), past equals. TT shifts the times but **only writes
the incoming slot** at `212E8+6s+position`. Preserve the other bytes
even on an out-of-order insertion.

In Single Player, `2E95B8` leaves start hold by calling `2E6C08`
and `2E69F8` when the driver is kind 1. Slot zero in this branch
signals event 4. Clear `C+20A2B` for any slot. At a lap `2FBA68`:

1. `305DD8` gets slot, lap, ms, duration and the whole invalidity
   byte `F+4D3`. When the byte is zero, `305C48` sets the best time
   `F[634]` on a strict unsigned improvement, with lap number
   `u16(F+4CC)−1` in `F+698`. Object type `F+461` and `F+64E`
   can suppress the result notification after that calculation.
   A fall, return or speed penalty alone does not reject the lap.
   TT reads that byte at `2FBAB4`, `3A2584` and `3A3000`. The port
   separately excludes laps with a manual reset. `single-records`
   at Tsukuba stages a speed cap for all four entries with incident
   bytes 0/1/2/4. Only the first sets a best. Without those incidents
   all four set one.
2. Finish when the **previous** leader `O[0]` is already finished,
   when the nonzero lap target `R[0]` equals the lap argument, or
   when the nonzero `u16(E+38)·60000` millisecond limit has been
   reached and this bike is the leader. Therefore a lapped rider
   finishes at its next lap once the leader has finished. A nonleader
   crossing the time limit cannot independently end a timed race.
   TT `305928` transfers the unsigned minute count from RACE `+18`.
   All 380 US rows set it to zero. `--boundary timed-race` sets it
   to one in a test copy of the Tsukuba row and sets the lap target
   to zero. The leader finishes in 69,567 ms. Three bikes finish in
   6,110 ticks in both schedulers. This is distinct from the Arcade
   option that removes the rider from the course on expiry.
3. On finish `3052F0` sends event 5 with the slot and code 2. Call
   `2E4EF0(B,3)`. For slot 0, `2F03E8` writes `3·60+1` to
   `C+20A44` only in start state `C+20A24=4`. A goal via `2FBBD0`
   performs the same actions if `C+20A26=1` or `E+2=2`.
4. Even on a nonfinal lap clear `F+4D6` and `F+4D3` via `30AA58`
   and set `F[630]=ms`. Thus the next duration starts at the
   interpolated timestamp.

**End control.** Set the finished byte even when keeping a pit driver
(kind 2…4) on the first notification. On a later notification, or for
other kinds, reapply the computer profile if source 0 (`433B50 /
433898`). Mode 4 becomes 2 if `F+4D1 & 10h`, else 0. On open courses
(`C+20A26=1`), modes 0 and 3 become 1. The final dispatch is 0 → kind
1, 1 → 6, 2 → 7, 3 → 5. `430E70` sets `H+52` to 120 for kind 6
and for kind 5 unless the old kind was 4. See [the runout controller](drivers.md#aim-and-bank).

### Checkpoint messages

There are three different clocks at a sector. TT and Online both
keep them through separate calls.

| TT / Online | Purpose | Inputs |
|---|---|---|
| `2FB768 / 21A520` | Individual sector and its best | Subtract this rider's previous gate. Include the final sector at a counted wrap. |
| `2FB9E0 / 21A798` | The T line on the display | `305CB0` uses the elapsed lap time. `354548` increments the sector number before `355F78` formats the label. |
| `2FD098 / 21C290` | Gap to the leader | Subtract absolute times for this sector of the same lap. The only change in the dispatcher is the conductor table pointer. |

Single, Battle and Challenge call `2FB768` at virtual `+90`. Free Run,
Practice and ordinary school tests leave this slot empty. Single and
Battle process new arrivals at virtual `+08` after all riders, before
updating the order. `2FD098` visits positions from the fixed prefix
through the end of each row. In one-based terms, skip the leader.
If the rider's previous place is at least as good as this crossing
place, send the positive or zero gap to the first time. At crossing
place 2, if the rider also held second, send the opposite gap to the
first rider. Then freeze the new prefix. The apparent calculation
against the immediately preceding rider calls the empty `306140`.
`306148` and `306160` go to `3053E8`. An older lap uses `306178` and
the singular or plural lap word. The [display](presentation.md#race-display-timing)
can receive a gap after the leader's T message has disappeared.

The [native implementation](../../src/tt/race_session.cpp) also keeps
per-entry cumulative times (`+1264`) and a copy of the best lap
(`+1220`). Free Run and Practice compare with the whole fastest
eligible lap at `M+928`, whose total is `M+968`. `376780` stores
the sector only if `F+4D3` is clear. `3767E8` updates the rider's
total and `3708F0` copies sixteen stamps with a better lap. Mode 4
suppresses the sector write and the race-wide record through `305C80`.
Saving individual fastest sectors as the benchmark would construct a
lap no rider had ridden. Replay checkpoints preserve both tables,
including the earlier gate needed for the next sector duration.

`ttsession --boundary split-times` compares the emitted recipients
and signed values in 5,760 cases. Permute the prior standings and
arrival order independently, vary the tick boundary and include ties.
The original posted 14,400 messages in 11,520 batches, 864 negative.
`split-close` also exposes an unwritten slot ID. TT's same-tick
insertion leaves the previous byte 4 for the second slot in this
two-rider capture. Retail `3578B0` has the same write pattern. The
comparison verifies that the unused byte remained unchanged. The game
marks never-written IDs unavailable and skips a message to a nonexistent
rider. This is separate from the [result string](#battle-finishes-and-the-live-result)
which uses a stale lap counter.

### Instant replay and Replay Theater

`305C80` suppresses the lap-table updates during replay. The initial
tables differ according to the caller. After a live race, `10CC4C`
restarts playback with the same manager. In the two-lap Tsukuba case
`M+928` retains the fastest rider's split times of 10,540 and 35,190 ms
and a lap of 68,925 ms. Entry zero at `+1220` holds 22,204 and 54,146 ms
and a lap of 98,981 ms. `+1264` starts clean. The current ride computes
its own crossings and best lap in `F+630/+634`.

For each entry TT calls `369610` at `33A408` (Online `26AFA0` to
`27CC10`). The call to `370880` at `369630` clears the current lap
at `+1264` and leaves `+1220` intact. In a Laguna Seca Free Run check,
the previous best held cumulative splits of 39,959, 78,055 and 116,716
ms and a total of 157,287 ms. Starting playback directly from the live
finish left 39,959 in the first current split at tick zero. Running the
entry reset first restored `359999999` and the whole playback matched.

The [ride log](../../src/tt/ride_log.cpp) snapshots the whole fastest lap
and each personal best after a scored crossing. Instant playback and
seeking preserve those benchmarks across restarts. The [playback test](../../tests/test_ride.cpp)
runs the same controls with and without them. Bike state, race clock
and random sequence must agree.

The original verification run read the changing
sector index, split notice and best-lap decision from each rider.
They remain live even when `305C80` suppresses the writes. On the
Tsukuba replay this reproduced two splits for each of four personal
bests and both splits of the race-wide fastest lap. The ten comparisons
include the two copies of the winning split pair. Neither retained
table supplies an observed split.

After saving that ride to a card and starting the game again,
`10ACF8` entered Theater with `359999999` in the earlier timing tables.
The loaded recording carried the player's result and best in its own
[summary](recording.md#personal-arcade-replays). Consequently, native
saved files omit the instant replay tables. Loading a file must not
inherit an old benchmark from the preceding race.

## Order and gaps

`30DC20` returns n−b unless finished, then n. `30DC40` subtracts
those counts for A−B, then subtracts their current stations. Borrow
**one** lap if counts and metres have opposite signs. For the row of
i, column j, `30E1D0` stores j−i at `20B24+6i+j` (signed lap gap,
saturate to ±127) and `20B48+4·(6i+j)` (float metres). Skip the
diagonal. This is independent of the planar traffic matrix.

`30DEF0` insertion-sorts the existing `O`. Move the earlier entry
right only if `30DD18` returns negative. The comparator demotes a
nonzero object type on sources 1/2 or with nonzero driver kind, testing
the left argument first. Then prefer higher adjusted count. At equal
count two unfinished bikes compare by larger station, except type 2
uses `F[908]·w + F[4C4]·(1−w)` for `w=0+F[470]`. When both have
finished prefer the smaller `F[630]`. For one finisher prefer it on
a kind 2 test or open course, the running rider otherwise. The US
road courses use the closed-course branch. Finally write one-based
place `F+4CF`. [Challenge](standalone.md#judging-and-handover) uses
the judge's result even when this sort changes first place.

## Pace adjustment

The factors scale the time in the bike equations. Do not use a
throttle multiplier. `30CEA0` reads event bytes:

| Values in C | Source and conversion |
|---|---|
| `7C,80,84` | Slow percent `E+24` times 0.01, start `25` m, full `26` times 10 m |
| `88,8C,90` | Fast percent `28` times 0.01, start `29` m, full `2A` times 10 m |
| `94` | Overall `20` or 100 when zero, times 0.01 |
| `98,9C,A0,A4` | Interval `70` times 10 m, dead band `71` m, span `72` m, adjustment `73` times 0.01. Load only for mode `E+22=3`. |

Disabled setup zeroes all eleven except overall, exactly 1. The
Tsukuba race used 10% slow, 5% fast, both starting at 50 m and
full by 200 m, interval 60 m, dead band 0 m, span 5 m and 2%
adjustment. A full gap or positive lap gap gives the entire share,
a gap past start gives `share·((metres−start)/(full−start))`,
otherwise zero. Add the fast share to one behind the reference,
subtract the slow share from one ahead. No acceleration in the pit.
The dispatcher at `2F2BC4` uses `5F3000`. Free Run and Free Practice
both return FF and skip all five modes, even when [qualifying](standalone.md#championship-qualifying)
retains the round's mode 3 in the settings.

**Pair modes 0, 1, 2.** The reference is the first in order on source
other than 2, fallback slot zero. Mode 1 compares all others directly
with that reference. Modes 0 and 2 compare neighbors moving outward
on each side. `30D220` takes the factor, or one for a finisher,
multiplies by the previous returned factor in mode 0 only, caps at
1.3, returns this result and stores it times overall in `F[464]`.
Each side starts with a carry of one. The reference retains its scale.

**Group modes 3 and 4.** `30D330` selects a reference and a computer
rider. Eligible computer riders have source 2, are unfinished and
are outside the pit. During start state 4 use slot zero as the
reference and exclude it from eligibility. Otherwise use the first
non-computer rider. If none exists TT leaves its initial slot and
position at zero. Track whether any eligible rider is ahead.

- With both shares zero find the closest eligible rider on each side
  in order. Prefer the smaller absolute (laps,metres) gap, ties
  behind. The base factor is one.
- Otherwise with fast share positive take the first eligible rider
  behind. If an eligible rider is ahead, require zero lap gap and
  a gap strictly below full fast distance. Skip failed candidates.
  Apply the fast rule for the selected rider. Without a selection,
  take the nearest eligible rider ahead, applying the slow rule
  when enabled.
- Reset **all** time scales to one and give the selected rider its
  calculated base k. Walk each direction outward through eligible
  riders. For **each adjacent eligible pair** subtract interval from
  the forward gap in metres to obtain e. A positive lap gap or
  `e≥span` yields adjustment a in mode 4, zero in mode 3. For
  `dead<e<span`, mode 4 gives `a·(e−dead)/(span−dead)`, mode 3 zero.
  Both modes give −a for `e≤−span` and
  `a·(e+dead)/(span−dead)` for `−span<e<−dead`. Otherwise zero.
  Write `delta·k+k` behind and `k·(1−delta)` ahead. Every pair
  uses the **same k**. No overall multiplier or 1.3 cap here.
- For each other unfinished non-computer rider outside the pit,
  `30D088` can also redo both that rider and the reference with
  the fast rule alone. Skip when the fast share is zero. A negative
  lap gap gives one.

## Selecting Single Race and Challenge

Arcade `set_enemy_cars` and Challenge `openPopup` both call
`MCarData.GetRaceCode`. Online `171C78` and TT `174B90` pass the bike
to `308720` and `410A70` respectively. TT `410AE8` lays out the returned
row much like Online `308798`. The first six codes are unchanged.
The tire flag moves from disc byte `40` to memory byte `30`. The next
two codes move from `30` and `38` to `38` and `40`. Offsets are hex.
The shared menu reads unmodified disc records, so its tire and dirt
checks use `40` and `30`. TT `174DD0` and `174EF0` use the unpacked
offsets, as do Online `171EB8` and `171FD8`.

| Caller | Choice | US coverage |
|---|---|---|
| Single Race | Type zero selects the first triple. `SettingPopup` hides difficulty, leaving level zero. | 131 bikes have a `tt_a_` row. The RC162 has no Arcade row. |
| Challenge | `openPopup` supplies type 2 and level zero, selecting the first code in the second triple. | 105 bikes have a `ttc01_` row. The five project lists select [92 Challenges](standalone.md#three-rider-challenges). |
| Tire menu | `IsTireNormal` selects the tire menu and starting cursor. | 76 normal flags. No US bike has a dirt entry. |
| Course menu | `isCourseAvailable` checks access first and applies the requested entry count against capacity when given. | All 42 records are dry. 31 allow six entries and 11 allow one. This includes school courses. |

The shared type selector treats *any* nonzero type alike. The Challenge
call explains why a dry game has populated rows there. The US Single
Race path normally returns the chosen race before reaching the generic
GT4 fallback `PickUpEnemyCars`. The latter is outside this check.
The separate [grid draw](../../src/game/route.cpp) uses the race's field
size within TT's four-bike limit.

`ttsession --boundary menu-arcade` compares the shared menu with TT's
callbacks. It supplies VM argument storage, disc rows and result capture.
The original program runs the row unpacking, level clamp and selection.
The test checks 2,112 race queries (132 bikes × four types × four levels),
264 tire and dirt flags, and course type and capacity on 42 rows. The
course callbacks are `199068 → 1914C0` and `199168 → 1915C0`.

## Native events and two-player battles

[RidePlan::rules](../../src/tt/ride_log.cpp) selects a scheduled event
by its full label. An Arcade race takes the `tt_a_` row of the rider's
selected motorcycle. Its course is still the one the user picked.
[Rules::competition](../../src/tt/race_session.cpp) reproduces the
transfer at `3058E8`. Numeric offsets are hexadecimal.

| RACE | Configuration at C + `238E0` | Meaning |
|---|---|---|
| `63`, `64` | `20`, `22` | Overall percentage and pace mode |
| `65..67` | `24..26` | Slowdown percent, start in m and full distance in tens of metres |
| `68..6A` | `28..2A` | Speedup with the same units |
| `93`, 0, 5, `3F` | `70..73` | Mode 3 spacing, dead zone, span and adjustment |
| `6B..6F`, `72..73`, `70..71` | `2C..30`, `31..32`, `33..34` | Tread curve for the GT4R wear builder |
| `8B`, `8A`, `88` | `48`, `49`, `4A` | Pair and wall thresholds, then seconds |

The original calls `30CEA0` during setup. `2F2B1C..2F2F00` then
adjusts `F+464` **after** ordering each step. The following `30DBD0`
uses the result for each bike's interval and reciprocal. Input sampling
and the common clock stay fixed. The standard Arcade rows use mode 3,
with 8 or 10 percent slowdown and 5 percent speedup. GT4's additional
wear channel is off on the US TT build (`5836F0`). The enabled primary
curve at `30FA90` feeds both tire grip and the step that consumes tread.

### Arcade Single and 1-on-1

`3755C8` loads the menu options. After the event row, `2F0D98`
(Online `20F468`) overrides its limits for `RaceArcadeSingle` only.
`2F0B38` clears the pit flag on a motorcycle. The two-wheel branch
raises the wall threshold from Online's 8 to 20. Values below are decimal.

| Option | Pair | Wall | Seconds |
|---|---:|---:|---:|
| NONE | 255 | 255 | 10 |
| SPEED_LIMITATION | 40 | 20 | 10 |
| PASSING_PITLANE | 40 | 20 | 0 |

`306838` rejects an ordinary contact against a threshold of 255. With
strict judgment, `F+6B9` bypasses that test. **NONE can still incur ten
seconds with strict judgment.** The pit-lane choice instead clears the
duration at `2F0F88`. For races, `3064D8` applies a timed off-course
penalty on both tires leaving the road with strict judgment. It never
restarts a live penalty. The [judge](../../src/tt/race_judge.cpp) also
implements Free Run's alternate callback at `3A33C8`.

TT `2E94E8` calls `2F8C28`, which jumps to `2F8B68`. Online `217AB0`
builds a different curve. TT uses the [same three levels as Battle](#two-player-options)
without replacing the event's pace or driver table. The 92 US Tourist
Trophy race rows supply the same curve as level 2 and the same limits
as SPEED_LIMITATION. License and Challenge use their own judge instead.
[The replay setup](../../src/tt/ride_log.cpp) preserves the selected rules
and accepts older recordings made without event limits.

#### Arcade time limit

The [clock](../../src/tt/race_timing.cpp) belongs to RaceOrganization,
outside the lap and elapsed clocks. Single and Time Trial call `10AFF0`
with the signed seconds option at user `+1D7C`. Zero disables it.
`375B68` arms `+C8` with `60 × seconds + 180`. `375FB8` (Online
`286848`) skips the opening hold and the lap-zero automatic driver
(`2E6A28`). `33BD28` supplies `3C888888`. At `33C0E0` the EE
multiplies by the scheduler frame count before `37600C` multiplies by
60. The resulting decrement at normal speed is slightly below one.
An integer countdown or the closest host float for 1/60 loses a tick.
The [race session](../../src/tt/race_session.cpp) updates this counter
before the conductor, so the first sample on rider control is the step
after handover. A replay or a promoted ghost has no live time limit.

`3554A4` truncates the remaining ticks before rounding up to seconds.
`3524D0` subtracts three and clamps to zero. Below ten seconds the
label turns red. Event 9 tests the floating value against 180. This
can be one tick after the number first reads zero. `2F298C` calls
`30E838` (Online `22AA28`) between bike motion and the mode callback.
When the integer part is 179, every unfinished bike gets `F+64E=1`,
suppressing split notices. Source zero becomes source two. Unless the
current driver is 2–4, `42FE00` forces line six immediately and refreshes
its targets. Event 7 at zero starts a half-second
[exit fade](recording.md#exit-fade). Event 8 from the finish display
cancels a running timer.

The `arcade-options` case in [ttsession](../../tools/standalone.cpp)
compares all nine settings pairs, 648 contact and 108 road cases, and
6,060 timer samples against the original calls. The original initializer
leaves offsets `40..43`, `60..63` and the padding at `6A..6B` of the
wear block untouched. The comparison checks that they remain unchanged.
The [desktop test](../../tests/test_game.py) uses the 30-second option
at Laguna Seca. The Duel and Time Trial warnings coincide with transfer
to driver source two at ticks 2,057 and 1,981. Both return to Quick
Start 210 ticks later. The [Duel check](standalone.md) also runs TT's
`33C050` through the timer and then `2F2140` for every step. It checks
the raw counter, events 9/7/1 at 2,057/2,237/2,267, fade, both driver
records and both bikes. This is a staged start from the Arcade preview.
`--boundary trial-clock` stages the solo option on the loaded Laguna
Seca Free Run conductor. It agrees on all 2,191 ticks, including
events 9/7/1 at 1,981/2,161/2,191.

### Two-player options

The disc's Options project reads and writes four fields. `10A500`
and `3755C8` transfer them to the race. The [native menu route](../../src/game/route.cpp)
reads them with [GT4R's SplitRules](../../engine/gt4r/src/gt4r/race/split_battle.cpp).
The defaults are two laps, zero handicap, mild boost and no wear.

| Setting | TT US handling | GT4 Online comparison |
|---|---|---|
| Handicap | `3A1D50` uses the sign to choose the leading rider. With any handicap the leader stands 10 m before the line and the other rider at least 20 m before it. | Same as `208078`. The signed setting gives a distance from the line. |
| Mild boost | `3A1DD0 → 2F8AE8` selects mode 0 and 5% from 100 to 300 m. | Same at `2080F8 → 217A30`, including constants. |
| Strong boost | 10% from 30 to 200 m. Off sets mode `FF`. | Same at `217A30`. |
| Tire damage | `3A1DF0 → 2F8C28 → 2F8B68`. The first, second and last tread points in units of 10,000 are (8,12,16) or (4,6,8), with losses of (0,4,10) percent. | `208118 → 217AB0` writes different wear points. Reuse the GT4R builder after choosing TT's values. |

Without a handicap `2F1D8C` reads each runway grid point. Add half
a metre in height, turn the grid heading by π and shift behind the mark
by the bike's front extent. `30A66C` keeps the centre cast for the
initial triangle hint, including on a banked road where the front
wheel is on a different triangle. A handicap instead selects the line
sample. [The native regression](../../tests/test_ride.cpp) covers both
signs, wear, disabled settings and the first two rates.

For a separate comparison I ran the original `2F1878` in the local
interpreter on Laguna Seca with two TMAX RacingModified entries.
Both `90C`-byte vehicle states matched the native start on the grid
and with a +150 m handicap. In the latter run the second slot took
scale `3F814756` on step one. With the same setup, random seed and
hardware timer stub, both state blocks matched on countdown steps 20,
120 and 600. The first step had one-unit differences in the last bits
of two damper outputs. These sampled checks do not establish an exact
two-player race. The native replay header stores the competition
settings. Logs created before this change retain their fixed rates.

### Battle start controls

TT `10A458` (Online `107680`) reads the two Arcade selections.
`37B078 / 28AE28` moves the transmission bit from `+D4` and the four
settings at `+D8..E4` into the two player descriptors. The
`33E858 / 1B67E8` entry builder calls `3696A0 / 27CCA0`. With
descriptor `+166` set, `+190..194` become entry `+1170..1174`.
The Arcade project hides the car assist selector and sets both
assist switches for a stock bike. Keep these separate from TT's
riding mode. `10A610..658` reads the two modes from system
`+10DC..E0` and writes `+1176`. It copies the same strict judgment
setting to `+117E` on both entries. The disc enum is Normal 0,
Professional 1 and Semi-Pro 2. The menu shows Semi-Pro second.

The [setup comparison](../../tools/tt_battle_checks.cpp) keeps the
two loaded Laguna Seca bikes and their outfits. It skips screen
selection and scene allocation. It calls the option loop, descriptor
builders, entry writer and `3755C8` on the original side. The native
side starts from the [named settings](../../src/tt/ride_options.h)
also used by the desktop. The two schedulers then take the same pad
requests, including different pressures, rear brake, tuck and shift.
Each run compares the grid, all 600 countdown ticks and 360 riding
ticks. The three runs agree on 5,766 slot states, including the first
damper outputs. They supersede the short sampled comparison above.
Forcing a manual flag on a loaded scooter tests its handling in the
engine. The [automatic-only menu gate](options.md#transmission-and-camera)
remains in place.

| `ttsession` boundary | P1 and P2 | Manual flag | Handicap | Boost | Wear |
|---|---|---|---|---|---|
| `battle-grid` | Normal and Semi-Pro | P1 | 0 | Off | 2 |
| `battle-ahead` | Semi-Pro and Professional | P2 | +150 m | Mild | 1 |
| `battle-behind` | Professional and Normal | Neither | −250 m | Strong | 0 |

For the different shift delays on a standing grid and rolling
start see [the transmission checks](controls.md#shift-delay-at-the-start).

### Tread consumption and display

The [Battle comparison](../../tools/tt_wear_checks.cpp) starts with two
bikes built independently from `count1`. It applies the menu option to
the TT manager before `2F0D98`. It checks the real grip and peak force
at `2FB178 → 2FABE8`, the later tread and instantaneous outputs at
`2F7C20`, then the color lookup `2E5D80`. The inputs include both sides
of all three breakpoints, alternate control, pit state, surface 1,
zero load and high slip. There were 3,840 wheel cases, 128 in the top
band, 256 with a tread advance, and 2,560 color comparisons. Separately
`2E68A8` matched [the HUD](../../src/tt/bike_meter.h) on all 262,144
combinations of entry byte, control byte, setting and rider.

`battle-drive` sets the manager's `+14` to 1 in a private copy before
initialization. The two controllers use different throttle, brake and
steering patterns. Over 4,000 steps including the standing start,
the two sessions agreed through a fall and recovery. The nonzero
`W+B0` counts for the front and rear were 512 and 1,680 for player
one, 31 and 1,630 for player two. These count instantaneous readings.
They are independent of the slower changes to the displayed bands.

### License and Challenge results

Follow the verdict in `M+88`, the recorded time in `M+8C` and the
messages at `M+F4` separately. `C` is the conductor and `M` the race
manager. Finishing a test, opening a movie, switching the camera,
closing the recording and returning to the menu can all happen on
different ticks. The [native session](../../src/tt/race_session.cpp)
keeps the rider, course and opponent simulation running.

| GT4 Online | TT | Decision |
|---|---|---|
| `2B6E58`, `2B6F88` | `3A4F18`, `3A5048` | A fault or a missed target posts 10. In live mode the manager gets the verdict. Outside live mode a pass posts 5 at `3A523C`. |
| `2B6648` | `3A4708` | Challenge slot 24 also posts 5 once per finished bike. It tests `F+4D2` and the slot bit at `C+20A30`. License slot 24 is empty. |
| `28EA18`, `28EB20` | `37EC70`, `37ED78` | Dispatch finish events before decrementing the board's recording counter. Challenge overrides the handler at `37F3D0` (Online `28F178`). |
| `2900B8`, `28EF50` | `3804C0`, `37F1A8` | After the common update, check the positive result, process 10, then run the Challenge exit test. |
| `290130`, `290378`, `28F050` | `380538`, `380780`, `37F2A8` | Open a pass once, handle school misses, and select the Challenge movie according to verdict and field size. |

School Quick (`114738`) sets `M+DC` when it starts the recorded ride.
At `3A50C4` a successful crossing keeps the finished flag and end
driver, then returns before `305DD8 → 305C48` can update the best at
`F+634`. Leave the no-time sentinel there. This accounts for the last
467 and 369 differing frames of J-4 and J-5 respectively. For J-4 the
first difference was at step 1,465. The full-screen movie clears `M+DC`,
so it can predict the finish. The playback guard at `3A5274` still
suppresses the judge's time. [Three runs per lesson](recording.md#original-demonstrations)
check these cases separately. N-3 and N-4 can retain an elapsed time on
Quick without a posted score.

A lost pursuit sends **both 10 and 5** for the player. Testing with
10 alone hid the camera switch and the finish cue. Conversely, N-1
can pass with no 5. The license board reads `M+88` directly. See
[the sound dispatch](presentation.md#music-requests) and
[recording endpoints](recording.md#test-recordings).

| Player result | Movie | View | Recorded ticks after judgment |
|---|---|---|---:|
| School pass or timed miss | Yes | Riding, then staff where available | 480 |
| School or Challenge foul | Yes | Orbit in the movie window | 480 |
| Solo Challenge pass | Yes | Riding | 480 |
| Solo Challenge timed miss | Yes | Riding | 479 |
| Pursuit win | Yes | Orbit | 480 |
| Pursuit lost at the line | No | Orbit | No board cutoff |

A solo timed miss opens inside the event-5 pass. The counter already
decrements on that tick. For the other test movies it starts at 480
after the decrement. `37FD88` translates codes 1 and 2 to prize 0,
3 to 1, 4 and 5 to 2, and the remainder to 3. The US license title
ends in a newline. `371354` supplies no lecture. `37F038` leaves
the Challenge title, lecture and time difference empty. Multi-rider
failures also leave elapsed time empty. A time of 359,999,999 uses
the original placeholder. The [movie interface](../../src/game/results.cpp)
reads these values independently of the career record.

On failure the movie animates its `screen` rectangle. The renderer uses
that frame's bounds and transform to draw the live view against black.
A timed School finish can also switch to the [staff scene](../../src/game/license_finish.cpp).
On each retail disc, 23 of the 40 lessons supply a stopping place in
the road section. A second place positions the staff during the run.
N-3, N-4, N-10, J-3, J-10, E-3, E-10 and all ten Super tests have no
section. On the US disc, `34AEE8` returns zero places in that case and
`3C9870` skips staff setup. A timed finish keeps the riding view.

GT4R's `LicenseScene` plays TT's regional staff motions and camera.
At the fade the renderer parks a copy of the bike there, leaving the
recorded rider and the end driver on their original path.

`380890 → 31AAD8` selects finish camera 6. `325E90 / 325EE0`
(Online `241930 / 241980`) use a four-metre orbit, 30° inclination,
65° horizontal view and a half-degree increment. [TestBoard](../../src/tt/race_result.h)
uses GT4R's finish camera at the origin before translating to TT's
substep-interpolated body position. This keeps the basis stable far
from the course origin. A movie exit requests the half-second fade.
A lost pursuit waits for a new confirm, cancel or Start edge or an age
strictly greater than 20 seconds, then requests a one-second fade.
The age test precedes the increment.

`ttsession --boundary test-result` uses the N-1 board and the FTR
preview's prepared Challenge object. It supplies the verdict, driver
finish bit, manager links and primary event, then runs the original
slot 24 twice, display dispatch, board update and movie queries.
The checks cover 28 cases, 26 movies, 140 returned values, 54 music
requests, 1,024 button cases and two uninterrupted timeouts. Each
timeout takes 1,201 further ticks after opening. Both camera runs cover
721 advances including wrap. Yaw is compared by word. The renderer
basis tolerance is 0.000002, with one millimetre for translation
and transformed eye. The movie backend, value transport, caption
drawing, recorder close and interpreter semaphore calls are substituted.
[Standalone runs](standalone.md#after-the-verdict) check the actual
conductor messages. The desktop tests run the movie itself.

### Battle finishes and the live result

`3A1E78`, counterpart of Online `2081A0`, records a lap at `305DD8`.
Finish at the configured lap or on the next crossing after the leader
in the **previous order** has already finished. The slot posts event 5,
calls `2E4EF0` with reason 3 and saves its interpolated milliseconds.
Unlike `2FBA68` this path never arms the single-player timer at
`C+20A44`. A stopped opponent is free to continue. A finished rider
keeps the automatic driver. The original still reads pedal input into
`F+481` on the next step before the driver takes over.

The mode is still live at this point. From the captured split race,
the scene at manager `+84` owns ResultArcade at `+32B00`.
`37ED78` delivers each finish to `37E390`. The board at `+4/+370`
accepts slots 0 and 1 respectively through `37D868`. `37E4E8` opens
the movie for either, sets `+808` and posts event `17` through
`37E550`. While the page runs, `37E190` keeps updating the remaining
rows. The `CB_RACEEXIT` callback at `37DD28` posts event 1 to the
manager. `10A688…10A6E8` (Online `107680` function) dispatches
vf105 first in mode 0 and then mode 2. An exit code of 4 from either
restarts live play. [The game](../../src/game/race.cpp) uses
[GT4R's result board](../../src/tt/race_result.h) and TT's movie.

**One intentional display correction.** In the staged close finish
the first event is slot 0, yet slot 1 crosses in 3,935 ms and slot 0
in 3,939. TT sorts them correctly. `37E734` formats the runner-up
before row zero initializes `+7F8`. In this capture the old word was
`10100D0D`, giving `+269487371LAPS`. Online `28E4A0` and retail
`3E0030` share the calculation. The value left in memory can vary.
[The comparison](../../tools/standalone.cpp) checks the original
string from that prior word, counts the stale row separately and
checks that the port resolves the winner first and displays
`+0'00.004`. No timing or ranking value is changed by the correction.

[The native Battle ride](../../tests/test_ride.cpp) drives a one-lap
Laguna Seca race with `ttya0024`. The first rider finishes in
127,947 ms on step 7,677 while the second remains on course.
[The app test](../../tests/test_game.py) uses the same inputs through
the title and split menus. It leaves the live result, opens the replay
and returns to course selection. Separate tests exercise retry and
both viewport arrangements.

### Live single-player and championship results

`339348` installs the original result movie in live Arcade. The
championship callback `37F4E0` also delegates to `37D610`.
[The desktop game](../../src/game/race.cpp) keeps ticking after slot
zero finishes. `37EC70` (Online `28EA18`) decrements the recorder's
480-tick countdown on the opening step itself. The [input log](../../src/tt/ride_log.cpp)
therefore includes at most 479 additional steps. The bikes, standings
and background continue until the player exits.

The controlled `single-finish` case uses a four-bike Tsukuba start.
It stages the same crossings in both programs, then compares the
conductor state, live rows and recorder countdown. The player crosses at
tick 159, a second rider at 202, a lapped rider at 294 and the last rider
at 724. The last recorded frame is 638. Across 1,890 steps the two
schedulers agree on 7,564 rider states including the initial grid.

Two details matter after the line. `2EC540` still calls `4367F8` for
the player's suggested gear under automatic control. In `2F24E4` the
whole field plans its inputs before the later force passes. The
following rider at `432AC0` needs the leader's forward speed from that
earlier phase even if the leader occupies a lower slot.

[ResultChampionship](../../src/game/results.cpp) shows points added in
race order, the previous standings during addition and the new standings
afterward. `37F578` keeps finish order for tied points in each sort.
`GETPOINT` uses the last character of a row name like `R2`. On
both transitions `37F790` and `37F860` update the bike index at
`+374` with the name. `37DF24` uses this index to draw the icon.
`37EAA8` has two text destinations. The ranking transition rewrites
`+378` (the time field) and leaves `+398` (`GETPOINT`) in addition
order.

The regular [Duel test](../../tests/test_ride.cpp) drives a Honda FTR over
one lap of Laguna Seca with a Yamaha TW225E, saves and replays the
finish and checks both bikes at recording close. A desktop run of those
inputs reaches the results at tick 8,262, then playback and Quick Start.

The [nine-lap desktop test](awards.md#verification) checks the point
rows before and after addition and sorting, including the slot used for
the bike icon. In the three TMAX rounds the leader triggered results
at ticks 25,862, 20,992 and 27,125. The player's recorded times were
426,979, 346,045 and 448,088 ms. The game returned to replay each time.

## Checks

```sh
build/tttrace --timing "$TS1"
build/tttrace --timing "$RIGHT0"
build/tttrace --paired "$TS1" 9800
```

The first two run the original routines with controlled inputs in
a private interpreter. Both select Single Player dispatch for the
test, even when the starting grid is the two-slot Fuji recording.

| Check | Four slots | Two slots |
|---|---:|---:|
| Setup, both clocks, ordered slots, ranks, gaps, five pace modes | 401,408 | 188,416 |
| Crossing outputs and event arguments over 8,192 steps | 100,317 | 100,317 |
| Split arrays and lap deficit notices over 4,096 cases | 81,920 | 81,920 |
| Single Player finish decisions, best lap and changes of control | 40,960 | 40,960 |
| Different fields | 0 | 0 |

Each crossing sweep produced 733 splits, 345 starts, 974 laps,
374 section starts and 861 goals, including 499 steps with multiple
events. It substitutes marker queries and observes callback arguments.
The separate result sweep produced 1,109 finishes, intercepted the
event notification and suppressed the outward score message. This
tests the decision independently of menu or display code.

The [continuous run](race-validation.md#independent-native-substitutions)
also substitutes the clocks, place order, gaps and group pacing
on every step. The crossing dispatcher keeps original mode callbacks
at marker hits and recording-dependent steps.

