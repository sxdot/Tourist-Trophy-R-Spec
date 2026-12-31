# Testing Tourist Trophy R-Spec

Run the commands below from the project root in a macOS or Linux shell.
Install the [build dependencies](BUILDING.md) and Python 3 first. The examples
use a single-configuration build with executables in `build/`.

| What you want to check | What you need |
| --- | --- |
| [Synthetic tests and invalid inputs](#tests-without-a-disc) | The test tools. No disc or display required. |
| [First launch, riding and career](#desktop-smoke-tests) | A US 1.00 ISO and a display. |
| [Regional menus and saves](#disc-and-regional-tests) | A European or Japanese ISO. UI tests need a display. |
| [Multiplayer](ONLINE.md#testing) | A local ISO. The native test runs on loopback. UI tests start separate game processes. |
| [Original program comparisons](#optional-research-inputs) | The specific disc, captures or recordings named in each test. |

## Continuous integration

The [build workflow](../.github/workflows/build.yml) checks pull requests and
every push to `master`. Updating or closing a pull request cancels its previous
run. Pull requests that change only Markdown files or files under `docs/`
skip the platform builds.

Linux, Windows and macOS build the app and test tools and run both
[suites without a disc](#tests-without-a-disc). Android uploads a debug APK
for arm64-v8a and adds x86_64 outside pull requests. The unsigned iOS check
uses Ninja and also builds with Xcode outside pull requests. Pull requests
skip macOS and iOS, which run on `master` (GitHub's hosted Mac runners are
few).

Use **Actions → build → Run workflow** to check all platforms or pick one.
The macOS option includes iOS. For packages and signed builds, see
[Releasing](RELEASING.md).
## Sharing a machine

After configuring a checkout, use the engine's Python 3 helper on macOS or
Linux to coordinate concurrent builds and tests across worktrees. Set
`TTR_DISC` as below before running the smoke tests.

```sh
python3 engine/gt3r/tools/with_jobs.py cmake --build build --target ttr tt_ride_test -j @jobs
TTR_GAME_UI=1 python3 engine/gt3r/tools/with_jobs.py python3 tests/test_game.py smoke -v
```

The helper replaces `@jobs` with the available worker count and waits when
all slots are in use. A serial command without the placeholder takes one
slot. Only wrapped commands participate. Use the same `REVISITED_JOBS` in
all shells to override the CPU and RAM estimate, or put `--max-jobs 4`
before a command to limit just that run. Each checkout keeps its own build
directory. See the [worker pool details](../engine/gt3r/docs/dev/TESTING.md#sharing-a-machine).

## Desktop smoke tests

Replace the path with your own US disc image. This is the shortest build for
the ten desktop checks. They use temporary profiles and generate riding inputs
locally. Keep the display available until the suite exits.

```sh
./tools/configure.sh
cmake --build build --target ttr tt_ride_test -j 8
export TTR_DISC="/path/to/Tourist Trophy (US 1.00).iso"
TTR_GAME_UI=1 python3 tests/test_game.py smoke -v
```

The suite covers first launch, touch controls, settings, a duel, split screen,
saves, the editor, a license replay, a challenge and a championship.
For manual checks, see the [release checklist](GAME.md#release-checks).

The first check that needs a default US rider creates one through the UI and
verifies the save. Other checks with an untouched default profile start from
copies of those files in their own temporary directories. The three replay
tests that need a saved lesson also share the result of one verified ride.
Each uses its own copy of the save and replay. The copies live only for
that test class. First launch, starter selection, regional discs
and tests with custom profiles still run their own setup. Running one test
on its own also exercises rider creation when it needs a default rider.

## Mods and script permissions

With the US disc and display set up as above, run the local editor checks
without opening the network catalog.

```sh
TTR_GAME_UI=1 python3 engine/gt3r/tools/with_jobs.py python3 -B tests/test_game.py -v \
    GameTest.test_launcher_catalog GameTest.test_mod_settings_and_script_approval \
    GameTest.test_launcher_mod_settings_and_script_approval \
    GameTest.test_mod_settings_and_achievements GameTest.test_launcher_mod_settings_and_achievements
```

The first test disables a course and checks the bike and track counts.
The script approval tests edit a temporary copy of Shift Gauge, launch a race before
and after approval, and change the script to check that it needs approval
again. One uses `TTR_DATA_DIR`. The other clears it and sets
`RECOMPLAUNCHER=1` and `RECOMPLAUNCHER_DATA` to simulate launcher startup.
The achievement tests save a mod setting, return to the same menu row,
open Casual Mode and compare it with a direct launch on both paths.

## Build the test tools

Run this once before the suites below. It builds the native test drivers,
disc survey and comparison tools. Reduce the number after `-j` on a smaller machine.

```sh
./tools/configure.sh
cmake --build build --target tt_test_tools -j 7
```

## Tests without a disc

Use a clean environment so previously exported disc paths and UI settings
cannot enable optional tests. Skips are expected. Check the summary for
failures and errors.

```sh
env -i HOME="$HOME" PATH="$PATH" python3 -B -m unittest discover -s tests -v
```

The release workflow has a separate offline suite that requires Python 3.11
or later. It runs without a native build.

```sh
python3 -B tools/release/test_tag_release.py
```

## Disc and regional tests

Set only the paths for discs you have. Leave the others unset. A variable
set to a nonexistent path can turn a skip into a failure.

```sh
export TTR_DISC="/path/to/Tourist Trophy (US 1.00).iso"
export TTR_DISC_EU="/path/to/Tourist Trophy (Europe 1.00).iso"
export TTR_DISC_JP="/path/to/Tourist Trophy (Japan 1.02).iso"
```

Run individual checks for the disc catalog, unpacker, rider fit, bike physics,
setup and career progression. The career suite also checks the game menus,
movies, device input and audio.

```sh
python3 tests/test_survey.py -v
python3 tests/test_unpack.py -v
python3 tests/test_fit.py -v
# Check disc recognition and a School run without an account or network.
./build/tt_ride_test "$TTR_DISC" achievements
python3 tests/test_physics.py -v
python3 tests/test_setup.py -v
python3 tests/test_career.py -v
```

For European or Japanese UI checks, set at least one of `TTR_DISC_EU` and
`TTR_DISC_JP`. To check switching between releases, set multiple disc paths.
The last command runs all enabled desktop gameplay tests.

```sh
cmake --build build --target ttr -j 8
TTR_GAME_UI=1 python3 tests/test_game.py RegionalGameTest -v
TTR_GAME_UI=1 python3 tests/test_game.py -v
```

## Optional research inputs

The [research guide](RESEARCH.md) separates measurements from the disc
from comparisons with recorded game state. Keep your own captures outside
the checkout. No original game files or emulator states are supplied.

| Variable | Input |
| --- | --- |
| `TTR_REFERENCE` | [GT4 Online Public Test ISO](RESEARCH.md#run-the-survey) for comparison with TT. |
| `TTR_RUNS` | [Fuji video clips](REFERENCE.md). The video tests use FFmpeg and ffprobe. |
| `TTR_STATES` | [Fuji snapshots](specs/physics.md#observations) for individual race steps. |
| `TTR_LAPS`, `TTR_LIVE` | [Lap recordings and in-game snapshots](RESEARCH.md#check-the-moving-rider) for continuous comparisons. |

Set `TTR_DISC` to the US ISO for disc-based comparisons. Unset unavailable
inputs. Archived fixtures compressed with Zstandard require a Python
`zipfile` implementation with Zstandard support.

```sh
python3 tests/test_ground.py -v
python3 tests/test_diff.py -v
python3 tests/test_trace.py -v
python3 tests/test_session.py -v
python3 tests/test_ride_trace.py -v
python3 tests/test_race_compare.py -v
```

When reporting a result, include the revisions from `build/ttr --version`,
the disc region and version, the exact test name, and which inputs were
available. Leave disc files, memory images and original program code out
of the report.
