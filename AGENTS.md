# Local builds and tests

For parallel work on macOS or Linux, share the machine with other checkouts.
Run `./tools/configure.sh` to prepare the pinned engines and the checkout's
own build directory. Use the [worker pool](docs/TESTING.md#sharing-a-machine)
for each build. For example, build the desktop smoke test targets with

```sh
python3 engine/gt3r/tools/with_jobs.py cmake --build build --target ttr tt_ride_test -j @jobs
```

Choose the targets and suites for the change from [Testing](docs/TESTING.md).
Keep disc images, local settings and captures out of Git. Leave the engine
trees at their recorded revisions.
