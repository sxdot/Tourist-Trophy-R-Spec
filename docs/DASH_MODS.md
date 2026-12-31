# Working dashboards for mod bikes

> This needs a version of Tourist Trophy R-Spec newer than 1.0.0. In 1.0.0, and in test builds from before
> December 31, 2026, the dash does not work.

A mod bike with its own body can have a working dash:

- **Needles** for the tachometer and the speedometer
- **Digital numbers** for speed, revs and gear
- **A bar tachometer** that fills as the revs rise
- **A shift light**

Everything is optional, and you can mix them. A needle tach with a digital speedo is fine.

You need a bike mod with its own `.glb` first. See [Adding bikes](BIKE_MODS.md).

## How it works

1. In your 3D program, make each moving or lit piece of the dash **its own object** and give it a name.
2. Export the bike's `.glb` as usual.
3. Add a `[dash]` section to `bikes/<label>.ini` that says what each object does.

Positions are in the same coordinates as `[rig]`, in meters: **x** to the bike's left, **y** up from the
ground, **z** forward from the middle of the wheelbase.

**Using Blender?** Blender has Z up, so its numbers need swapping. For a bike that faces -Y in Blender and
is exported with **+Y Up** on:

| In the `.ini` | From Blender |
|---|---|
| x | X |
| y | Z |
| z | -Y |

## Quick start: one tach needle

Model the needle pointing at **0**, name the object `tach_needle`, then add:

```ini
[dash]
tach_pivot = 0.05 0.98 0.52
tach_axis = 0 0.42 -0.91
tach_sweep_deg = -240
tach_max = 14000
```

The needle now turns 240 degrees clockwise between 0 and 14,000 rpm.

## Needles

Name the objects `tach_needle` and `speed_needle`. Both take the same settings:

| Tachometer | Speedometer | What it does |
|---|---|---|
| `tach_pivot` | `speed_pivot` | The point the needle turns around: the middle of its hub. **Needed** |
| `tach_axis` | `speed_axis` | The direction the dial faces, pointing **out of the dial toward the rider**. **Needed** |
| `tach_sweep_deg` | `speed_sweep_deg` | How far the needle turns from 0 to the last number. **Negative is clockwise** as the rider sees it. **Needed** |
| `tach_points` | `speed_points` | For an uneven dial, in place of the sweep and the max. See below |
| `tach_max` | `speed_max` | The last number on the dial. `tach_max` is `max_rpm` from `[powertrain]` if you leave it out, and is needed if the file has neither. `speed_max` is needed |
| `tach_parent` | `speed_parent` | `chassis` or `bars`, for this needle only |

**Finding the axis.** A dial facing straight back at the rider is `0 0 -1`. One lying flat, facing the sky, is
`0 1 0`. Most are in between. For a dial tilted back from upright by an angle:

| Tilt from upright | Axis |
|---|---|
| 0° | `0 0 -1` |
| 15° | `0 0.26 -0.97` |
| 25° | `0 0.42 -0.91` |
| 35° | `0 0.57 -0.82` |
| 45° | `0 0.71 -0.71` |

The length doesn't matter, only the direction.

**Finding the sweep.** Measure the angle on the dial between 0 and the last number, going the way the needle
moves. If 0 is at 7 o'clock and the last number is at 5 o'clock, that is 300 degrees, so `-300`.

**Why `tach_max`?** Many dials go past the redline. A bike that revs to 12,500 may have a dial numbered to
14,000. Without `tach_max = 14000`, its needle would read too high.

**Uneven dials.** If the numbers aren't evenly spaced, list points as `reading:degrees` in place of `sweep_deg`
and `max`:

```ini
tach_points = 0:0 4000:-50 8000:-140 14000:-240
```

- Degrees are counted from **the pose the needle has in your `.glb`**, not from straight up
- Negative is clockwise, as with the sweep
- Use 2 to 32 points, with the readings rising. The needle moves evenly between them and stops at the ends
- A needle modeled pointing at 0 starts with `0:0`. One modeled straight up on the same kind of dial would use
  `0:120 14000:-120`

`speed_points` works the same way, in `speed_units`.

## Chassis or bars?

`parent` says what the dash is fixed to:

- `chassis`: stays still when you steer. For sport bikes with the dash on the fairing
- `bars`: turns with the handlebars. For naked bikes with the dash on the top yoke

```ini
[dash]
parent = bars
```

This covers the whole dash, and is `chassis` if you leave it out. `tach_parent`, `speed_parent`,
`rpm_parent`, `gear_parent`, `bar_parent` and `shift_parent` each change one item. `speed_parent` covers both
the speed needle and the speed numbers.

The rest of the dash, such as its case and dial face, follows the normal bike rules: put it under the
`chassis` or `bars` node to match.

## Digital numbers

You make **one picture** with all the digits, and **one flat rectangle** for each digit on the dash. The game
picks which digit each rectangle shows.

**The picture** is a PNG with 11 cells of equal width, side by side:

```
0 1 2 3 4 5 6 7 8 9 N
```

`N` is for neutral. Make the background transparent. 704 x 96 pixels, so 64 x 96 a cell, is a good size.

**The rectangles** each need a UV map that fills the whole 0 to 1 square, the right way up. In Blender, a new
plane is already mapped that way. **Don't lay them out along the strip**: every rectangle
uses the same full square, and the game picks the cell. The gear uses the same picture: 1 to 6 are the normal
digits and N is the last cell.

Name them whatever you like, then list the names **from left to right**:

```ini
[dash]
digits = pictures/digits.png
speed_units = kmh
speed_digits = speed_1 speed_2 speed_3
rpm_digits = rpm_1 rpm_2 rpm_3 rpm_4 rpm_5
gear_digit = gear
```

| Setting | What it does |
|---|---|
| `digits` | The picture for every number on the dash |
| `speed_digits` | The speed's rectangles, left to right |
| `rpm_digits` | The revs' rectangles, left to right |
| `gear_digit` | One rectangle: the gear, or N |
| `leading_zeros` | `yes` shows 087, `no` shows 87 with the first place blank. `no` if you leave it out |
| `speed_digits_picture`, `rpm_digits_picture`, `gear_digits_picture` | A different picture for one of them, with the same 11 cells |

Cover any numbers printed on your model's own screen, or they will show behind yours. A dark flat panel works
well: put it just above the screen, and the digits about 1 mm above the panel.

A number too big for its places shows all nines, so give the speed three places and the revs five.

## Speed units

```ini
speed_units = mph
```

- `kmh`: always km/h. Used if you leave it out
- `mph`: always mph
- `player`: whichever the player has chosen in the game

This sets the units of the speed numbers and of `speed_max`. Don't use `player` with a needle, because the
numbers painted on the dial can't change.

## Bar tachometer

Make each segment its own object, then list them **from the first to light to the last**:

```ini
[dash]
tach_bar = bar_01 bar_02 bar_03 bar_04 bar_05 bar_06 bar_07 bar_08
tach_bar_range = 2000 12000
```

`tach_bar_range` is the revs where the first segment lights, then the last. The others are spaced evenly
between them. If you leave it out, it runs from 0 to `max_rpm`.

A segment is shown only while it is lit. To see the unlit ones, model dark copies just behind them as part of
the dash.

## Shift light

```ini
[dash]
shift_light = shift
shift_rpm = 11500
shift_blink = yes
```

| Setting | What it does |
|---|---|
| `shift_light` | The object to show |
| `shift_rpm` | The revs it comes on at. **Needed** |
| `shift_blink` | `yes` flashes, `no` stays on. `no` if you leave it out |

Like the bar, it is shown only while lit.

## Colors and glow

Numbers, bar segments and the shift light glow, so they can be read at night. Their colors come from your
digits picture and your materials: make the last bar segments red for a redline, for example. Needles are lit
like the rest of the bike.

## Complete examples

### Classic: two needles on the bars

Objects: `tach_needle`, `speed_needle`

```ini
[dash]
parent = bars

tach_pivot = -0.06 1.02 0.44
tach_axis = 0 0.57 -0.82
tach_sweep_deg = -270
tach_max = 12000

speed_pivot = 0.06 1.02 0.44
speed_axis = 0 0.57 -0.82
speed_sweep_deg = -270
speed_max = 160
speed_units = mph
```

### 2000s sport bike: needle tach, digital speed

Objects: `tach_needle`, `speed_1`, `speed_2`, `speed_3`, `shift`

```ini
[dash]
parent = chassis

tach_pivot = 0.02 0.98 0.52
tach_axis = 0 0.42 -0.91
tach_sweep_deg = -240
tach_max = 16000

digits = pictures/digits.png
speed_units = player
speed_digits = speed_1 speed_2 speed_3

shift_light = shift
shift_rpm = 14000
```

### Modern: fully digital

Objects: `speed_1` to `speed_3`, `gear`, `bar_01` to `bar_10`, `shift`

```ini
[dash]
parent = chassis

digits = pictures/digits.png
speed_units = kmh
speed_digits = speed_1 speed_2 speed_3
gear_digit = gear
gear_digits_picture = pictures/digits_large.png

tach_bar = bar_01 bar_02 bar_03 bar_04 bar_05 bar_06 bar_07 bar_08 bar_09 bar_10
tach_bar_range = 1500 12500

shift_light = shift
shift_rpm = 11800
shift_blink = yes
```

## If something looks wrong

| What you see | What to check |
|---|---|
| The needle turns the wrong way | Change the sign of `sweep_deg`, and check the axis points toward the rider |
| The needle swings around in a circle or leaves the dial | The pivot isn't at the middle of its hub. In Blender, check you swapped the numbers |
| The needle sinks into the dial or lifts off it | The axis doesn't match the dial's tilt |
| The needle reads wrong everywhere, but right at 0 | `tach_max` or `speed_max` isn't the last number on the dial, or the sweep is off |
| The needle is wrong at 0 | It wasn't modeled pointing at 0 |
| Numbers are backward or upside down | The rectangle's UV map is flipped |
| Numbers are in the wrong order | List them left to right **as the rider sees them** |
| Half of one digit and half of the next | The picture's 11 cells aren't the same width |
| Other numbers show behind yours | They are printed on the model's own screen. Cover it with a dark panel |
| Numbers flicker | The rectangle is touching the screen behind it. Move it 1 mm toward the rider |
| Nothing moves | The object's name doesn't match the `.ini`, or was joined to another object |
| The dash stays still while the bars turn, or the other way around | `parent` |

The dash reads 0 and N in the menus. To see it up close while riding, press the view button until you
get the **Helmet** view, the one that shows the front of the bike and its dash.

If a rectangle, segment or picture in the `.ini` can't be found, the rest of the dash still works. A mistake
in the settings themselves, such as a `shift_light` with no `shift_rpm`, leaves the whole bike out of the game until
it is fixed. Both are explained in `ttr.log`, in the game's data folder: look for lines with `[dash]`.
