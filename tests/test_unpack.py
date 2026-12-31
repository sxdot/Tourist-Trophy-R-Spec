"""Tests for the TT.VOL unpacker. Disc checks read the owner's image in place."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "build" / ("ttunpack.exe" if sys.platform == "win32" else "ttunpack")
TT = os.environ.get("TTR_DISC")
EU = os.environ.get("TTR_DISC_EU")
JP = os.environ.get("TTR_DISC_JP")
REFERENCE = os.environ.get("TTR_REFERENCE")


def run(*args, timeout=180):
    return subprocess.run([TOOL, *args], capture_output=True, text=True, timeout=timeout)


def parse_kv(text):
    return dict(line.split("=", 1) for line in text.splitlines() if "=" in line)


class UnpackTest(unittest.TestCase):
    @unittest.skipUnless(EU or JP, "Set TTR_DISC_EU or TTR_DISC_JP for international volumes")
    def test_regional_files(self):
        for image, zone, languages, files, packed in (
            (EU, "EU", {"GB", "FR", "DE", "IT", "ES"}, 7862, 6965),
            (JP, "JP", {"JP"}, 6832, 6255),
        ):
            if not image:
                continue
            with self.subTest(zone=zone):
                info = run("--info", image)
                self.assertEqual(info.returncode, 0, info.stderr)
                fields = parse_kv(info.stdout)
                self.assertEqual(int(fields["volume.total_files"]), files)
                self.assertEqual(int(fields["selected.packed"]), packed)
                listing = run("--list", image, "-q")
                self.assertEqual(listing.returncode, 0, listing.stderr)
                paths = set(listing.stdout.splitlines())
                self.assertIn(f"specdb/TT_{zone}2630/RACE.dbt", paths)
                self.assertIn(f"projects-tt/ttmode/TT_{zone}_carlist.adc", paths)
                # A course text alone doesn't imply a selectable boot language.
                self.assertEqual({p.split("/")[2] for p in paths if p.startswith("projects-tt/boot/")
                                  and p.endswith("/rtext.rt2")}, languages)

    def test_cli_validation(self):
        self.assertEqual(run("--help").returncode, 0)
        self.assertEqual(run().returncode, 2)
        self.assertEqual(run("--unknown").returncode, 2)
        self.assertEqual(run("disc.iso").returncode, 2)
        self.assertEqual(run("disc.iso", "out", "--jobs", "0").returncode, 2)
        self.assertEqual(run("disc.iso", "--list", "--info").returncode, 2)
        self.assertEqual(run("disc.iso", "--program", "--list").returncode, 2)
        self.assertEqual(run("disc.iso", "--program").returncode, 2)

    def test_missing_and_invalid_input(self):
        with tempfile.TemporaryDirectory() as folder:
            bad = Path(folder) / "bad.iso"
            self.assertEqual(run("--info", bad).returncode, 1)
            bad.write_bytes(bytes(65536))
            self.assertEqual(run("--info", bad).returncode, 1)

    @unittest.skipUnless(REFERENCE, "Set TTR_REFERENCE to a GT4 comparison image")
    def test_rejects_gt4_disc(self):
        result = run("--info", REFERENCE)
        self.assertEqual(result.returncode, 1)
        self.assertIn("TT.VOL", result.stderr)

    @unittest.skipUnless(TT, "Set TTR_DISC to the TT US 1.00 ISO")
    def test_info_and_list(self):
        info = run("--info", TT)
        self.assertEqual(info.returncode, 0, info.stderr)
        kv = parse_kv(info.stdout)
        self.assertEqual(kv["source"], "iso")
        self.assertEqual(int(kv["volume.bytes"]), 2764576768)
        self.assertEqual(int(kv["volume.index_offset"]), 17926144)
        self.assertEqual(int(kv["volume.total_files"]), 7088)
        self.assertEqual(int(kv["selected.files"]), 7088)
        self.assertEqual(int(kv["selected.packed"]), 6405)

        listed = run("--list", TT, "--filter", "rtext/", "-q")
        self.assertEqual(listed.returncode, 0, listed.stderr)
        paths = listed.stdout.splitlines()
        self.assertEqual(len(paths), 6)
        self.assertIn("rtext/TTcourseUS.rt2", paths)

        rt2s = run("--list", TT, "--glob", "*.rt2", "-q")
        self.assertEqual(rt2s.returncode, 0, rt2s.stderr)
        self.assertEqual(len(rt2s.stdout.splitlines()), 26)

    @unittest.skipUnless(TT, "Set TTR_DISC to the TT US 1.00 ISO")
    def test_dry_run_and_unpack_subset(self):
        with tempfile.TemporaryDirectory() as folder:
            out_dir = Path(folder) / "extracted"
            dry = run(TT, out_dir, "--filter", "car/open/", "--dry-run")
            self.assertEqual(dry.returncode, 0, dry.stderr)
            self.assertEqual(int(parse_kv(dry.stdout)["selected"]), 264)
            self.assertFalse(out_dir.exists())

            # Unpack a mix of packed files (rtext/, car/open/ttap0001*, specdb CHASSIS) and raw files (cameras/).
            subset = (
                TT, out_dir,
                "--filter", "rtext/",
                "--filter", "cameras/",
                "--filter", "car/open/ttap0001",
                "--filter", "specdb/TT_US2630/CHASSIS.dbt",
            )
            res = run(*subset, "--keep-timestamps", "-j", "4")
            self.assertEqual(res.returncode, 0, res.stderr)
            stats = parse_kv(res.stdout)
            self.assertEqual(int(stats["unpacked"]), 12)
            self.assertEqual(int(stats["skipped"]), 0)

            self.assertEqual((out_dir / "car/open/ttap0001").read_bytes()[:4], b"CAR4")
            self.assertEqual((out_dir / "car/open/ttap0001.pat").read_bytes()[:4], b"Pat0")
            self.assertEqual((out_dir / "specdb/TT_US2630/CHASSIS.dbt").read_bytes()[:4], b"GTDB")
            self.assertEqual((out_dir / "rtext/TTcourseUS.rt2").read_bytes()[:4], b"RT03")
            self.assertEqual((out_dir / "cameras/attach.cam").read_bytes()[:4], b"GTRC")

            # Re-running with --skip-existing should skip all 12 files.
            again = run(*subset, "--skip-existing")
            self.assertEqual(again.returncode, 0, again.stderr)
            stats2 = parse_kv(again.stdout)
            self.assertEqual(int(stats2["unpacked"]), 0)
            self.assertEqual(int(stats2["skipped"]), 12)

    @unittest.skipUnless(TT, "Set TTR_DISC to the TT US 1.00 ISO")
    def test_program_extract(self):
        with tempfile.TemporaryDirectory() as folder:
            out_bin = Path(folder) / "program.bin"
            pathless = run("--program", "--dry-run", TT)
            self.assertEqual(pathless.returncode, 0, pathless.stderr)
            dry = run("--program", "--dry-run", TT, out_bin)
            self.assertEqual(dry.returncode, 0, dry.stderr)
            dkv = parse_kv(dry.stdout)
            self.assertEqual(dkv["load_address"], "0x00100000")
            self.assertEqual(dkv["entry_point"], "0x00100008")
            self.assertEqual(int(dkv["bytes"]), 5355004)
            self.assertFalse(out_bin.exists())

            res = run("--program", TT, out_bin)
            self.assertEqual(res.returncode, 0, res.stderr)
            kv = parse_kv(res.stdout)
            self.assertEqual(int(kv["bytes"]), 5355004)
            self.assertTrue(out_bin.is_file())
            self.assertEqual(out_bin.stat().st_size, 5355004)


if __name__ == "__main__":
    unittest.main()
