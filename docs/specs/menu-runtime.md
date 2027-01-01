# TT menu runtime and native calls

TT runs the disc's own projects in GT4R's Online Beta Adhoc runtime. A script
that parses can call a native method on the wrong object or at the wrong
time. It can even finish with a placeholder value. The [first survey](../FORMATS.md#menus-scripts-fonts-and-textures)
recorded what happened before the TT bindings were installed.

The [project host](../../src/game/project.cpp) creates each VM with
the mounted disc's product code, region, language and save directory,
maps its project and font paths, boots it, then installs
[TT's rider and equipment methods](../../src/tt/menu_api.cpp) before the
first project runs. The independent photo save VM runs the boot project
and initializes its own closet. It keeps those changes separate from the
rider slot in the parent VM. See [settings ownership](options.md) for the
controls and display pages that hand off to GT4R.

On touch screens, [disc projects](../../src/game/project.h) ask for the
menu pad alongside direct taps, unless **Settings > Touch > Controls in menus** is Hidden
(`[touch] menus = off`). The race keeps its controls either way. The title shortcut moves below any
controls that occupy its corner. The [race screen](../../src/game/race.cpp)
switches back to that pad when the result movie takes input, even while
other riders are finishing.

The [release table](../../src/tt/release.h) distinguishes the game zone
from the folder and text codes. For example, Europe loads
`boot/EU_carlist.adc` and `ttmode/TT_EU_carlist.adc`, uses `uk` for sound
and license IDs, and starts with `GB` text. When the boot project changes
the language, the host reloads the catalog and event descriptions in place
so the card and menu keep referring to the same objects. Japanese host
labels use the [transparent palette](../../src/tt/menu_letters.h) for each
face of `font/jp_menu.kf`.

## Shared code exercised differently by TT

Addresses are virtual addresses in the US programs. The [program map](program-map.md)
records how entries were paired. The [menu overlay](../../tools/menu.patch)
extends the shared engine in the TT build.

| Behavior | Online | TT | What the script uses |
|---|---|---|---|
| Sibling traversal | `3CAB70 / 3CAC10` | `203490 / 203530` | The Options project walks from the first child to the end of a region using `next_widget`. Include faces and return nil at the end. `next_window` skips faces. |
| SelectBox cell size | `443A90 / 443B28 / 443B88 / 443C20` | `27C3A0 / 27C438 / 27C498 / 27C530` | Read and write the floating row width and height, independent of the box size. |
| Cursor aim | `3A6770 → 3A7A20` | `1E0D50 → 1E24A8` | `target_widget` points at the event number or logo. Keep controller focus on the parent row. A nil target holds the last aim. A focus change restores the default before the new enter callback. |
| Render clock | `3A70D0` | `1E16B0` | The US script clock is 60 Hz, independent of the host display. |
| Moving list | `42A8E8 → 42AFA0` | `263630 → 263CE8` | `resetGeometry` samples the resized list's position and restarts from the existing destination. |
| Rotation | `4362A8 / 436D70 / 437A40` | `26EC28 / 26F6F0 / 2703C0` | The cursor uses timed oscillations. Award cards turn around X, scaling the widget and all its children vertically. Y scales horizontally and Z rotates. The layout rectangle stays fixed. |
| License path | `3C4D68 / 4064D0` | `1FD9B0 / 23F490` | `getGpbBinary` retrieves the packed file. The write-only `mpnt` attribute imports its points into a separate graph for each layer. Return nil for an absent alternate path. |
| Best Shot | `18A678 / 18A840 / 18A910` | `181830 / 1819F8 / 181AC8` | Bind the [photo grid](../../src/game/best_shot.cpp) before `TopRoot.onInitialize` starts the scan and reads its count. On return from development the script can use the existing icons immediately. |
| Photo save | `18A610` | `1817C8 → 183AA8 → 2CD100` | Release only the encoded JPEG. Keep the upright source, focus and film. A later save can encode the card picture again, and USB uses its own quality setting. |

[Rotation](../../src/tt/menu_rotation.h) stores up to 256 angle and
duration pairs per actor. Reversing within a key mirrors its elapsed
time. TT `270010` adds one EE frame and compares the result with the
duration less one frame. The final transform uses the actor's angle,
even on a frame that advances the key. `270138` and `270220` are the
velocity and ratio paths.

## License map

The 40 lessons use 42 MPNT files in `LicenseDetailRoot.gpb`. `lt20003`
and `lt30003` also have a route ending in `b.mpnt`. Each file contains the
magic at byte 0, a point count at byte 8, then pairs of little-endian
floats from byte 12. All 42 have 256 points. The page paints the gray
outer faces first and the colored inner faces above them.

* [Path state](../../src/tt/menu_graph.h) follows TT `240838`, `2403A0`,
  `2402E0` and `240400` (Online `407878`, `4073E0`, `407320` and `407440`).
  Start at index one. Divide the velocity by 60. Calculate the segment
  lengths in normalized coordinates. The target distance is the sum of
  those lengths divided by the **point count**, multiplied by index
  minus one. Preserve that divisor when the cursor reaches the end.
* [The strip](../../src/tt/menu_graph_strip.h) follows TT `1CA780`
  (Online `370960`). Interpolate the last point, scale the coordinates
  to the face, reuse each span's trailing edge, and apply the extra
  horizontal pixel to the half-width. The image, length and width ratio
  for each cap come from the script. The gear and power graphs still use
  their own line and fill modes.

## Verification

[Executable comparisons](../../tests/test_session.py) use the US program
state already used for the Tsukuba tests. `menu-motion` compares 60 cases
over 9,000 ticks, including reversals, repeats and final widget transforms.
`menu-graphs` compares 10,710 segment lengths and 15,120 cursor, velocity
and endpoint updates. Both comparisons have zero differences.

[Headless tests](../../tests/test_menu.cpp) exercise the script interface,
the actual license page, both route layers, all 80 path lookups, a
fractional first segment, actor transforms, sibling traversal and photo
buffer release. [Career](../../tests/test_career.py) and [desktop](../../tests/test_game.py)
tests collect `GT4R_STUB_LOG` in the temporary profile and fail on a
recorded missing call or property. The VM flushes the log at teardown.

A clean log covers only the routes run. A registered method with incomplete
behavior, a fallback inside an existing method, and pixels rendered at
the wrong time can all pass this check. The executable comparisons cover
the numeric state described above. They do not establish pixel parity
for the whole UI.
