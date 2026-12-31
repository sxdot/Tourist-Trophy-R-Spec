"""Race CSV columns, strict clock alignment and optional Tsukuba comparison."""
import csv
import io
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import race_compare as compare
from ram_fixture import ram_fixture

LAPS = os.environ.get("TTR_LAPS")
TRACE = ROOT / "build" / ("tttrace.exe" if sys.platform == "win32" else "tttrace")


def synthetic(steps):
    stream = io.StringIO()
    out = csv.writer(stream)
    out.writerow(["step", "slot", *compare.FIELDS, "stable_reads", "reads"])
    for i in steps:
        fields = dict.fromkeys(compare.FIELDS, 0)
        fields.update(x_m=i, z_m=i + 1, lap=(i + 1) // 3)
        out.writerow([i, 0, *fields.values(), 3, 5])
    stream.seek(0)
    return compare.read_rows(stream)


class Format(unittest.TestCase):
    def test_race_columns(self):
        rows = synthetic([1, 2])
        with self.assertRaisesRegex(ValueError, "controller columns"):
            compare.inputs(rows)
        for entry in rows[0].values():
            entry.update(zip(compare.PAD, [1, 2, 3, 4]))
        self.assertEqual(compare.inputs(rows), struct.pack("<4I", 1, 2, 3, 4)*2)
        del rows[0][1]
        with self.assertRaises(ValueError):
            compare.inputs(rows)

    def test_compare(self):
        a, b = synthetic(range(1, 10)), synthetic(range(1, 10))
        del a[0][4]
        a[0][3]["x_m"] += 3
        a[0][3]["z_m"] += 4
        r = compare.report(a, b)["slots"][0]
        self.assertEqual(r["missing"], 1)
        self.assertEqual(r["maximum_at"], 3)
        self.assertEqual(r["position_m"]["maximum"], 5)
        self.assertEqual(r["observed_crossings"], [2, 8])
        self.assertEqual(r["simulated_crossings"], [2, 5, 8])
        self.assertEqual(r["observed_lap_steps"], [])
        with self.assertRaises(ValueError):
            synthetic([1, 1])
        with self.assertRaises(ValueError):
            compare.report(b, a)

    def test_pose(self):
        a = {field: int(field.endswith("_qw")) for field in compare.POSE}
        a["bone0_x"] = -7.25
        b = dict(a, bone0_qw=-1, bone0_x=-4.25)
        self.assertEqual(compare.pose_error(a, b), (3, 0))
        with self.assertRaises(ValueError):
            compare.pose_error(a, dict(b, bone0_qw=0))

    def test_round_trip(self):
        self.assertEqual(compare.binary32("19.32515526"), 19.32515525817871)
        with self.assertRaises(ValueError):
            compare.binary32("inf")
        a, b = synthetic([1]), synthetic([1])
        b[0][1]["throttle"] = -0.0
        self.assertEqual(compare.report(a, b)["slots"][0]["mismatch_fields"], {"throttle": 1})

    def test_invalid_inputs(self):
        with self.assertRaises(ValueError):
            compare.read_rows(io.StringIO("step,slot,x_m\n1,0,0\n"))


@unittest.skipUnless(LAPS, "Set TTR_LAPS to the private Tsukuba measurements")
class Tsukuba(unittest.TestCase):
    @unittest.skipUnless(LAPS and (Path(LAPS) / "ctrlsteps.csv").is_file(), "Requires measured pad requests")
    def test_changing_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            start = ram_fixture(LAPS, "ts1", tmp)
            tape = Path(tmp) / "controls.pad"
            with (Path(LAPS) / "ctrlsteps.csv").open(newline="") as f:
                observed = compare.read_rows(f)
            tape.write_bytes(compare.inputs(observed))
            def call(*args):
                r = subprocess.run([TRACE, "--inputs", tape, *args, start, "146"],
                                   capture_output=True, text=True, timeout=120)
                self.assertEqual(r.returncode, 0, r.stderr)
                return r.stdout
            result = compare.report(observed, compare.read_rows(io.StringIO(call("--race-csv"))))
            self.assertEqual(result["slots"][0]["pad_mismatches"], 0)
            for r in result["slots"]:
                self.assertEqual((r["samples"], r["missing"]), (146, 0))
            self.assertIn("native.force=584", call("--paired"))

    def test_race(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = ram_fixture(LAPS, "ts1", tmp)
            with (Path(LAPS) / "laps1.csv").open(newline="") as data:
                observed = compare.read_rows(data)
            timing = subprocess.run([TRACE, "--timing", base], text=True, capture_output=True, timeout=120)
            self.assertEqual(timing.returncode, 0, timing.stderr)
            for key, total in dict(compared=624605, mismatches=0, group=13104, pair=19664, anchored=2992).items():
                self.assertIn(f"timing.{key}={total}\n", timing.stdout)
            for mode in ("--csv", "--paired"):
                result = subprocess.run([TRACE, mode, base, "9800"], text=True, capture_output=True, timeout=600)
                self.assertEqual(result.returncode, 0, (result.stderr + result.stdout)[:1000])
                if mode == "--paired":
                    self.assertIn("native.force=39200\n", result.stdout)
                    self.assertIn("native.body=39200\n", result.stdout)
                    self.assertIn("native.hull=39200\n", result.stdout)
                    self.assertIn("native.driver=39200\n", result.stdout)
                    self.assertIn("native.suggest=9800\n", result.stdout)
                    self.assertIn("native.apply=29400\n", result.stdout)
                    self.assertIn("native.traffic=9800\n", result.stdout)
                    for key, total in dict(clock=9800, gaps=9800, order=9800, group_pace=9800,
                                           station=39182, crossing_callback_original=18, split=18).items():
                        self.assertIn(f"native.{key}={total}\n", result.stdout)
                else:
                    for key, expected in {"decision": 39200, "compared": 25048800, "relay_words": 25048800,
                                          "finish": 3069, "bank": 29400, "shadow": 9800, "braking": 6705,
                                          "advance": 224, "corner": 206, "mismatches": 0}.items():
                        self.assertIn(f"driver.{key}={expected}\n", result.stderr)
                    self.assertIn("collision.bodies=39200\n", result.stderr)
                    self.assertIn("collision.compared=2775276\n", result.stderr)
                    self.assertIn("collision.wall_hits=7752\n", result.stderr)
                    self.assertIn("collision.mismatches=0\n", result.stderr)
                    computed = compare.read_rows(io.StringIO(result.stdout))
                    stats = compare.report(observed, computed)
                    for row in stats["slots"]:
                        self.assertGreaterEqual(row["samples"], 9700)
                        if row["slot"] != 0:
                            self.assertEqual(len(row["observed_crossings"]), 2)
                            expected = ([4142, 8673], [4287, 8806], [4368, 8852])
                            self.assertEqual(row["simulated_crossings"], expected[row["slot"] - 1])
                            difference = row["observed_lap_steps"][0] - row["simulated_lap_steps"][0]
                            self.assertLessEqual(abs(difference), 5)
                            self.assertLess(row["position_m"]["median"], .7)
                            self.assertLess(row["position_m"]["maximum"], 4.5)
                            self.assertLess(row["speed_mps"]["p95"], .4)
                        else:
                            self.assertLess(row["position_m"]["maximum"], .02)
                    self.assertIn("branch.hit_bias=1703\n", result.stderr)
                    for slot in range(4):
                        self.assertIn(f"slot.{slot}.solves=4900\n", result.stderr)
                        self.assertIn(f"slot.{slot}.reduced=4900\n", result.stderr)
                        self.assertIn(f"slot.{slot}.reduced_words=686000\n", result.stderr)
                        self.assertIn(f"slot.{slot}.reduced_mismatches=0\n", result.stderr)


STATES = os.environ.get("TTR_STATES")


@unittest.skipUnless(LAPS and STATES and (Path(LAPS)/"fsteps145.csv").is_file(),
                     "Set TTR_STATES and TTR_LAPS for the paused Fuji fall")
class Fall(unittest.TestCase):
    def test_recovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = ram_fixture(STATES, "fall1", tmp)
            with (Path(LAPS) / "fsteps145.csv").open(newline="") as data:
                observed = compare.read_rows(data)
            result = subprocess.run([TRACE, "--rider-csv", base, "145"], text=True,
                                    capture_output=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stderr)
            calculated = compare.read_rows(io.StringIO(result.stdout))
            stats = compare.report(observed, calculated)["slots"]
            r = stats[0]
            self.assertEqual(r["samples"], 145)
            self.assertEqual((r["falls_observed"], r["timer_disagreements"]), (72, 0))
            self.assertEqual([calculated[0][n]["timer"] for n in range(37, 109)], list(range(72, 0, -1)))
            pose = r["rider"]
            self.assertEqual(pose["mode_disagreements"] + pose["buffer_disagreements"], 0)
            self.assertEqual(pose["detached"]["frames"], 72)
            self.assertLess(r["position_m"]["maximum"], .15)
            self.assertLess(pose["detached"]["worst_bone_m"]["maximum"], .511)
            self.assertLess(pose["detached"]["worst_bone_rad"]["maximum"], 1.03)


if __name__ == "__main__":
    unittest.main()
