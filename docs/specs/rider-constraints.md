# Detached rider limb limits and joint pulls

`335FC8` calls `334BD8` (limb limits) and `331240` (joint pulls) once per
substep, after the integration. See [falls](fall.md#substeps-and-contacts),
the [joint pass](rider-joints.md) and the [contact passes](rider-contacts.md).
The GT4 Online Beta counterparts are `265918` and `261F80`. `delta` (with
`OFF=1`, comparing immediates and offsets too) finds every word identical
apart from call targets. The helpers are
`3E6258/3E6290/3E62C8` (`x/y/z_axis`), `3E6350` (`rotate`), `3E7EB0`
(`signed_angle`, arguments `out, a, b, axis`), `453F60` (VU0 cross),
`44E020` (`axis_angle`, with half-angle `sincos` at `4A6328`), `453FD0`
(`mul`, VU0 lanes; the same operations as `posture::mul`) and `3C6110`
(`Body::apply_joint`). The integration `3C5D30` already uses `44E020` and
`453FD0`, and its bodies match the recorded runs.
[`rider_constraints.cpp`](../../src/tt/rider_constraints.cpp) implements
both calls, the call-site gate and the construction draws. Constants are
listed with the raw bits that the source uses.

## Call site and order

Per substep `335FC8` runs ground contacts, `3375D8`, resolve, integrate,
then clears accelerations and both corner sets (`3C5A40/3C5AB0`) and the
head flags (`336820/336824`). The following steps come next:

1. `336828…336868`: if `D[10EC] < 0`, any of the twelve hits at `sp+4D0`
   (segments 0–10 and the head, from this substep's ground detection) sets
   `D[10EC] = D[10E0]`. [`note_first_contact`](../../src/tt/rider_constraints.h)
2. `33686C…3368C8`: if `0.5 (3F000000) < dot(z_axis(q0), n0)`, where `n0`
   is the normal of segment 0's ground plane at `sp+370`, call
   `334BD8(D, h)`. `h` is `f24 = dt / D[10DC]`. [`limbs_due`, `limit_limbs`]
3. `3368D0`: `331240(D)`, unconditionally. [`pull_joints`]
4. The wall group (`3368D8…336A18`, [`wall_contacts`](rider-contacts.md#calls-from-335fc8))
   and `338D18`.
5. `336A24…336A48`: `D[10E4] += h`, `D[10E0] += h`, then the substep count
   decreases. [`LimbClock::tick` covers `10E0`]

[`correct_after_integration`](../../src/tt/rider_constraints.h) performs steps 1–3.
`pull_joints` writes only the force and torque accumulators. The next
substep's first resolve (`3C5B68`, after gravity) consumes them. After the
last substep they remain in `D` for the next frame. Do not clear them at the
frame boundary.

## Initialization

| Word | Type | Set by | Value |
|---|---|---|---|
| `D+10E0` | float | `32FBB8` | 0. `335FC8` never resets it. |
| `D+10EC` | float | `32FBB8` (`32FC64`) | −1 (`BF800000`) |
| `D+10D4` | s32 | producer `3B21D8…3B2294` | Kept if non-zero, otherwise drawn as 2, 3 or 4 |
| `D+10F0` | float | producer `3B229C…3B2320` | `(0.25·u) + 0.5` |
| `D+10DC` | s32 | producer `3B2578…3B25A4` | Substep count, see [falls](fall.md#dispatch) |

The draws use the producer's generator word, a local of `3B0F80` at its
`sp+400` that the caller owns. Each draw sets `x = x·0x0900D309 + 1`
(mod 2³²). The word is converted as an unsigned value. When the top bit
is set, `(x>>1)|(x&1)` is converted with the EE's chopped `cvt.s.w` and
then doubled. The result is multiplied by `2F800000` (2⁻³²). For the
style, `u' = (1·u)+0` is compared with `3E999999` (2 below), then with
`3F199999` (3 below, otherwise 4). A non-zero descriptor skips this draw.
The delay always takes one draw. See `unit_draw` and `start_limb_clock`.
`D+10D4 = 1` disables `334BD8`. The [seated wall sweep](rider-clearance.md)
sets this value at `3BBD70` through `J+1D34`, since `D = J+C60`.

## Limb limits, 334BD8

### Gates

The call returns unchanged if any of the following holds, in order:
`D[10EC] < 0`; `D[10E0] − D[10EC] < D[10F0]`; `D[10D4] == 1`;
`vx² + vz² < 41F6E9DF ((20/3.6)²)` for the pelvis velocity `v0`. The
fourth gate does not use the Y component.

### Selection

Let `r = 3F3504F3`, `a = rotate(q0,(r,r,+0))`, `b = rotate(q0,(r,−r,+0))`,
`da = dot(a,v0)` and `db = dot(b,v0)`.

| Condition, tested in order | Limbs |
|---|---|
| `0 ≤ da` and `0 ≤ db` | right arm, right leg |
| `0 ≤ da` and `db < 0` | left arm, right arm |
| `da < 0` and `db < 0` | left arm, left leg |
| otherwise (`da < 0` and `0 ≤ db`) | left leg if `D[10D4] == 2`, else right leg |

### Arms

`z2 = z_axis(q2)`. The left arm uses `s = x3 = x_axis(q3)`. The right arm
uses `s = −x4`. The angle `θ` starts at π/2 (`3FC90FDA`).

1. `c = z2 × s`. If `0.01 (3C23D70A) < (cx²+cy²)+cz²`, `n = c·rsqrt(1,|c|²)`
   and `θ = signed_angle(z2, s, n)`. If `20° (3EB2B8C1) < θ`, set
   `q_upper = mul(axis_angle(n, −min(h·418BA057, θ − 3EB2B8C1)), q_upper)`.
   `418BA057` is 1000°/s.
2. If `θ < 70° (3F9C61A8)`, let `w = rotate(q_upper, (+0, r, −r))` using the
   turned upper orientation.
   - Left: `φ = signed_angle(−x3, −x5, w)` with the original `x3`. If
     `−70° (BF9C61A8) < φ`, `q5 = mul(axis_angle(w, −min(h·41490FDA, φ + 3F9C61A8)), q5)`.
   - Right: `φ = signed_angle(−x4, −x6, w)`. If `φ < 3F9C61A8`,
     `q6 = mul(axis_angle(w, min(h·41490FDA, 3F9C61A8 − φ)), q6)`. Here
     the angle is positive.

   `41490FDA` is 4π, or 720°/s. A short cross product leaves θ at π/2, so the
   elbow is skipped.

### Legs

`y0 = y_axis(q0)` comes after the arms; `q0` is not changed. For the left
leg (7, 9) and the right leg (8, 10) the code is identical:

1. `xt, zt` are the thigh's X and Z axes. `ψ = signed_angle(y0, zt, xt)`.
   If `3EB2B8C1 < ψ`, `qt = mul(axis_angle(xt, −min(h·41C90FDA, ψ − 3EB2B8C1)), qt)`.
   `41C90FDA` is 8π.
2. Always: `χ = signed_angle(zt, zs, xs)` with the thigh's **original** `zt`.
   Let `bound = 3FC90FDA − ψ`. If `χ < bound`,
   `qs = mul(axis_angle(xs, min(h·41490FDA, bound − χ)), qs)`.

### Settling

A limb is corrected when either of its segments turned. Flags `sp+10C/110/114/118`
are set in order left arm, right arm, left leg, right leg. For each one,
both segments' spins become +0. Each velocity becomes
`(v0·3F666666) + (v·3DCCCCCC)`, that is `0.9·v0 + 0.1·v`, with `v0` copied
at entry. The function writes only these quaternions, spins and
velocities. It does not renormalize. The spin's W lane is the leftover
from a stack copy and is not represented.

## Joint pulls, 331240

Straight-line code, 10 `3E6350` and 8 `3C6110` calls. A joint point of
segment `i` is a box end plus its center offset, computed lane by lane:
`Y(i,±) = (+0+o.x, ±h.y+o.y, +0+o.z)` and `X(i,±) = (±h.x+o.x, +0+o.y, +0+o.z)`.
`h` is the half size at `+F0` and `o` the offset at `+160`. Here
`P(i,l) = rotate(q_i, l) + x_i`. For a pair, `g = (P(b,lb) − P(a,la))·k`,
then `apply_joint(a, la, g)` and `apply_joint(b, lb, −g)`, negating each lane.

| Order | a, la | b, lb | k |
|---|---|---|---|
| 1, 2 | 0, `Y(0,−)` | 1, `Y(1,+)` | 0.5 (`3F000000`) |
| 3, 4 | 1, `Y(1,−)` | 2, `Y(2,+)` | 0.5 |
| 5, 6 | 3, `X(3,−)` | 5, `X(5,+)` | 5 (`40A00000`) |
| 7, 8 | 4, `X(4,+)` | 6, `X(6,−)` | 5 |

All four spine points are rotated before the first call. The listing also
rotates `X(3,+)` and `X(4,−)` but never uses them. `rotate` is pure, so
the source omits them. Body 1 receives two calls, in the order above. The
thighs and shanks get no pull. Because `|h.x| = |o.x|` for the upper arms
(`3E199999`), their joint point is on the segment's center line (local X = 0).
That is the listing's arithmetic and has not been adjusted.

## Boundary

The API takes the eleven `Body` records, a `LimbClock` record for
`10E0/10EC/10F0/10D4`, the substep `h`, the twelve ground detection results
and segment 0's ground plane normal. It does not run the substep loop or
integrate. It does not choose planes, run the wall group or `338D18`,
advance `D+10E4` or perform the settling check. `fall::Doll::advance`
has no hook for this stage. A caller wiring it in must run
`correct_after_integration` after its per-body integration and clears, and
before any wall contacts, in every substep. The caller must keep `LimbClock`
with the doll, tick it after the wall stage and leave the pull forces in
`Body::force/torque` for the next resolve.

## Verification

The decoding was checked with a symbolic pass over the listings, using
`tt/disasm.s` (image base `100000`). It follows registers, stack slots and
`D` offsets through each call, along the arm, leg and settling paths.
Every write to `D` was accounted for. `331240` writes to `D` only through
`3C6110`.
[`test_rider_constraints.cpp`](../../tests/test_rider_constraints.cpp)
is synthetic. It covers gates, selection, rates and caps, both elbows, the
knee bound, settling, the eight pulls against a host-float form, call-site
order and the draws. Deliberate sign, gain, selection and order changes to
the source make it fail. It does not establish bit-level agreement. The CMake
target is `tt_rider_constraints_test`. [The native substep loop](../../src/tt/rider_doll.cpp)
calls both routines. The [continuous Fuji check](fall.md#continuous-native-fall)
compares the state they help produce after each tick. It does not make a
separate assertion on every intermediate write inside these two functions.
The [seat update](../../src/tt/rider_state.cpp) supplies the random word before
the first substep.
