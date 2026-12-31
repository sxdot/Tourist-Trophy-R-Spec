"""Synthetic and optional owner-disc tests for the headless bike and rider fit."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


BUILD = Path(__file__).resolve().parents[1] / "build"
SUFFIX = ".exe" if sys.platform == "win32" else ""
DISC = os.environ.get("TTR_DISC")
EU = os.environ.get("TTR_DISC_EU")
JP = os.environ.get("TTR_DISC_JP")
REFERENCE = os.environ.get("TTR_REFERENCE")


def fit(*args):
    return subprocess.run([BUILD / ("ttfit" + SUFFIX), *args], capture_output=True,
                          text=True, timeout=120)


class FitTest(unittest.TestCase):
    def test_synthetic_rig(self):
        subprocess.run([BUILD / ("tt_rig_test" + SUFFIX)], check=True, timeout=10)

    def test_fall_components(self):
        for name in ("fall", "recovery", "rider_launch", "rider_contacts", "rider_joints",
                     "rider_constraints", "rider_writeback", "rider_walls",
                     "rider_velocity", "rider_clip", "rider_grips", "rider_shift",
                     "rider_stride", "rider_feet", "rider_lean", "rider_gaze",
                     "rider_knee", "rider_gesture", "rider_opening", "rider_clearance"):
            with self.subTest(component=name):
                subprocess.run([BUILD / ("tt_" + name + "_test" + SUFFIX)], check=True, timeout=20)

    @unittest.skipUnless(DISC, "Set TTR_DISC to the TT US 1.00 ISO")
    def test_riding_and_recovery(self):
        for scenario in ("parked", "recovery", "trial", "achievements"):
            with self.subTest(scenario=scenario):
                subprocess.run([BUILD / ("tt_ride_test" + SUFFIX), DISC, scenario], check=True, timeout=120)

    def test_bad_input(self):
        self.assertEqual(fit().returncode, 2)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "test.iso"
            self.assertEqual(fit(path).returncode, 1)
            path.write_bytes(bytes(65536))
            self.assertEqual(fit(path).returncode, 1)

    @unittest.skipUnless(REFERENCE, "Set TTR_REFERENCE to a GT4 image")
    def test_other_game(self):
        result = fit(REFERENCE)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Expected Tourist Trophy", result.stderr)

    def report(self, *args, disc=DISC):
        result = fit(disc, *args)
        self.assertEqual(result.returncode, 0, result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    @unittest.skipUnless(EU or JP, "Set TTR_DISC_EU or TTR_DISC_JP for regional rider presets")
    def test_international_catalogs(self):
        for image, bikes, riders, parts in ((EU, 135, 18, 202), (JP, 125, 17, 182)):
            if not image:
                continue
            with self.subTest(disc=image):
                result = self.report(disc=image)
                for key in ("bikes", "rig.matches_menu", "rig.matches_chassis", "rider.skinned_poses"):
                    self.assertEqual(int(result[key]), bikes, key)
                self.assertEqual(int(result["presets.riders"]), riders)
                for key in ("poses", "forward", "within_1mm", "skinned_poses"):
                    self.assertEqual(int(result["presets." + key]), bikes * riders, key)
                for lod in range(3):
                    self.assertEqual(int(result[f"skin.lod{lod}.parts"]), parts)

    @unittest.skipUnless(DISC, "Set TTR_DISC to the TT US 1.00 ISO")
    def test_one_bike(self):
        result = self.report("ttap0001")
        self.assertEqual(result["bikes"], "1")
        self.assertEqual(result["presets.skinned_poses"], "18")
        self.assertAlmostEqual(float(result["wheelbase.spacing.median_mm"]), 1409.15, delta=0.1)
        self.assertEqual(fit(DISC, "unknown").returncode, 1)

    @unittest.skipUnless(DISC, "Set TTR_DISC to the TT US 1.00 ISO")
    def test_us_catalog(self):
        result = self.report()
        for key in ("bikes", "rig.matches_menu", "rig.matches_chassis", "rider.skinned_poses"):
            self.assertEqual(int(result[key]), 132, key)
        self.assertEqual(result["wheelbase.missing"], "5")
        self.assertEqual(result["wheelbase.absolute_error.max_model"], "ttho0017")
        self.assertAlmostEqual(float(result["wheelbase.absolute_error.max_mm"]), 89.97, delta=0.1)
        self.assertAlmostEqual(float(result["wheelbase.contact_height_delta.max_mm"]), 30.21, delta=0.1)
        self.assertEqual(result["rider.bones"], "19")
        self.assertEqual(result["rider.bound_vertices"], "1559")
        self.assertEqual(result["presets.riders"], "18")
        self.assertEqual(int(result["presets.skinned_poses"]), 18 * 132)
        for lod, (misses, different, bound) in enumerate(((5860, 0, 158559), (2703, 369, 128787),
                                                          (2703, 122, 111698))):
            with self.subTest(lod=lod):
                key = f"skin.lod{lod}."
                self.assertEqual(int(result[key + "parts"]), 202)
                self.assertEqual(int(result[key + "missed_before"]), misses)
                self.assertEqual(int(result[key + "different_weights"]), different)
                self.assertEqual(int(result[key + "bound_and_moved"]), bound)
        # The game draws in the host's floats. A micrometer is far below a pixel.
        self.assertEqual(result["drawn.sets"], "202")
        self.assertEqual(result["drawn.normals_match"], "202")
        self.assertLess(float(result["drawn.position.max_mm"]), 0.002)
        # A solver that just snaps every hand to the target would fail these controls.
        self.assertEqual(result["pitch0.straight.within_1mm"], "8")
        self.assertEqual(result["pitch30.straight.within_1mm"], "109")
        for key, total in (("pitch45.straight", 132), ("pitch45.turned", 264),
                           ("pitch60.straight", 132), ("pitch60.turned", 264),
                           ("presets", 18 * 132)):
            with self.subTest(pose=key):
                for metric in ("poses", "forward", "within_1mm"):
                    self.assertEqual(int(result[f"{key}.{metric}"]), total)
                for part in ("hand", "ankle"):
                    self.assertLess(float(result[f"{key}.{part}.max_mm"]), 1)
        for target, median in (("grip_to_bars", 5.35), ("grip_to_glove", 3.53), ("peg_to_suit", 24.59)):
            self.assertAlmostEqual(float(result[f"mesh.{target}.median_mm"]), median, delta=0.1)


if __name__ == "__main__":
    unittest.main()
