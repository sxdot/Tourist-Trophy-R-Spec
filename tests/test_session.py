"""Independent TT game sessions from a local disc and private EE captures.

ttsession builds the native race again. It feeds identical controls to a
separate execution of TT's conductor, with no native phase substitutions.
"""
import csv
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from ram_fixture import has_ram, ram_fixture

ROOT = Path(__file__).resolve().parents[1]
DISC = os.environ.get("TTR_DISC")
LAPS = os.environ.get("TTR_LAPS")
STATES = os.environ.get("TTR_STATES")
LIVE = os.environ.get("TTR_LIVE")
EXT = ".exe" if sys.platform == "win32" else ""
SESSION = ROOT / "build" / ("ttsession" + EXT)


@unittest.skipUnless(DISC, "Set TTR_DISC to your US Tourist Trophy image")
class Session(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name)

    def state(self, directory, name):
        path = self.path / (name + ".ram")
        return path if path.is_file() else ram_fixture(directory, name, self.path)

    def ride_pad(self, mode, ticks=None, *, timeout=180, stem=None):
        # tt_ride_test writes 16 bytes of controller input per tick.
        pad = self.path / ((stem or mode) + ".pad")
        driver = SESSION.with_name("tt_ride_test" + EXT)
        subprocess.run([driver, DISC, mode, pad], check=True, capture_output=True, timeout=timeout)
        if ticks is not None:
            self.assertEqual(pad.stat().st_size, ticks * 16)
        return pad

    def run_session(self, state, frame_limit, *args, timeout=90):
        result = subprocess.run([SESSION, DISC, state, str(frame_limit), *args],
                                text=True, capture_output=True, timeout=timeout)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        return result

    def check_output(self, state, frame_limit, *args, **expected):
        result = subprocess.run([SESSION, DISC, state, str(frame_limit), *args],
                                text=True, capture_output=True, timeout=900)
        self.assertEqual(result.returncode, 0, (result.stderr + result.stdout)[:2000])
        fields = dict(p.split("=", 1) for p in result.stdout.splitlines()[-1].split())
        for key, value in dict(differences=0, **expected).items():
            self.assertEqual(fields[key], str(value), result.stdout)
        return fields

    def check_run(self, state, frame_limit, *args, **expected):
        fields = self.check_output(state, frame_limit, *args, **expected)
        self.assertEqual(int(fields["states"]), (int(fields["steps"]) + 1) * int(fields["slots"]))

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_owned_event(self):
        # The same Tsukuba grid can only be used after the race
        # class, RACE pool, owned motorcycle and conditions are set.
        state = self.state(LAPS, "ts1")
        for event, metres in (("tt_125_comp_0301", 213), ("tt_ss_600_0501", 184),
                              ("tt_classic_0302", 285)):
            with self.subTest(event=event):
                self.check_run(state, 1400, "--ride-event", event, start="staged-owned-event",
                               event=event, slots=4, steps=1400, aspec=metres, bspec=0)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_owned_finish(self):
        # Drive a complete scored race. The guide supplies only the
        # controller packets. The two conductors start independently.
        pad = self.ride_pad("classic", 14706)
        self.check_run(self.state(LAPS, "ts1"), 14706, "--ride-event", "tt_classic_0302", "--inputs", pad,
                       start="staged-owned-event", steps=14706, states=58828, slots=4, finished=4,
                       player_finished=1, ended=1, result_ms=242386, aspec=6323, bspec=0)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the US career preview at Grand Valley East")
    def test_career_from_preview(self):
        # Start via 10E698 with the actual garage and opponent from the
        # quick page. Neither side borrows a state from the other race.
        state = self.state(LIVE, "eve4")
        self.check_run(state, 6000, "--from-preview", start="career-preview", slots=2,
                       event="tt_street_1_0001", aspec=683, falls=1, resets=1)
        pad = self.ride_pad("street", 19954)
        # Match the live results interval from GameTest.test_street_race_from_garage.
        # Cross dismisses the results. The recorder has already stopped.
        tail = bytearray(564 * 16)
        for tick in (516, 517):
            struct.pack_into("<B7xH", tail, tick * 16, 2, 4096)
        with pad.open("ab") as output:
            output.write(tail)
        self.check_run(state, 20518, "--from-preview", "--inputs", pad, start="career-preview",
                       event="tt_street_1_0001", course="tt_grandvalley_east", steps=20518,
                       states=41038, slots=2, object_states=307785, finished=2, player_finished=1,
                       ended=1, result_ms=329888, finish_step=19954, finish_aspec=8991,
                       recorded=20433, aspec=9281, bspec=0, falls=0, resets=0)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for Tsukuba Supersport")
    def test_tuned_finish(self):
        # A selected second sheet, two compounds and a fourth gear
        # edited after Auto. The EE setup only sees original setters.
        pad = self.ride_pad("supersport", 23139)
        self.check_run(self.state(LAPS, "ts1"), 23139, "--tuned-event", "tt_ss_600_0501", "--inputs", pad,
                       start="staged-tuned-event", steps=23139, states=92560, slots=4, finished=4,
                       player_finished=1, ended=1, result_ms=383052, falls=9, resets=9, aspec=10481, bspec=0)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for Tsukuba qualifying")
    def test_qualifying(self):
        state = self.state(LAPS, "ts1")
        for event in ("tt_125_comp_0301", "tt_ss_600_0501"):
            with self.subTest(event=event):
                self.check_run(state, 1200, "--qualify-event", event, start="staged-qualifying",
                               event=event, mode="FreePractice", slots=4, steps=1200, qualify_ms=-1)
        # After the approach, ride two laps on the clock. Two riders
        # touch and the three opponents change order for the race.
        pad = self.ride_pad("classic_qualify", 10668, stem="qualify")
        self.check_run(state, 10668, "--qualify-event", "tt_classic_0302", "--inputs", pad,
                       start="staged-qualifying", mode="FreePractice", slots=4, steps=10668, states=42676,
                       contact_ticks=7, first_hit=3092, qualify_ms=80294, qualify_grid=4312,
                       ended=0, player_finished=0, aspec=4652, bspec=0)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_event_preview(self):
        # New event row, new machines, fresh entry settings. Reuse the
        # course and rider allocations from Single. Run until the
        # original event queue asks to leave, including the last 180 ticks.
        state = self.state(LAPS, "ts1")
        for event, finish, ms in (("tt_classic_0302", 13489, 222116),
                                  ("tt_125_comp_0301", 20761, 343362),
                                  ("tt_ss_600_0501", 19971, 330295)):
            with self.subTest(event=event):
                self.check_run(state, finish + 190, "--view-event", event, start="staged-event-preview",
                               preview_event=event, stop=1, finish_tick=finish, steps=finish + 180, slots=4,
                               finished=4, player_finished=1, ended=1, result_ms=ms)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_close_grid(self):
        state = self.state(LAPS, "ts1")
        for case, spacing, calls, riders, ticks, first in (
                ("packed-grid", 1, 4, 4, 2, 2),
                ("tight-grid", 2, 26, 2, 12, 6)):
            with self.subTest(metres=spacing):
                self.check_run(state, 640, "--boundary", case, start="staged-spacing",
                               spacing=spacing, pair_calls=calls, involved=riders, peak=2,
                               contact_ticks=ticks, first_hit=first, steps=640, falls=0, resets=0)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the four-bike Tsukuba scene")
    def test_four_way_contact(self):
        state = self.state(LAPS, "ts1")
        # Continue past recovery. The first lap of a returned rider
        # checks 2FBAB4's incident byte and 305C48's record update.
        for case, label, steps, calls, ticks, first, falls, finishers in (
                ("braking-grid", "braking", 530, 14, 6, 12, 0, 0),
                ("pileup", "pileup", 10600, 12, 4, 7, 3, 3)):
            with self.subTest(case=case):
                self.check_run(state, steps, "--boundary", case, start="staged-" + label,
                               pair_calls=calls, involved=4, peak=4, contact_ticks=ticks,
                               first_hit=first, steps=steps, falls=falls, resets=falls, finished=finishers)

    @unittest.skipUnless(LIVE and all(has_ram(LIVE, name) for name in ("arcr8", "charef7")),
                         "Set TTR_LIVE for the Laguna Seca and FTR Challenge previews")
    def test_manual_rolling_start(self):
        self.check_run(self.state(LIVE, "arcr8"), 890, "--from-preview", "--boundary", "manual-start",
                       start="arcade-preview", slots=2, steps=890, handover=256, changes=3)
        self.check_run(self.state(LIVE, "charef7"), 890, "--from-preview", "--boundary", "manual-start",
                       start="challenge-preview", slots=2, steps=584, handover=59, changes=4,
                       result_code=-1, result_ms=9716)

    @unittest.skipUnless(LIVE and has_ram(LIVE, "arcr8"),
                         "Set TTR_LIVE for the Laguna Seca Arcade preview")
    def test_arcade_preview(self):
        state = self.state(LIVE, "arcr8")
        self.check_run(state, 2300, "--from-preview", "--boundary", "arcade-clock",
                       start="arcade-preview", slots=2, course="tt_laguna", limit=2057,
                       takeover=2057, driver=2, timeout=2237, closed=2267, steps=2267,
                       status_steps=2267, penalty_frames=0, handover_frames=257)
        self.check_run(state, 902, "--from-preview", "--boundary", "speed-penalty",
                       penalty_start=257, penalty_last=856, cap=50, steps=902, falls=0,
                       status_steps=902, penalty_frames=611, handover_frames=256)
        pad = self.ride_pad("duel", timeout=120)
        self.check_run(state, 8263, "--from-preview", "--inputs", pad, start="arcade-preview",
                       slots=2, finished=2, player_finished=1, result_ms=134675, steps=8263)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_timed_race(self):
        self.check_run(self.state(LAPS, "ts1"), 6110, "--boundary", "timed-race",
                       start="staged-timed-race", minute_winner=1, finish_ms=69567,
                       slots=4, finished=3, player_finished=0, steps=6110)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_live_single_finish(self):
        state = self.state(LAPS, "ts1")
        for case, accepted in (("single-finish", 15), ("single-records", 1)):
            with self.subTest(case=case):
                self.check_run(state, 1200, "--boundary", case, best_mask=accepted,
                               first=159, second=724, recorded=638, winner=0, slots=4, finished=4,
                               player_finished=1, steps=1200, states=4804)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_event_grid(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "event-grid", timeout=120)
        self.assertIn("choices=132 draws=1696 training=132 entries=5608 differences=0", result.stdout)
        self.assertIn("previews=736 preview-bikes=2752", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_dive_roadside(self):
        cases = [(LAPS, "ts1", [])]
        if LIVE:
            for name, options in [("tsB", []), ("charef7", ["--from-preview"])]:
                if has_ram(LIVE, name):
                    cases.append((LIVE, name, options))
        for directory, name, options in cases:
            with self.subTest(scene=name):
                result = self.run_session(self.state(directory, name), 1, *options, "--boundary", "dive-roadside")
                self.assertIn("body-samples=3456 roadside=576 found=576 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_photo_ride(self):
        state = self.state(LAPS, "ts1")
        self.check_run(state, 800, "--boundary", "photo-ride", start="staged-photo-ride",
                       handover=151, ghost=0, steps=800, slots=1, ended=0)
        result = self.run_session(state, 0, "--boundary", "start-pace")
        self.assertIn("start-pace=2592 ", result.stdout)
        self.assertIn("differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_camera_motion(self):
        cases = [(LAPS, "ts1", 1)]
        if LIVE and has_ram(LIVE, "split9"):
            cases.append((LIVE, "split9", 2))
        for folder, name, views in cases:
            with self.subTest(capture=name):
                result = self.run_session(self.state(folder, name), 0, "--boundary", "camera-motion")
                self.assertIn("camera=960 filters=44160 components=11520 hits=12 "
                              f"views={views} manager={8280 * views} switches={8 if views == 1 else 15} "
                              f"projections={180 * views} differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_camera_start(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "camera-start",
                          cases=4, views=1, clips=1202, riding=300, shots=182,
                          **{"camera-start": 1684})
        if LIVE and has_ram(LIVE, "split9"):
            self.check_output(self.state(LIVE, "split9"), 0, "--boundary", "camera-start",
                              cases=1, views=2, clips=1082, riding=360, shots=0,
                              **{"camera-start": 721})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_fall_camera(self):
        cases = [(LAPS, "ts1", 1)]
        if LIVE and has_ram(LIVE, "split9"):
            cases.append((LIVE, "split9", 2))
        if STATES and has_ram(STATES, "fall1"):
            cases.append((STATES, "fall1", 1))
        for folder, name, screens in cases:
            with self.subTest(capture=name):
                shots = 737 if screens == 1 else 1487
                self.check_output(self.state(folder, name), 0, "--boundary", "fall-camera",
                                  views=screens, shots=shots, cuts=64 if screens == 1 else 130,
                                  resets=6 * screens, together=492 * (screens - 1),
                                  components=20 * shots, **{"fall-camera": 1024})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_replay_exit(self):
        result = self.run_session(self.state(LAPS, "ts1"), 1, "--boundary", "replay-exit")
        self.assertIn("replay-exit=8192 fades=2048 differences=0 fade-samples=7938", result.stdout)
        self.assertIn("preview-stops=512 pauses=256 resumes=896 shots=304", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_course_audio(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "ambience")
        self.assertIn("held=8193 tunnel-voices=7617,0,0,7617,0,0,0,0", result.stdout)
        self.assertIn("ambience=36 emitters=181 gated=167 points=546 samples=2844 split=756", result.stdout)
        self.assertIn("ground=2652 staged=948 audible=3293 level_errors=0", result.stdout)
        self.assertIn("masks=84 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_sound_output(self):
        cases = [(LAPS, "ts1")]
        if LIVE and has_ram(LIVE, "split8"):
            cases.append((LIVE, "split8"))
        for root, name in cases:
            with self.subTest(name=name):
                self.check_output(self.state(root, name), 0, "--boundary", "sound-output",
                                  voices=66, empty=44, wet=66, packets=726, samples=3168000, tails=1188)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_sound_stream(self):
        iop = ram_fixture(LAPS, "ts1", self.path, iop=True)
        result = subprocess.run([SESSION, "--sound-stream", self.state(LAPS, "ts1"), iop],
                                text=True, capture_output=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("commands=98310 gains=98307 registers=393228 differences=0", result.stdout)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the idle Tsukuba driver")
    def test_sound_pool(self):
        self.check_output(self.state(LIVE, "tsB"), 0, "--boundary", "sound-pool",
                          senders=102, accepted=5130, refused=2466, retired=276, preempted=1455,
                          unvoiced=2105, comparisons=16320, voice_checks=3789)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the idle Tsukuba driver")
    def test_sound_scene(self):
        self.check_output(self.state(LIVE, "tsB"), 0, "--boundary", "sound-scene",
                          starts=9, releases=9, split=60, samples=336000, tails=30)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_wheel_effects(self):
        cases = [(LAPS, "ts1")]
        if LIVE and has_ram(LIVE, "split8"):
            cases.append((LIVE, "split8"))
        for directory, name in cases:
            with self.subTest(scene=name):
                self.check_output(self.state(directory, name), 0, "--boundary", "wheel-effects",
                                  emitted=602, recycled=160, expired=442, live=0,
                                  **{"wheel-requests": 640, "leaf-calls": 320, "puff-checks": 52778})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_leaf_motion(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "leaves",
                          eligible=373, shapes=255, emitted=302, expired=302,
                          **{"leaf-triangles": 373, "leaf-checks": 6482})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_spark_contacts(self):
        cases = [(LAPS, "ts1", 31, 320, 64, 24, 133, 1204)]
        if LIVE and has_ram(LIVE, "split8"):
            cases.append((LIVE, "split8", 10, 160, 22, 10, 18, 180))
        for directory, name, points, steps, below, slow, bursts, particles in cases:
            with self.subTest(scene=name):
                self.check_output(self.state(directory, name), 0, "--boundary", "sparks",
                                  points=points, steps=steps, below=below, slow=slow, bursts=bursts,
                                  particles=particles, colours=4097, emitted=380, expired=380,
                                  **{"live-steps": 2621})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_race_sound(self):
        cases = [(LAPS, "ts1", "384 impacts=55 pylons=11 shifts=56")]
        if LIVE and has_ram(LIVE, "split8"):
            cases.append((LIVE, "split8", "192 impacts=110 pylons=22 shifts=28"))
        for directory, name, expected in cases:
            with self.subTest(scene=name):
                result = self.run_session(self.state(directory, name), 0, "--boundary", "race-sound")
                self.assertIn(f"sound-packets={expected} differences=0", result.stdout)
                reads, shots, sends = (192, 65, 18048) if name == "ts1" else (96, 124, 9024)
                self.assertIn(f"scrape-reads={reads} scrape-gates={2*reads} oneshots={shots} ", result.stdout)
                self.assertIn(f" sends={sends} ", result.stdout)
                result = self.run_session(self.state(directory, name), 0, "--boundary", "race-music")
                self.assertIn("music-requests=300 playlist=36 muted=18 challenge-cues=144 differences=0",
                              result.stdout)
                result = self.run_session(self.state(directory, name), 0, "--boundary", "race-level")
                self.assertIn("master=18060 live=7224 dive=3708 paused=660 muted=9150 differences=0",
                              result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_replay_effects(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "replay-effects",
                          courses=42, haze=32, words=806400, settings=1344, lenses=128, vignettes=168, focus=336)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_bike_detail(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "bike-detail",
                          courses=42, requests=336, branches=13104, bikes=132, switches=1058, draws=373,
                          faces=349, treads=692)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_wheel_turn(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "wheel-turn",
                          **{"wheel-turn": 1680, "speeds": 1344, "angles": 3360, "prepared": 180, "treads": 284})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_bike_wheels(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "bike-wheels",
                          **{"bike-wheels": 528, "bytes": 16270560, "vertices": 283588, "scales": 1584})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_bike_joints(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "bike-joints",
                          bikes=132, parked=264, joints=3696, words=469656)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_ghost_display(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "ghost-display",
                          **{"ghost-display": 20122, "visible": 17248, "eye": 948,
                             "equal": 66, "recovery": 640})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_license_controls(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "license-controls",
                          live=1728, guides=864, entries=2592, retries=144, battles=144)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_license_signs(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "license-signs")
        self.assertIn("controls=1024 reads=4096 display=34816 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_checkpoint_order(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "split-times")
        self.assertIn("checkpoint-cases=5760 groups=11520 gaps=14400 negative=864 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_race_status(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "race-status")
        self.assertIn("status-frames=10440 active=6682 signs=3034 penalties=2280 "
                      "handover=1368 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_race_panels(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "race-panels")
        self.assertIn("panel-calls=42 labels=34 opacity=40140 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_rider_editor(self):
        result = self.run_session(self.state(LAPS, "ts1"), 0, "--boundary", "rider-editor")
        self.assertIn("rider-editor bikes=132 cases=1584 passes=3168 words=572616 mismatches=0",
                      result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_garage_tuning(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "garage-tuning",
                          bikes=132, sheets=396, parts=668, changes=2158, auto=110, limits=616,
                          finals=110, words=770, charts=506, points=5676, samples=14574,
                          withheld=15, bytes=144636)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_page_help(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "page-help",
                          widths=15, cases=16, frames=10340)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_instrument_commands(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "instruments",
                          bikes=132, faces=2, layers=2, samples=16474, masks=49422, spans=36507)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_arcade_options(self):
        result = self.run_session(self.state(LAPS, "ts1"), 1, "--boundary", "arcade-options")
        self.assertIn("steering-display=420 tire-colors=512 clock-samples=6060 arcade-options=9 contacts=648 road=108 differences=0", result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the full Tsukuba race")
    def test_two_lap_finish(self):
        # The second lap of the first CPU supplies a route for a test
        # controller. This is a separate ride with feedback from the
        # new rider, not an expectation that the two bikes stay in sync.
        route = self.path / "lap.txt"
        with (Path(LAPS) / "laps1.csv").open(newline="") as f, route.open("w") as out:
            for row in csv.DictReader(f):
                if row["slot"] == "1" and row["lap"] == "2":
                    print(*(row[k] for k in ("station_m", "x_m", "z_m", "speed_mps")), file=out)
        self.check_run(self.state(LAPS, "ts1"), 12050, "--follow", route, slots=4,
                       mode="SinglePlayer", finished=4, player_finished=1, falls=0,
                       resets=0, result_ms=197700, states=48076)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for TT Riding Form")
    def test_form_feedback(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "form-balance",
                          **{"form-balance": 17703, "gains": 35406, "dirt": 34658})

    def tsukuba_tape(self):
        start = self.state(LAPS, "ts1")
        pad = self.path / "race.pad"
        inputs = (Path(LAPS) / "timed2.pad").read_bytes()
        self.assertEqual(len(inputs), 11915 * 16)
        return start, pad, inputs

    @unittest.skipUnless(LAPS and (Path(LAPS) / "timed2.pad").exists(),
                         "Set TTR_LAPS with the timed2.pad steering inputs")
    def test_riding_form_turn(self):
        # Keep the neutral lead-in and change only the player's form.
        # All four machines and fitted riders are compared to TT at every step.
        start, pad, inputs = self.tsukuba_tape()
        steps = 960
        pad.write_bytes((bytes([0, 0, 0, 6]) + bytes(12)) * 186 + inputs[:16 * (steps - 186)])
        for name in ("WITH", "IN", "OUT", "DIRT", "LEAN", "ELBOW"):
            with self.subTest(form=name):
                result = subprocess.run([SESSION, DISC, start, str(steps), "--inputs", pad, "--form", name],
                                        text=True, capture_output=True, timeout=300)
                self.assertEqual(result.returncode, 0, result.stderr + result.stdout[-600:])
                lines = result.stdout.splitlines()
                fields = dict(x.split("=", 1) for x in lines[-1].split())
                for key, value in dict(form=name, handover=156, steps=steps, slots=4,
                                       states=4 * (steps + 1), differences=0, falls=0).items():
                    self.assertEqual(fields[key], str(value))
                values = [tuple(map(int, row.split(",")[1:])) for row in lines if row.startswith("form,")]
                self.assertEqual([v[0] for v in values], list(range(1, steps + 1)))
                # roll, steer, speed, yaw rate, fork travel, hip shift, elbow, L/R boot phase
                if name == "WITH":
                    reference = values
                    continue
                first = [next((a[0] for a, b in zip(reference, values) if a[k] != b[k]), 0)
                         for k in range(1, 8)]
                if name == "ELBOW":
                    self.assertEqual(first, [0, 0, 0, 0, 0, 0, 1])
                else:
                    self.assertEqual(first, [157, 158, 158, 157, 157, 221, 0 if name == "LEAN" else 1])
                if name == "DIRT":
                    self.assertEqual([v[0] for v in values if v[9] == 4], list(range(885, 908)))

    @unittest.skipUnless(LAPS and (Path(LAPS) / "timed2.pad").exists(),
                         "Set TTR_LAPS with the timed2.pad steering inputs")
    def test_recorded_controls(self):
        start, pad, inputs = self.tsukuba_tape()
        cases = [(start, bytes([0, 0, 0, 6]) + bytes(12), 1, 1, 0)]
        if LIVE and has_ram(LIVE, "tsB"):
            cases.append((self.state(LIVE, "tsB"), b"\x10\x00" * 8, 10, 9, 2))
        for base, previous, falls, resets, walls in cases:
            with self.subTest(base=base.stem):
                pad.write_bytes(previous * 186 + inputs)
                self.check_run(base, 12101, "--inputs", pad, slots=4, states=48408,
                               falls=falls, resets=resets, wall_hits=walls, wall_falls=walls,
                               finished=3, player_finished=0)

    def rider(self, state, *args, **expected):
        result = subprocess.run([ROOT / "build" / ("ttfallcheck" + EXT), DISC, state,
                                 *map(str, args)], text=True, capture_output=True, timeout=180)
        self.assertEqual(result.returncode, 0, (result.stderr + result.stdout)[:2000])
        fields = dict(p.split("=", 1) for p in result.stdout.splitlines()[-1].split())
        for key, value in dict(expected, differences=0).items():
            self.assertEqual(fields[key], str(value), result.stdout)
        return int(fields["words"])

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the FTR Challenge display")
    def test_challenge_board(self):
        result = self.run_session(self.state(LIVE, "charef7"), 0, "--from-preview", "--boundary", "challenge-board")
        self.assertIn("challenge-board frames=11975 changes=174 tones=202 differences=0", result.stdout)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the FTR start and Battle countdown")
    def test_rider_placement(self):
        state = self.state(LIVE, "charef7")
        self.assertEqual(self.rider(state, "--dimensions", heights=33), 14256)
        self.assertEqual(self.rider(state, "--alignment", planes=260), 1040)
        for slot in range(2):
            self.assertGreater(self.rider(state, "--seated", 130, slot, riding=130, slot=slot), 42000)
        self.rider(self.state(LIVE, "count1"), "--seated", 280, riding=280)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the four-bike Tsukuba grid")
    def test_rider_field(self):
        state = self.state(LAPS, "ts1")
        for slot in range(4):
            with self.subTest(slot=slot):
                self.assertGreater(self.rider(state, "--seated", 1200, slot,
                                              riding=1200, slot=slot), 390000)

    @unittest.skipUnless(STATES and has_ram(STATES, "fall1"),
                         "Set TTR_STATES for a Fuji capture before separation")
    def test_falling_rider(self):
        for option, steps, samples in (("--through", 3, 12), ("--reduced", 2, 20)):
            with self.subTest(substeps=steps):
                words = self.rider(self.state(STATES, "fall1"), option, 300, riding=228, launches=1,
                                   detached=72, substeps=steps, recovery=samples)
                self.assertGreater(words, 109000)
        # Interpose just the wall sweep at the first eligible Fuji step.
        # The launch follows on the next tick with the timer already at 71.
        self.rider(self.state(STATES, "fall1"), "--wall", 300,
                   wall_hits=1, clips=1, riding=229, launches=1,
                   detached=71, substeps=3, recovery=16)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for a Laguna Seca time trial")
    def test_trial_clock(self):
        self.check_run(self.state(LIVE, "frbegin3"), 2250, "--boundary", "trial-clock",
                       start="staged-trial-clock", slots=1, limit=1981, takeover=1981, driver=2,
                       timeout=2161, closed=2191, steps=2191)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for a Laguna Seca time trial")
    def test_trial_line(self):
        result = self.run_session(self.state(LIVE, "frbegin3"), 0, "--boundary", "trial-line", timeout=45)
        self.assertIn("line-cases=2048 rejected=512 differences=0", result.stdout)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for a Laguna Seca time trial")
    def test_free_ghost(self):
        # The two worlds get only the live pad. Both must decide when to
        # promote and rewind a ghost, then ride and place it independently.
        route = self.path / "laguna.txt"
        with route.open("w") as output:
            subprocess.run([SESSION.with_name("tt_ride_test" + EXT), DISC, "battle", "--line"],
                           stdout=output, check=True, timeout=120)
        # The line is generated from the 599-tick Battle launch. The
        # negative-fraction path uses two extra wheel draws each time.
        self.check_run(self.state(LIVE, "frbegin3"), 42000, "--follow", route,
                       mode="FreeRun", slots=1, ghost_starts=2, ghost_steps=30861,
                       ghost_ahead=18789, ghost_advances=3, passes=36, best=156998, falls=0, resets=0)

    @unittest.skipUnless(STATES, "Set TTR_STATES for the Fuji Free Run")
    def test_free_run(self):
        self.check_run(self.state(STATES, "right0"), 1200, mode="FreeRun",
                       slots=1, states=1201, falls=4, resets=4)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for two-bike Practice")
    def test_free_race_entries(self):
        result = self.run_session(self.state(LIVE, "pref4"), 0, "--boundary", "free-race")
        self.assertIn("conditions=396 disabled=1 free-race bikes=132 paints=251 sheets=396 bytes=289272 differences=0",
                      result.stdout)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_series_grid(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "series-grid",
                          **{"series-grids": 1217, "series-scores": 3888})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_series_save(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "series-save",
                          championships=11, visits=43, riders=172, grids=86)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_movie_sound(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "movie-sound", **{"movie-requests": 32})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_title_playback(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "title-playback",
                          **{"title-items": 576, "files": 15, "cameras": 896})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_calendar(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "calendar", **{"calendar-days": 378})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_garage_members(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-garage",
                          **{"garage-dates": 1000, "ranks": 17000, "powers": 1799})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_garage_sorting(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-catalog",
                          fields=2376, orders=168, positions=6336, colors=251, edges=10976)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_arcade_catalog(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-arcade",
                          access=870, codes=2112, flags=264, dry=131, challenge=105, normal=76,
                          dirt=0, courses=42, multi=31)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_menu_draws(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-draws",
                          seeded=1024, timed=1024, rebuilds=240, tracks=12600)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_menu_units(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-units", **{"unit-checks": 6501})

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_menu_motion(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-motion",
                          rotations=60, ticks=9000)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the US executable state")
    def test_menu_graphs(self):
        self.check_output(self.state(LAPS, "ts1"), 0, "--boundary", "menu-graphs",
                          paths=42, segments=10710, ticks=15120)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the two-player wheel grid")
    def test_steering_options(self):
        self.check_run(self.state(LIVE, "count1"), 680, "--boundary", "steering-options",
                       start="staged-wheels", slots=2, steps=680, states=1362)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the two-player grid")
    def test_battle_controls(self):
        state = self.state(LIVE, "count1")
        for index, (start, handicap) in enumerate((("battle-grid", 0), ("battle-ahead", 150),
                                                    ("battle-behind", -250))):
            with self.subTest(start=start):
                self.check_run(state, 960, "--boundary", start, start=start, slots=2, held=599,
                               steps=960, states=1922, handicap=handicap, boost=index,
                               damage=2-index, laps=2+index)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the two-player grid")
    def test_battle_tires(self):
        state = self.state(LIVE, "count1")
        self.check_output(state, 0, "--boundary", "battle-wear", cases=1920, wheels=3840,
                          capped=128, advances=256, colors=2560, displays=262144)
        # Continue through a fall and recovery with 599 held ticks.
        self.check_run(state, 4000, "--boundary", "battle-drive", start="battle-drive", slots=2,
                       steps=4000, states=8002, falls=1, resets=1,
                       wear0=512, wear1=1680, wear2=31, wear3=1630)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the Battle output ports")
    def test_port_output(self):
        self.check_output(self.state(LIVE, "count1"), 0, "--boundary", "port-output",
                          ports=2, outputs=32768, muted=14)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the other start modes")
    def test_starts(self):
        for key, mode, slots in (("pref4", "FreePractice", 2), ("frbegin3", "FreeRun", 1),
                                 ("count1", "Battle2P", 2)):
            with self.subTest(mode=mode):
                self.check_run(self.state(LIVE, key), 1200, mode=mode,
                               slots=slots, states=1201 * slots, falls=0, resets=0)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the Laguna Seca Battle start")
    def test_battle_results(self):
        state = self.state(LIVE, "count1")
        for case, first, second, winner, time, time2 in (
                # 375CB8 decrements the opening before 2F2140. These
                # board times include the first active tick at 600.
                ("stopped", 747, 0, 0, 2452, 0),
                ("lapped", 836, 860, 0, 3933, 4333),
                ("close", 836, 836, 1, 3939, 3935)):
            with self.subTest(case=case):
                self.check_run(state, 1250, "--boundary", "split-" + case,
                               first=first, second=second, winner=winner, steps=1250, ended=0,
                               finished=2 if second else 1, player_finished=1, result_ms=time,
                               driver1=5, driver2=5 if second else 0, stale_rows=int(case == "close"), time2=time2)

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for course object comparisons")
    def test_course_objects(self):
        # The two boxes are moved at the start and for the second
        # strike. Objects then run freely through the road and walls.
        cases = [(LAPS, "ts1", 18, 312336, 115, 18, 28, 0)]
        if LIVE and has_ram(LIVE, "split9"):
            cases.append((LIVE, "split9", 34, 1113841, 160, 24, 269, 3))
        for source, name, count, states, hits, second, walls, removed in cases:
            with self.subTest(name=name):
                runs = count * 4
                self.check_output(self.state(source, name), 0, "--boundary", "course-objects",
                                  placements=count, runs=runs, ticks=runs*240, states=states,
                                  planes=runs*240, hits=hits, second=second, walls=walls, removed=removed)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE for the school start")
    def test_stop_box(self):
        # Same braking point, different delays leaving the grid. Verify
        # the best time, finish driver and original result words as well
        # as the grade. This particular start has no countdown.
        base = self.state(LIVE, "lstart")
        pad = self.path / "stop.pad"
        for delay, grade, ms in [(0, 2, 28232), (40, 3, 28899), (155, 4, 30816), (291, 0, 33082)]:
            with self.subTest(delay=delay):
                pad.write_bytes(b"".join(struct.pack("<BBbBhh4H", 7, 3, 0, 6, 0, 0,
                                                    4096 * (0 <= i < 1420),
                                                    4096 * (i >= 1420), 0, 0)
                                         for i in range(-delay, 2420 - delay)))
                self.check_run(base, 2420, "--inputs", pad, mode="License", slots=1,
                               player_finished=1, result_code=grade, result_ms=ms)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE with a valid N-1 start")
    def test_stop_box_overrun(self):
        # Both runs must report the contact on one frame, and hand the
        # rider to the braking driver on the following frame.
        base = self.state(LIVE, "lstart")
        for ticks, code in [(1583, -2), (1584, -1)]:
            pad = self.path / "overrun.pad"
            pad.write_bytes(struct.pack("<BBbBhh4H", 7, 3, 0, 6, 0, 0, 4096, 0, 0, 0) * ticks)
            self.check_run(base, ticks, "--inputs", pad, objects=12, hits=1, first_object=1583,
                           object_states=(ticks+1)*12, states=ticks+1, player_finished=int(code == -1), result_code=code)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE with N-1 and the FTR Challenge preview")
    def test_result_movies(self):
        for name, options, cues, counts in (
            ("ln1run3", [], 12, "7 movies=7 misses=0 values=35 buttons=0 wait=0"),
            ("charef7", ["--from-preview"], 42, "21 movies=19 misses=2 values=105 buttons=1024 wait=2402"),
        ):
            with self.subTest(name=name):
                result = self.run_session(self.state(LIVE, name), 0, *options, "--boundary", "test-result")
                self.assertIn("test-results=" + counts + f" orbit=721 cues={cues} differences=0", result.stdout)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE with N-1 and the FTR Challenge preview")
    def test_after_verdict(self):
        # The N-1 state has no valid grid index. Only this staged run
        # restores the original solo slot before starting the exercise.
        self.check_run(self.state(LIVE, "ln1run3"), 2680, "--boundary", "test-n1",
                       start="staged-n1", slots=1, steps=2680, verdict_tick=1696, result_code=2,
                       result_ms=28266, recorded=2176, lap_end=1696, held=479, closed=1)
        state = self.state(LIVE, "charef7")
        # Neutral to disqualification runs through the end of the rider
        # get-up motion. The two line crossings use staged judge inputs.
        for event, limit, verdict, code, end, recorded, closed in (
            ("test-foul", 925, 420, -1, 0, 900, 1),
            ("test-lead-win", 566, 61, 2, 61, 541, 1),
            ("test-line-miss", 595, 61, 0, 0, 595, 0),
        ):
            with self.subTest(event=event):
                self.check_run(state, limit, "--from-preview", "--boundary", event, slots=2,
                               steps=limit, verdict_tick=verdict, result_code=code, lap_end=end,
                               recorded=recorded, closed=closed, falls=int(code == -1))

    @unittest.skipUnless(LIVE, "Set TTR_LIVE with the FTR Challenge quick menu")
    def test_challenge_opponent(self):
        # Uninterrupted live rides. With neutral input the human is
        # disqualified. With the brake held the AI completes three laps
        # without taking control or ending the player's challenge.
        state = self.state(LIVE, "charef7")
        self.check_run(state, 1200, "--from-preview", start="challenge-preview",
                       mode="TTChallenge", slots=2, steps=420, result_code=-1,
                       result_ms=6983, judge_ms=359999999, player_finished=1)
        pad = self.path / "hold.pad"
        pad.write_bytes(struct.pack("<BBbBhh4H", 7, 3, 0, 6, 0, 0, 0, 4096, 0, 0) * 9490)
        self.check_run(state, 9490, "--from-preview", "--inputs", pad, slots=2,
                       steps=9490, finished=1, player_finished=0, result_code=-2)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE with the FTR Challenge quick menu")
    def test_challenge_wins(self):
        state = self.state(LIVE, "charef7")
        for mode, ticks, lead, time in (("pursuit", 6368, 600, 105166),
                                        ("pursuit_line", 9006, 201, 149132)):
            with self.subTest(mode=mode):
                pad = self.ride_pad(mode, ticks, timeout=90)
                self.check_run(state, ticks, "--from-preview", "--inputs", pad, slots=2,
                               steps=ticks, finished=1, falls=0, player_finished=1, result_code=2,
                               result_ms=time, judge_ms=time, lead_ticks=lead,
                               board_steps=ticks, board_tones=17 if mode=="pursuit" else 12)

    @unittest.skipUnless(os.environ.get("TTR_TMAX_START"), "requires TMAX RM at Tsukuba before Start")
    def test_tmax_challenge(self):
        pad = self.ride_pad("tmax_challenge", 5352, timeout=90, stem="tmax")
        self.check_run(Path(os.environ["TTR_TMAX_START"]), 5352, "--from-preview", "--inputs", pad,
                       slots=2, player_finished=1, falls=0, lead_ticks=600, result_code=2, result_ms=87943,
                       judge_ms=87943, first_hit=3994, contact_ticks=120, board_steps=5352, board_tones=15)

    @unittest.skipUnless(LIVE, "Set TTR_LIVE with the FTR Challenge quick menu")
    def test_challenge_boundaries(self):
        # These stage a previous place and timer after handover. The
        # final line checks the previous lead before awarding this tick.
        state = self.state(LIVE, "charef7")
        for name, ticks, code, lead, ms, record in [
                ("lead-win", 61, 2, 600, 49, 49),
                ("lead-reset", 110, -2, 0, 0, 0),
                ("line-win", 61, 2, 1, 35, 35),
                ("line-first", 61, 0, 0, 35, 359999999),
                ("line-miss", 61, 0, 0, 35, 359999999)]:
            with self.subTest(case=name):
                self.check_run(state, 110, "--from-preview", "--boundary", name, steps=ticks,
                               lead_ticks=lead, result_code=code, result_ms=ms,
                               judge_ms=record, player_finished=int(code != -2))

    @unittest.skipUnless(LAPS, "Set TTR_LAPS for the four-bike Tsukuba state")
    def test_three_rider_challenge(self):
        # The loaded Single course hosts the real 4415 pool and models.
        # No rider, timing or driver state crosses from one run to the other.
        state = self.state(LAPS, "ts1")
        pad = self.path / "tz250.pad"
        driver = SESSION.with_name("tt_ride_test" + EXT)
        subprocess.run([driver, DISC, "tz250", pad], check=True, timeout=90)
        self.assertEqual(pad.stat().st_size, 8107 * 16)
        self.check_run(state, 8107, "--tz250", "--inputs", pad, start="staged-tz250", slots=3,
                       steps=8107, place=3, finished=3, falls=0, player_finished=1,
                       result_code=0, result_ms=133256, judge_ms=359999999, lead_ticks=0)
        subprocess.run([driver, DISC, "tz250_win", pad], check=True, timeout=90)
        self.assertEqual(pad.stat().st_size, 7412 * 16)
        self.check_run(state, 7412, "--tz250", "--inputs", pad, start="staged-tz250", slots=3,
                       steps=7412, states=22239, place=1, finished=1, hits=0, falls=0, player_finished=1,
                       released=2, result_code=2, result_ms=121689, judge_ms=121689, lead_ticks=453)
        # Prior place and clock edge, or two reports for a rival pair.
        # In the last-tick case 2 becomes 1 before the fall, in the
        # late case 1 becomes 0 and the fallen rival simply rejoins.
        for name, code, lead, ms, record, falls in [
                ("lead-win", 2, 600, 56, 56, 0),
                ("lead-reset", -2, 0, 0, 0, 0),
                ("line-win", 2, 1, 41, 41, 0),
                ("line-first", 0, 0, 41, 359999999, 0),
                ("line-miss", 0, 0, 41, 359999999, 0),
                ("rivals", -2, 0, 0, 0, 0),
                ("rival-fall", -1, 0, 1883, 359999999, 1),
                ("rival-last", -1, 0, 1883, 359999999, 1),
                ("rival-late", -2, 0, 0, 0, 1)]:
            with self.subTest(case=name):
                ended = int(code != -2)
                self.check_run(state, 280, "--tz250", "--boundary", name, slots=3,
                               steps=114 if ended else 280, player_finished=ended, released=2 * ended,
                               lead_ticks=lead, result_code=code, result_ms=ms, judge_ms=record,
                               falls=falls, resets=int(name == "rival-late"), contact=int(code == -1))

    @unittest.skipUnless(LIVE and has_ram(LIVE, "cln3"),
                         "Optional damaged school grid capture")
    def test_invalid_grid(self):
        result = subprocess.run([SESSION, DISC, self.state(LIVE, "cln3"), "0"],
                                text=True, capture_output=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Invalid solo License grid number", result.stderr)


if __name__ == "__main__":
    unittest.main()

