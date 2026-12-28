# Adding courses

A mod can add new courses. The files are those of Gran Turismo 4 R-Spec's course mods, so a course made for
one game can be used in the other as it is:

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

## Large grids

The R-Spec menu's races and the online lobby can put 32 riders on any course. A course has as many painted
places as its file gives. The rows behind the last one follow at the same spacing.

## Online

The host's course is offered to everyone in the lobby when it is small enough to send. See
[racing on a mod course](ONLINE.md#racing-on-a-mod-course).
