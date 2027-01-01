# Building Tourist Trophy R-Spec

Use a Git clone or the `tt-rspec-source.tar.gz` asset from [Releases](https://github.com/sxdot/Tourist-Trophy-R-Spec/releases).
The release asset includes both engine trees. In a clone, the setup script
initializes `engine/gt4r` and `engine/gt3r` at the recorded revisions. Run it again
after pulling an update. The first build downloads third-party dependencies.

Install Git, CMake 3.21 or newer and a C++20 compiler. Use the TT project root
for all commands. TT stages its engine changes in `build/tt-ui` and leaves
the tracked engine files alone.

Linux builds also need the libcurl development package (`libcurl4-openssl-dev`
on Ubuntu) for the mod browser and RetroAchievements.

## Updating the shared engines

TT now uses the main GT4 Revisited engine line. Keep the direct GT3 pin
in sync with the one in GT4. Compare the recorded commits from the TT root
after running `./tools/configure.sh`.

```sh
git submodule status engine/gt4r engine/gt3r
git -C engine/gt4r rev-parse HEAD:engine/gt3r
git rev-parse HEAD:engine/gt3r
```

The last two commands should print the same commit. A local engine commit
must be present in the corresponding submodule clone before configuration.
For a source bundle, check `REVISIONS.txt` instead.

[Game.cmake](../tools/Game.cmake) stages the patches and extracts shared
menu and rendering helpers. If a patch fails, compare the old and new
engine files and update the affected hunks. Keep the application checks
enabled. In particular, TT uses motorcycle garage records, rider saves,
bounded `.ttrp` replay reads and cyclic course placement during recovery.
GT4 supplies the playlist lookup, course reset and sound bank editor.

Check a fresh and an incremental build with `build/ttr --version`. Run the
[desktop tests](TESTING.md), including `GameTest.test_launcher_catalog`,
`GameTest.test_replay_playlist` and the [loopback tests](ONLINE.md#testing).
Check packaging from a clean checkout after committing both pins.

## Cached desktop builds

For a fresh desktop worktree with Ninja and ccache on your PATH, opt into
compiler caching when configuring. The normal platform flags still apply.
If you reached the checkout through a symbolic link such as `/tmp` on macOS,
run `cd -P .` first. This keeps CMake and ccache on the same physical path.

```sh
./tools/configure.sh -G Ninja -DTTR_CCACHE=ON
cmake --build build --target ttr tt_ride_test -j 8
```

Use a recent ccache (tested with 4.14.4). The first build populates the
cache. A new worktree using the same compiler, options and cache directory
can reuse unchanged objects from TT and both engines. Every checkout keeps
its own build directory and generated overlays. Fetching sources, applying
overlays and linking still run locally.

With caching on, the engine builds the fetched SDL and glslang without
precompiled headers, because those block reuse of their objects. This makes
the first build slower. Builds without the option keep them.

Repeat just the build command after a source edit. If an existing build
uses another generator, keep that generator. To disable the option on a
configured tree, run `./tools/configure.sh -DTTR_CCACHE=OFF`.

## macOS

On Apple Silicon, install the [GT4R build dependencies](https://github.com/matt-pulsipher/GT4-revisited/blob/master/docs/BUILDING.md).
From the TT project root, run

```sh
./tools/configure.sh
cmake --build build --target ttr -j 8
build/ttr "/path/to/Tourist Trophy.iso"
```

For a local macOS app that can open invitations, run
`cmake --build build --target ttr_app -j 8`. Launch `build/Tourist Trophy R-Spec.app`
once from Finder. It uses the same libraries as the command-line build.

Run `build/ttr` to choose an ISO or CHD, or pass its path on the command line.
Run `build/ttr --version` to see the TT, GT4 and GT3 revisions used by the build.
See [starting a session](GAME.md#starting-a-session) for shortcuts.

The opening films can play in 5.1. Configure with `pkg-config` and
FFmpeg's `libavcodec` and `libavutil` development libraries installed,
then enable Dolby Digital in the game's sound options. Without these
libraries the [movie player](specs/options.md#movie-sound) uses the
disc's stereo soundtrack. Pass `-DTT_MOVIE_AC3=OFF` to `configure.sh` to
build explicitly for stereo movies.

## Linux

Install the [Linux dependencies](https://github.com/matt-pulsipher/GT4-revisited/blob/master/docs/BUILDING.md#linux)
for the shared engine. Use the TT setup script to configure the game.

```sh
./tools/configure.sh -DGT3R_FETCH_SDL=ON -DTT_MOVIE_AC3=OFF
cmake --build build --target ttr -j 8
build/ttr --version
```

## Windows

For a Windows build check, use a short checkout or source directory and
run `./tools/build-windows.ps1` in PowerShell with Visual Studio 2022,
Desktop development with C++, CMake and Git installed. Add `-VR` for OpenXR.
The desktop workflow also packages ANGLE for PCs without Vulkan.

## Android and Quest

See the [Android build guide](../android/README.md) for the SDK versions, playtest APKs
and headset build. The Quest build includes the OpenXR loader and uses a separate SDL checkout.

## iOS

Players can copy a disc image into the app's own folder (**On My iPhone / iPad > Tourist Trophy
R-Spec** in the Files app). The first screen lists it. Some sideloading tools sign the app under
another identifier, and the system's file picker then gives it no files. Such a copy shows the
game's own file browser in that folder instead. Set `TTR_APP_FOLDER=1` to see both pages on a desktop.

The mobile workflow compiles an unsigned app. For an iPhone or iPad build,
use Xcode on a Mac. Start with a separate checkout if you already use `build/`
for a desktop build. Set the development team and unique bundle ID to your own values.

```sh
./tools/configure.sh -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DGT3R_FETCH_SDL=ON -DTT_MOVIE_AC3=OFF \
  -DTTR_IOS_TEAM="YOUR_TEAM_ID" -DTTR_IOS_BUNDLE_ID="com.example.ttr"
```

Open the generated Xcode project under `build/`, select the `ttr` scheme and your device,
then build and run.

## Desktop packages

The packager needs a clean Git checkout with both submodules at their pinned revisions.
On Apple Silicon with Python 3 installed, run

```sh
./tools/configure.sh -DGT3R_FETCH_SDL=ON -DGT3R_SDL_SHARED=OFF -DTT_MOVIE_AC3=OFF \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build --config Release --target ttr_app --parallel 4
python3 tools/package.py --source
```

The packager compares the running program's three revisions to the checkout
and verifies the app signature and linked libraries. It writes the app ZIP,
source archive and SHA-256 files to `dist/`. The source archive includes
both engine trees. A first build still downloads third-party dependencies.
The manual desktop workflow also builds Windows x64 and Linux x86-64,
and OpenXR variants for Windows x64 and Linux ARM64.
It uploads artifacts for review and leaves publishing to the maintainer.

[Run the tests](TESTING.md) · [Prepare a tagged release](RELEASING.md)
