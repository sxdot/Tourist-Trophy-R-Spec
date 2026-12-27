"""Classify Apple runner shortages separately from build and test failures on v* tags."""

import json
import subprocess

MAC_PACKAGE = "desktop (macos-arm64)"
DESKTOP = {"desktop (" + target + ")" for target in
           ("linux-x86_64", "linux-arm64-vr", "windows-x64", "windows-x64-vr")}
REQUIRED = DESKTOP | {"android (android)", "android (quest)", "ios"}
NO_RUNNER = "The job was not acquired by Runner of type hosted even after multiple attempts"
CAPACITY = "Due to capacity constraints, jobs targeting macOS arm64 runners may experience longer queue times."


def api(repo, path):
    return json.loads(subprocess.check_output(["gh", "api", f"repos/{repo}/{path}"]))


def capacity_only(repo, job):
    # A notice can also appear on a job that eventually gets a runner and fails.
    if not (job["name"] == MAC_PACKAGE and job["labels"] == ["macos-15"]
            and job["conclusion"] in ("cancelled", "failure") and job["runner_id"] == 0
            and not job["runner_name"] and job["steps"] == []):
        return False
    annotations = api(repo, f"check-runs/{job['id']}/annotations")
    failures = {a["message"] for a in annotations if a["annotation_level"] == "failure"}
    return failures == {NO_RUNNER} and any(a["message"] == CAPACITY for a in annotations)


def package_jobs(repo, jobs):
    """Require all package jobs."""
    expected = REQUIRED | {MAC_PACKAGE}
    builds = {j["name"]: j for j in jobs if j["name"] in expected}
    if builds.keys() != expected:
        raise SystemExit("Incomplete release job list.")
    for name, job in builds.items():
        if job["conclusion"] != "success":
            if not capacity_only(repo, job):
                raise SystemExit(f"Release blocked by {name}.")
            print(f"::warning::{name} deferred because GitHub could not assign a Mac runner.")
    return builds[MAC_PACKAGE]["conclusion"] == "success"
