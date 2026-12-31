"""Offline tests for tagged releases. Run with python3 tools/release/test_tag_release.py."""

import contextlib
import hashlib
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import release_gate as gate
import tag_release as release


class GateTests(unittest.TestCase):
    def setUp(self):
        self.enterContext(contextlib.redirect_stdout(io.StringIO()))

    def test_only_apple_packages_can_be_late(self):
        jobs = [dict(name=n, conclusion="success") for n in gate.REQUIRED]
        self.assertEqual(gate.package_jobs(jobs), set())
        for name, file in gate.LATE.items():
            for state in (None, "failure", "cancelled", "skipped"):
                self.assertEqual(gate.package_jobs(jobs + [dict(name=name, conclusion=state)]), set())
            self.assertEqual(gate.package_jobs(jobs + [dict(name=name, conclusion="success")]), {file})

    def test_every_other_job_is_required(self):
        jobs = [dict(name=n, conclusion="success") for n in gate.REQUIRED]
        for idx in range(len(jobs)):
            with self.assertRaises(SystemExit):
                gate.package_jobs(jobs[:idx] + jobs[idx + 1:])
            for state in (None, "failure", "cancelled", "skipped"):
                with self.assertRaises(SystemExit):
                    gate.package_jobs(jobs[:idx] + [jobs[idx] | dict(conclusion=state)] + jobs[idx + 1:])


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.enterContext(contextlib.redirect_stdout(io.StringIO()))
        self.api = self.enterContext(patch.object(release, "api", return_value={"sha": "abc"}))
        self.existing = self.enterContext(patch.object(release, "existing_assets", return_value=None))
        self.run = self.enterContext(patch.object(release.subprocess, "run"))

    def packages(self, name, late, omit=None):
        directory = self.root / name
        directory.mkdir()
        files = release.REQUIRED | late
        for file in files - {omit}:
            (directory / file.replace("tt-rspec-", "tt-rspec-0.1.0-")).write_text(file)
        release.prepare(directory, "v0.1.0", late)
        return directory

    def finish(self, directory):
        release.finish(directory, "owner/repo", "v0.1.0", "abc")

    def test_draft_then_append_and_retry(self):
        partial = self.packages("first", set())
        (self.root / "RELEASE.md").write_text("# Tourist Trophy R-Spec 0.1.0\n")
        with contextlib.chdir(self.root):
            self.finish(partial)
        create = self.run.call_args.args[0]
        self.assertEqual(create[:4], ["gh", "release", "create", "v0.1.0"])
        self.assertIn("--draft", create)
        for late in release.LATE:
            self.assertNotIn(late, (partial / release.SUMS).read_text())
        existing = {p.name: "sha256:" + release.digest(p) for p in partial.iterdir()}
        self.existing.return_value = existing
        self.run.reset_mock()
        self.finish(partial)
        self.run.assert_not_called()

        complete = self.packages("retry", release.LATE)
        self.finish(complete)
        uploads = [call.args[0] for call in self.run.call_args_list]
        self.assertEqual([cmd[4].name for cmd in uploads], [*sorted(release.LATE), release.SUMS])
        self.assertNotIn("--clobber", uploads[0])
        self.assertNotIn("--clobber", uploads[1])
        self.assertIn("--clobber", uploads[2])
        for line in (complete / release.SUMS).read_text().splitlines():
            checksum, name = line.split()
            self.assertEqual(checksum, hashlib.sha256(name.encode()).hexdigest())

        # The late uploads finished but the manifest update was interrupted.
        self.run.reset_mock()
        existing.update({n: "sha256:" + release.digest(complete / n) for n in release.LATE})
        self.finish(complete)
        self.run.assert_called_once()
        self.assertEqual(self.run.call_args.args[0][4], complete / release.SUMS)
        self.run.reset_mock()
        existing[release.SUMS] = "sha256:" + release.digest(complete / release.SUMS)
        self.finish(complete)
        self.run.assert_not_called()
        with self.assertRaises(SystemExit):
            self.finish(partial)

    def test_playtest_and_incorrect_versions_refused(self):
        # A complete set except that one package is the wrong build or version.
        for name, replaced in (("tt-rspec-0.1.0-android-playtest.apk", "tt-rspec-android.apk"),
                               ("tt-rspec-0.2.0-quest.apk", "tt-rspec-quest.apk")):
            directory = self.root / name
            directory.mkdir()
            for file in release.REQUIRED - {replaced}:
                (directory / file.replace("tt-rspec-", "tt-rspec-0.1.0-")).write_text(file)
            (directory / name).write_text("wrong")
            with self.assertRaises(SystemExit):
                release.prepare(directory, "v0.1.0", set())

    def test_missing_artifacts_changed_binaries_and_moved_tag(self):
        for file in (*release.LATE, "tt-rspec-windows-x64.zip", "tt-rspec-quest.apk"):
            with self.assertRaises(SystemExit):
                self.packages(file, release.LATE, omit=file)
        directory = self.packages("complete", release.LATE)
        self.existing.return_value = {n: "sha256:wrong" for n in release.REQUIRED}
        with self.assertRaises(SystemExit):
            self.finish(directory)
        self.existing.return_value = None
        self.api.return_value = {"sha": "different"}
        with self.assertRaises(SystemExit):
            self.finish(directory)
        self.run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
