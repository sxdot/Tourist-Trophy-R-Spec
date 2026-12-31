"""Offline checks for the host arithmetic probe and the independent EE test program."""
import os
from pathlib import Path
from types import SimpleNamespace
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

import float_probe as ref

ROOT = Path(__file__).resolve().parents[1]
HOST = Path(os.environ.get("TTR_FLOAT", ROOT / "build" / ("ttfloat.exe" if sys.platform == "win32" else "ttfloat")))


class FloatProbe(unittest.TestCase):
    def test_scratch_elf(self):
        with TemporaryDirectory() as folder:
            source = Path(folder) / "probe.elf"
            ref.write_elf(source, [(4, 1, 2, 3)])
            data = source.read_bytes()
        self.assertEqual(data[:7], b"\x7fELF\x01\x01\x01")
        self.assertEqual(struct.unpack_from("<I", data, 24)[0], ref.ENTRY)
        self.assertEqual(data[4096:4096 + len(ref.program(1))], ref.program(1))
        self.assertEqual(data[-16:], ref.pack(1, 2, 3, 0x3f800000))
        self.assertLessEqual(ref.SOURCE + 16 * ref.LIMIT, ref.RESULTS)
        self.assertLessEqual(ref.RESULTS + ref.OUTPUT.size * ref.LIMIT, 32 << 20)
        for count in (0, ref.LIMIT + 1):
            with self.assertRaises(ValueError):
                ref.program(count)

    def test_extra_programs(self):
        for probe, width in (("conversions", 80), ("overlap", 84), ("same", 56)):
            with self.subTest(probe=probe):
                data = ref.program(2, probe)
                ops = struct.unpack(f"<{len(data)//4}I", data)
                self.assertLess(len(data), ref.READY - ref.ENTRY)
                self.assertEqual(ref.Report(probe).output.size, width)
                self.assertIn(ref.immediate(9, 9, 9, width), ops)
                stores = [op & 0xffff for op in ops if op >> 26 in (0x39, 0x2b) and (op >> 21) & 31 == 9]
                self.assertEqual(stores, list(range(0, width, 4)))
                if probe == "conversions":
                    self.assertIn(0x46002964, ops)  # cvt.w.s f5,f5
                    self.assertIn(0x46802960, ops)  # cvt.s.w f5,f5
                    self.assertIn(ref.special(0x15, 8, 3, 3), ops)
                elif probe == "same":
                    self.assertIn(ref.scalar(2, 0, 0, 0), ops)
                    self.assertIn(ref.scalar(0x1c, 5, 0, 1), ops)
                else:
                    self.assertIn(ref.scalar(0, 1, 0, 1), ops)
                    self.assertIn(ref.scalar(0x1c, 0, 0, 1), ops)

    def test_conversion_and_overlap_reports(self):
        with TemporaryDirectory() as folder:
            log = Path(folder) / "probe.sites"
            log.write_bytes(ref.SITE.pack(0x43706c, 0x200, 6, 0x41300000, 0, 0) +
                            ref.SITE.pack(0x43707c, 0x241, 6, 13, 0, 0) +
                            ref.SITE.pack(0x22a000, 0x267, 1, 0xbfc00000, 0, 0))
            rows = list(ref.site_samples(log, "conversions"))
            self.assertEqual([row[0][-1] for row in rows], [0, 11, 17])
            with self.assertRaises(ValueError):
                list(ref.site_samples(log, "overlap"))
            report = ref.Report("conversions")
            data = [0]*60
            data[-3] = 7
            report.compare(rows, bytes(120), ref.pack(*data))
            self.assertEqual(report.logged_bad, {"vu0.ftoi4_alias": 1})
            self.assertEqual(report.register_dependency, report.logged_bad)
            self.assertEqual(report.summary()["unclassified_logged"], report.logged_bad)
            self.assertEqual(report.first_logged["vu0.ftoi4_alias"]["lane"], 2)
            for tag in (0, 0x210, 0x20a, 0x280, 0x300):
                log.write_bytes(ref.SITE.pack(0x43706c, tag, 1, 0, 0, 0))
                with self.subTest(tag=tag), self.assertRaises(ValueError):
                    list(ref.site_samples(log, "conversions"))
            log.write_bytes(ref.SITE.pack(0x437068, 128, 1, 0x41000000, 0x40400000, 1) +
                            ref.SITE.pack(0x437074, 0x46, 2, 7, 8, 9) +
                            ref.SITE.pack(0x437080, 0x88, 1, 1, 2, 3))
            rows = list(ref.site_samples(log, "overlap"))
            self.assertEqual([row[0][-1] for row in rows], [14, 12])
            report = ref.Report("overlap")
            data = [0]*42
            data[14] = 1
            report.compare(rows, bytes(64), ref.pack(*data))
            self.assertEqual(report.logged_bad, {"ee.add_right": 1})
            self.assertEqual(report.register_dependency, report.logged_bad)
            self.assertEqual(report.summary()["instruction_count"], 2)

    @unittest.skipUnless(HOST.is_file(), "build ttfloat first")
    def test_signed_and_fixed_conversions(self):
        raw = (0x3fc00000, 0xbfc00000, 0x4f000000, 0xcf000000, 0x1000003, 0x80000000)
        ans = subprocess.run([HOST, "--conversions"], input=b"".join(ref.ROW.pack(x, 0, 0) for x in raw),
                             stdout=subprocess.PIPE, check=True)
        rows = list(ref.Report("conversions").answer.iter_unpack(ans.stdout))
        self.assertEqual(rows[0][6:], (1, 24, 6144, 49152))
        self.assertEqual(rows[1][6:], tuple((-x) & 0xffffffff for x in rows[0][6:]))
        self.assertEqual([row[0] for row in rows[:4]], [1, 0xffffffff, 0x7fffffff, 0x80000000])
        self.assertEqual(rows[4][1], 0x4b800001)
        self.assertEqual(rows[5][2:6], (0xcf000000, 0xcd000000, 0xc9000000, 0xc7800000))

    def test_same_register(self):
        with TemporaryDirectory() as folder:
            path = Path(folder) / "ops"
            path.write_bytes(ref.SITE.pack(0x110004, 0xc2, 8, 0x80000000, 0x80000000, 9) +
                             ref.SITE.pack(0x110000, 0x42, 1, 0, 0, 9))
            self.assertEqual(len(list(ref.site_samples(path, "overlap"))), 1)
            args = SimpleNamespace(probe="same", edges=False, random=80, seed=1, ops=[], sites=[path])
            rows = list(ref.samples(args))
            self.assertTrue(all(a == b for _, a, b, _ in rows))
            self.assertEqual(rows[-1], ((0x110004, 0xc2, 8, 9), 0x80000000, 0x80000000, 9))
            path.write_bytes(ref.SITE.pack(0x110000, 0xc2, 1, 0, 0x80000000, 9))
            with self.assertRaises(ValueError):
                list(ref.site_samples(path, "same"))

    @unittest.skipUnless(os.environ.get("TTR_EVENT_REPLAY") and os.environ.get("TTR_DISC"),
                         "requires an original TMAX Cup round 2 replay")
    def test_live_site_tags(self):
        session = HOST.with_name("ttsession" + HOST.suffix)
        command = [session, os.environ["TTR_DISC"], os.environ["TTR_EVENT_REPLAY"],
                   "1", "--boundary", "player-replay"]
        with TemporaryDirectory() as folder:
            ops, cvt = Path(folder) / "arithmetic", Path(folder) / "conversions"
            env = dict(os.environ, TTR_FLOAT_SITES=str(ops), TTR_CONVERSION_SITES=str(cvt))
            run = subprocess.run(command, env=env, capture_output=True, check=True, timeout=60)
            self.assertIn(b"differences=0", run.stdout)
            def visits(path, probe):
                return {pc: (tag, index, x, y) for (pc, tag, visit, index), x, y, _ in
                        ref.site_samples(path, probe) if visit == 1}
            arithmetic, conversions = visits(ops, "overlap"), visits(cvt, "conversions")
            self.assertEqual(arithmetic[0x437068][0:2], (0x80, 14))  # add.s f0,f21,f0
            self.assertEqual(arithmetic[0x437068][3], 0x40400000)
            self.assertEqual(conversions[0x43706c][:2], (0x200, 0))
            self.assertEqual(conversions[0x43707c][:2], (0x241, 11))
            self.assertEqual(arithmetic[0x4a5b04][:2], (0x46, 12))  # destination is fs, not ACC
            self.assertEqual(arithmetic[0x4a5ddc][:2], (0x86, 19))
            self.assertTrue(visits(ops, "same"))
            before = cvt.read_bytes()
            env.pop("TTR_FLOAT_SITES")
            again = subprocess.run(command, env=env, capture_output=True, timeout=60)
            self.assertNotEqual(again.returncode, 0)
            self.assertEqual(cvt.read_bytes(), before)

    def test_log_mapping(self):
        with TemporaryDirectory() as folder:
            path = Path(folder) / "ops"
            args = SimpleNamespace(edges=False, random=0, seed=1, ops=[path])
            path.write_bytes(ref.pack(8, 10, 11, 4, 12, 0, 14, 13, 0, 11, 14, 15))
            rows = [x for x in ref.samples(args) if x[0]]
            self.assertEqual(rows, [(8, 10, 11, 0x3f800000), (4, 10, 12, 10),
                                    (14, 12, 13, 12), (11, 14, 15, 13)])
            for bad in (b"", b"partial", ref.pack(0, 1, 2), ref.pack(10, 0, 1)):
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    list(ref.samples(args))

    def test_instruction_samples(self):
        with TemporaryDirectory() as folder:
            path = Path(folder) / "samples"
            # In-place sqrt, MADD to ACC, VU0 MSUB.z, DIV and MUL
            # overwriting their left source. The third word of actual
            # data is ACC, independent of the previous instruction.
            tags = [0x84, 0x106, 0x2f, 0x43, 0x42]
            path.write_bytes(b"".join(ref.SITE.pack(0x30789c + 4*i, tag, 8, 1, 2, i)
                                      for i, tag in enumerate(tags)))
            batch = list(ref.site_samples(path))
            self.assertEqual([s[0][-1] for s in batch], [16, 6, 15, 18, 19])
            self.assertEqual(batch[2], ((0x3078a4, 47, 8, 15), 1, 2, 2))
            zero = [0] * len(ref.COLUMNS)
            report = ref.Report()
            rows = [zero.copy() for _ in batch]
            rows[0][16] = 1
            rows[2][15] = 1
            report.compare(batch, bytes(ref.ANSWER.size * len(batch)),
                           b"".join(ref.OUTPUT.pack(*row) for row in rows))
            result = report.summary()
            self.assertEqual(result["instruction_count"], 5)
            self.assertEqual(result["logged_diagnostics"], {"positive_sqrt_alias": 1})
            self.assertEqual(result["unclassified_logged"], {"vu0.msub": 1})
            self.assertEqual(result["first_instruction_errors"]["vu0.msub"]["lane"], 2)
            self.assertEqual(result["instruction_errors"]["30789C ee.sqrt_alias"], 1)
            for bad in (b"", b"short", ref.SITE.pack(0, 0, 1, 2, 3, 4),
                        ref.SITE.pack(0x30789c, 0x10, 1, 2, 3, 4),
                        ref.SITE.pack(0x30789c, 0x40, 0, 2, 3, 4)):
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    list(ref.site_samples(path))

    def test_negative_in_place_control(self):
        # The replay control performs abs, neg and sqrt on the same
        # destination. Its answer must agree with the negative source
        # in another register before a positive mismatch is classified.
        batch = [((0x30789c, 0x84, 1, 16), 0, 0x40000000, 0)]
        native = [0] * 8
        native[4] = 0x3fb504f3
        words = [native[i] for i in ref.NATIVE]
        words[16] = 0x3f9837f0
        words[20] += 1
        report = ref.Report()
        report.compare(batch, ref.ANSWER.pack(*native), ref.OUTPUT.pack(*words))
        result = report.summary()
        self.assertEqual(result["unclassified_logged"], {"ee.sqrt_alias": 1})
        self.assertEqual(result["register_dependency"]["ee.sqrt_negative_alias"], 1)
        self.assertEqual(result["first_instruction_errors"]["ee.sqrt_alias"]["pc"], "30789C")

    def test_disagreements_remain_visible(self):
        # Three separate probes disagree. Only a positive scalar root
        # independently corroborated by the VU and -abs test is classified.
        unit = 0x3f800000
        batch = [(4, unit, unit, 0), (4, unit, unit, 0), (3, unit, 0, 0)]
        native = [unit] * 8
        native[3] = 0x7fffffff
        actual = [[native[i] for i in ref.NATIVE] for _ in batch]
        actual[0][4] += 1
        actual[1][4] += 1
        actual[1][12] += 1
        actual[2][3] = 0x7f7fffff
        report = ref.Report()
        report.compare(batch, ref.ANSWER.pack(*native) * 3,
                       b"".join(ref.OUTPUT.pack(*row) for row in actual))
        result = report.summary()
        self.assertEqual(result["checks"], 63)
        self.assertEqual(result["logged_mismatches"], {"ee.sqrt": 2, "ee.div": 1})
        self.assertEqual(result["mismatches"]["vu0.sqrt"], 1)
        self.assertEqual(result["logged_diagnostics"], {"positive_sqrt_only": 1, "ee_div_zero_saturation": 1})
        self.assertEqual(result["unclassified_logged"], {"ee.sqrt": 1})
        self.assertEqual(result["register_dependency"], {"ee.sqrt_alias": 2, "ee.div_alias": 1})
        self.assertEqual(result["first"]["ee.sqrt"]["row"], 0)
        with self.assertRaises(ValueError):
            report.compare(batch, b"", b"")

    @unittest.skipUnless(HOST.is_file(), "build ttfloat first")
    def test_native(self):
        # The asymmetric product with 1.0 on the left is a sensitive
        # check of the EE multiplier and of compiler reassociation.
        one, two, three = 0x3f800000, 0x40000000, 0x40400000
        data = ref.pack(one, two, three, one, 0x43e1e615, 0xbf800000,
                        0x43e1e615, one, 0, one, 0, 0)
        process = subprocess.run([HOST], input=data, capture_output=True, check=True)
        a, b, c, d = ref.ANSWER.iter_unpack(process.stdout)
        self.assertEqual(a, (three, 0xbf800000, two, 0x3f000000, 0x3fb504f3,
                             0x3f3504f3, 0x40a00000, one))
        self.assertEqual((b[2], c[2]), (0x43e1e614, 0x43e1e615))
        self.assertEqual((d[3], d[5]), (0x7fffffff, 0x7fffffff))
        for bad in (b"", data[:-1]):
            self.assertEqual(subprocess.run([HOST], input=bad, capture_output=True).returncode, 2)


if __name__ == "__main__":
    unittest.main()

