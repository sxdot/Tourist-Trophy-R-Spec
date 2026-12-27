"""Create a draft once, then append late Apple packages on a rerun of the same tag."""

import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import sys

from release_gate import LATE as LATE_JOBS, api, package_jobs

LATE = set(LATE_JOBS.values())
REQUIRED = {"tt-rspec-windows-x64.zip", "tt-rspec-windows-x64-vr.zip", "tt-rspec-linux-x86_64.tar.gz",
            "tt-rspec-linux-x86_64.AppImage", "tt-rspec-linux-arm64-vr.tar.gz", "tt-rspec-linux-arm64-vr.AppImage",
            "tt-rspec-source.tar.gz", "tt-rspec-android.apk", "tt-rspec-quest.apk"}
SUMS = "SHA256SUMS"


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def prepare(directory, tag, late):
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
        raise SystemExit("Expected a vX.Y.Z tag.")
    prefix = f"tt-rspec-{tag[1:]}-"
    for path in list(directory.iterdir()):
        if not path.name.startswith(prefix) or not path.is_file() or path.stat().st_size == 0:
            raise SystemExit(f"Unexpected or empty artifact: {path}")
        path.rename(directory / ("tt-rspec-" + path.name.removeprefix(prefix)))
    files = {path.name for path in directory.iterdir()}
    required = REQUIRED | late
    if files != required:
        raise SystemExit(f"Unexpected package set for {tag}: {sorted(files)}")
    sums = "".join(f"{digest(directory / name)}  {name}\n" for name in sorted(files))
    (directory / SUMS).write_text(sums)
    print(sums, end="")


def existing_assets(repo, tag):
    # The list endpoint includes unpublished drafts for the release job's write token.
    pages = json.loads(subprocess.check_output([
        "gh", "api", "--paginate", "--slurp", f"repos/{repo}/releases?per_page=100"
    ]))
    matches = [r for page in pages for r in page if r["tag_name"] == tag]
    if not matches:
        return None
    if len(matches) != 1 or matches[0]["immutable"]:
        raise SystemExit(f"Expected one mutable release for {tag}.")
    return {a["name"]: a["digest"] for a in matches[0]["assets"]}


def finish(directory, repo, tag, sha):
    if api(repo, f"commits/refs/tags/{tag}")["sha"] != sha:
        raise SystemExit(f"Tag {tag} moved since this run started.")
    existing = existing_assets(repo, tag)
    if existing is None:
        notes = Path("RELEASE.md")
        if notes.read_text().splitlines()[0] != f"# Tourist Trophy R-Spec {tag[1:]}":
            raise SystemExit("Update RELEASE.md for this version.")
        subprocess.run(["gh", "release", "create", tag, *sorted(directory.iterdir()), "--repo", repo,
                        "--verify-tag", "--draft", "--title", f"Tourist Trophy R-Spec {tag}", "--notes-file", notes],
                       check=True)
        return

    # Never replace a shipped binary or change notes, publication state, or the tag. Check
    # the other assets against the exact bytes from this run before updating SHA256SUMS.
    local = {p.name: "sha256:" + digest(p) for p in directory.iterdir()}
    if (existing.keys() - {SUMS} - LATE != local.keys() - {SUMS} - LATE
            or any(local[name] != value for name, value in existing.items() if name != SUMS and name in local)):
        raise SystemExit("Release assets differ from this run. Refusing to modify the release.")
    if (existing.keys() & LATE) - local.keys():
        raise SystemExit("The release has a package this run lacks. Refusing to modify the release.")
    for name in sorted((local.keys() & LATE) - existing.keys()):
        subprocess.run(["gh", "release", "upload", tag, directory / name, "--repo", repo], check=True)
    # Retrying after an interrupted upload also repairs a stale or missing manifest.
    if existing.get(SUMS) != local[SUMS]:
        subprocess.run(["gh", "release", "upload", tag, directory / SUMS, "--repo", repo, "--clobber"],
                       check=True)


if __name__ == "__main__":
    repo = os.environ["GITHUB_REPOSITORY"]
    tag = os.environ["GITHUB_REF_NAME"]
    if sys.argv[1] == "prepare":
        jobs = api(repo, f"actions/runs/{os.environ['GITHUB_RUN_ID']}/jobs?per_page=100")["jobs"]
        prepare(Path("assets"), tag, package_jobs(jobs))
    elif sys.argv[1] == "finish":
        finish(Path("assets"), repo, tag, os.environ["GITHUB_SHA"])
    else:
        raise SystemExit("Expected prepare or finish")
