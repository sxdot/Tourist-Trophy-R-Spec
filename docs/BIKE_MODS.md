# Adding bikes

A mod can add new motorcycles. It works like Gran Turismo 4 Revisited's car mods: a small text file names a
**donor**, a bike on your disc, and what is different. Everything the file leaves out is the donor's.

```
mods/my_bike/
    mod.ini                  the mod's name, author and version
    bikes/<label>.ini        one file per bike
    models/<name>.glb        the bike's own body (optional)
    pictures/thumb.png       the bike lists' picture (optional)
```

The bike is in Arcade Mode from the start, on the same lists as its donor, and in the bike picker, Free Run,
Time Trial and the CPU's grid. In TT Mode it is won as the disc's bikes are: Challenge Mode has a race for it beside
its donor's, and winning that puts it in the garage. See [`[career]`](#career).
Mod bikes cannot be ridden online, and a PS2 memory card cannot hold them. If the mod is removed, a rider file
keeps the bike's lines and lap times, and the bike is back when the mod is.

## The bike file

```ini
[bike]
label = honda_cbr650r_19         ; a-z, 0-9 and _; start it with the maker
name = Honda CBR650R '19
maker = honda
donor = honda_cbr600rr_05        ; a bike of the disc
year = 2019
category = normal                ; normal or racing

[body]
weight_kg = 208
length_mm = 2130
height_mm = 1150
wheelbase_mm = 1450
front_weight_pct = 50

[powertrain]
cc = 649                         ; the events' displacement classes go by it
displacement = 649               ; the text on the specifications page
curve = 2000:45 8500:64 12000:56 ; rpm:Nm, 2 to 24 points
max_rpm = 12500
idle_rpm = 1300
sound_id = 1207                  ; another bike's engine sound

[drivetrain]
gears = 3.071 2.352 1.888 1.560 1.370 1.214   ; 2 to 6
final_drive = 2.8                ; the sprockets, 42 / 15
primary = 1.69                   ; the engine's reduction to the gearbox

[tires]
front = 120/70R17
rear = 180/55R17

[model]
file = models/honda_cbr650r.glb

[paints]                         ; replaces the color of the materials named "paint"
Grand Prix Red = #B00A12

[dealer]
thumb = pictures/thumb.png
```

`power_ps` or `torque_nm` in `[powertrain]` scales the donor's curve instead of `curve`.
`[raw.<TABLE>]` sets bytes of the bike's own rows, as in a car mod. Tourist Trophy's `CHASSIS` rows have
80 bytes of rig values first (the `[rig]` section writes them) and Gran Turismo 4's fields from 0x50 on.

### [career]

The bike's challenge in TT Mode is a copy of its donor's: the same class, course, laps and rivals. All of this is optional.

```ini
[career]
challenge = yes                  ; no: Arcade Mode only. Or a bike of the disc, to copy its challenge instead
course = tt_mini                 ; another course, a mod's too
laps = 3
```

A challenge on a mod's course is only there while that course is installed. If the bike's mod is removed, the rider file
keeps the win. A PS2 memory card cannot hold it.

## A body of its own

The `.glb` is a glTF binary in meters: +Y up, the bike facing +Z, upright with its wheels on the ground and
its forks and swingarm where they rest with nobody on it. PNG textures only. The moving parts are nodes with
these names. A node with another name goes with the named node above it, or with the chassis.

| Node | What it is |
|---|---|
| `chassis` | the frame, engine, tank, fairing and seat. Needed |
| `bars` | what turns with the bars and does not slide: upper forks, yokes, grips, levers |
| `fork` | what slides up and down on the fork: lower legs, front fender, front calipers |
| `swingarm` | the swingarm, chain, rear caliper |
| `front_wheel`, `rear_wheel` | the tires, rims and discs. A wheel left out is the donor's |
| `shadow` | a simple shape for the shadow (optional, else the whole body casts it) |

Materials are recognized by a word in their name, as in a car mod: `paint` takes the chosen color and reflects,
`glass`, `chrome` or `metal` reflect, `brake` or `tail` light up while braking, `lamp` or `light` glow, and
anything else is lit plainly. `[material.<name>]` sets one material's lighting.

### [rig]

The game steers, sits the rider and works the suspension by these points, in the `.glb`'s own coordinates
(x y z in meters). `pivot` is needed with a body of its own. The others keep the donor's place, measured from
the pivot, so give all of them for a bike of another shape.

| Key | |
|---|---|
| `pivot` | the swingarm's pivot, on the bike's center line |
| `head`, `fork` | two points on the steering axis: its upper and its lower end |
| `front_axle`, `rear_axle` | the wheels' centers |
| `front_tire`, `rear_tire` | a tire's radius and width |
| `front_rim`, `rear_rim` | a rim's radius |
| `steer_deg` | how far the bars turn each way |
| `seat`, `seat_back`, `passenger` | where the rider sits, how far back they can slide, the second seat |
| `grip`, `grip_axis` | the middle of one grip and the direction it points outward. The other is its mirror |
| `peg` | one foot peg. The other is its mirror |
| `stand` | the foot of the side stand |

### [dash]

Needles that turn, digital speed, revs and gear, a bar tachometer and a shift light: see
[Working dashboards](DASH_MODS.md).

### [lamps]

`head`, `tail` and `brake` place the lamps' glow, as in a car mod: `head = 0.1 0.9 0.7, -0.1 0.9 0.7`. What a
lamp leaves out is taken from the donor's nearest lamp.

## Limits

- A mod's body has one level of detail. Keep it near 60,000 triangles.
- A mod's own wheels turn without the disc's motion blur.
- The donor's gauges do not show on a mod's own body. Give it its own: [Working dashboards](DASH_MODS.md).
