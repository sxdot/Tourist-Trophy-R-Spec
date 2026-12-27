"""Which of a v* tag's package jobs a release waits for."""

import json
import subprocess

# The Apple packages can join a release after it is out.
LATE = {"desktop (macos-arm64)": "tt-rspec-macos-arm64.zip", "ios": "tt-rspec-ios-unsigned.ipa"}
DESKTOP = {"desktop (" + target + ")" for target in
           ("linux-x86_64", "linux-arm64-vr", "windows-x64", "windows-x64-vr")}
REQUIRED = DESKTOP | {"android (android)", "android (quest)"}


def api(repo, path):
    return json.loads(subprocess.check_output(["gh", "api", f"repos/{repo}/{path}"]))


def package_jobs(jobs):
    """Require every package job but Apple's. Returns the late packages that are ready."""
    builds = {j["name"]: j["conclusion"] for j in jobs if j["name"] in REQUIRED | LATE.keys()}
    if not REQUIRED <= builds.keys():
        raise SystemExit("Incomplete release job list.")
    for name in sorted(REQUIRED):
        if builds[name] != "success":
            raise SystemExit(f"Release blocked by {name}.")
    ready = {file for name, file in LATE.items() if builds.get(name) == "success"}
    for file in sorted(set(LATE.values()) - ready):
        print(f"::warning::{file} is not built yet. Re-run its job on this tag to add it.")
    return ready
