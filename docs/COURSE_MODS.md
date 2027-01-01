# Adding courses

A mod can add new courses. The files are those of Gran Turismo 4 R-Spec's course mods, so a course made for
one game is used in the other as it is: the same ZIP, with nothing to change. See
[courses made for GT4](#courses-made-for-gt4) for the few that also need a Gran Turismo 4 disc.

```
mods/my_course/
    mod.ini                  the mod's name, author and version
    courses/<label>.ini      one file per course
    files/crs/<label>        the course file
    files/crs/<label>.ad     its driving lines, for the CPU riders
    pictures/                its pictures (optional)
```

The course is on Arcade Mode's course strip, on TT Mode's course page for practice, in the R-Spec menu's
Quick race and Event creator, and in the online lobby's course list. A mod bike's
challenge in TT Mode can be [held on it](BIKE_MODS.md#career). Its lap times are kept with the rider.

## The course file

```ini
[course]
name = Special Stage Route 11
short_name = SS Route 11         ; under its thumbnail, about 16 letters
category = original              ; circuit, city or original: the page's tab
cars = 6                         ; the most on it in the disc's own races, 1 to 6
surface = tarmac
description = A night course of fast expressway straights and tight city corners.

[pictures]                       ; PNG files of the mod
photo = pictures/photo.png       ; 640 x 448, in place of the course's movie
logo = pictures/logo.png         ; its name, on nothing, up to 170 x 72
map = pictures/map.png           ; its outline, on nothing
thumb = pictures/thumb.png       ; 144 x 58, on the course strip
```

Only `[course]` is needed. A label is `a-z`, `0-9` and `_`, and cannot be one the disc has. What a mod leaves
out is made: the logo is the name in the game's own letters, the map is the course file's, the thumbnail is
the photo's middle, and the photo is a plain ground with the map. Pictures may have more pixels than the
sizes above and are shown at those sizes.

`base = <a course of the disc>` starts from that course and swaps parts of it. The rules are the engine's, in
[its modding guide](https://github.com/sxdot/GT4-SpecII-Revisited/blob/main/docs/MODDING.md#mod-courses).

## Courses made for GT4

A GT4 course mod often starts from one of that game's own courses, such as `base = autumn`, or takes a part of
one, such as `sky = tsukuba_wet`. The game finds each of them in this order:

1. **Another course mod** of that name.
2. **Tourist Trophy's own version.** `autumn` is `tt_autumn`. TT has its own version of 38 of GT4's courses. Their
   sounds, tire smoke and effects are the same data. The roads, scenery and light differ a little.
3. **The player's Gran Turismo 4 disc**, for a course only GT4 has: `sarthe`, `tsukuba_wet`, the rally stages and
   every reverse (`r_`) course.

So most mods need only the Tourist Trophy disc, those from the Assetto Corsa converter included. When one needs GT4's,
its page under **Settings > Mods** says so, and it stays out of the course lists until the disc is there.

To add the disc, open **Settings > Disc & saves > Gran Turismo 4 disc** and choose the ISO or CHD. It's read where
it is: nothing is copied. Gran Turismo 4 Prologue doesn't work.

With the disc added, GT4's tracks that Tourist Trophy lacks are also in the course lists themselves, without any mod:
Circuit de la Sarthe, both Paris circuits, the reverse layouts and the rest. The dirt and snow tracks and the photo
locations are left out. Tracks that both games have stay Tourist Trophy's. The Gymkhana areas and the Las Vegas drag
strip have no lap to race, so they are ridden alone from a standing start.

### CPU riders

GT4's driver files are made for cars: the field starts 400 m before the line, bunched up, and corners at a car's
speed. A file without Tourist Trophy's own settings gets a start 100 m out with more room between the bikes, and
at most 80% of the corner speed (50% on dirt and snow). The file in the mod isn't changed. One with Tourist Trophy's
settings, such as byte `0x1e` of a driver set at 1, is used as it is.

Online, GT4's data is never sent. Each player's own disc gives it, and the lobby checks that everyone has the same
road. Players with different releases of GT4 may be told that their roads differ.

### Weather

`[weather]` works as in GT4 R-Spec: `rain`, `lightning` and `darkness`, with the sounds of rain and thunder.
**Settings > Display > Weather effects** reduces it or turns it off. The rain is only seen and heard. Grip comes from
the road itself. One thing isn't drawn yet: the mirror-like wet road of GT4's `tsukuba_wet`.

## Large grids

The R-Spec menu's races and the online lobby can put 32 riders on any course. A course has as many painted
places as its file gives. The rows behind the last one follow at the same spacing.

## Online

The host's course is offered to everyone in the lobby when it is small enough to send. See
[racing on a mod course](ONLINE.md#racing-on-a-mod-course).
