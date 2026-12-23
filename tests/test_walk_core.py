"""Build the firmware's C walk detection core on this computer and test it.

Needs a host C compiler: WALK_CC, gcc on PATH, or MSYS2 gcc. Skipped without one.
"""

import csv
import os
from pathlib import Path
import random
import shutil
import subprocess
import tempfile
import unittest

from analysis.compare_csi_scores import scored_windows
from analysis.replay_csi import parse_record, replay
from analysis.walk_detection import (DEFAULT_CSI_THRESHOLD, DEFAULT_MODE, DEFAULT_THRESHOLD_DB, MODES,
                                     LiveDetector)
from tests.test_walk_detection import csi_line

ROOT = Path(__file__).resolve().parents[1]
FIRMWARE = ROOT / "firmware" / "walk-monitor"
CORE = FIRMWARE / "components" / "walk_core"
HOST_TEST = FIRMWARE / "host_test"
MSYS2_GCC = Path("C:/msys64/usr/bin/gcc.exe")


def find_compiler():
    if os.environ.get("WALK_CC"):
        return Path(os.environ["WALK_CC"])
    found = shutil.which("gcc")
    if found:
        return Path(found)
    return MSYS2_GCC if MSYS2_GCC.is_file() else None


COMPILER = find_compiler()


def compiler_env():
    env = dict(os.environ)
    env["PATH"] = str(COMPILER.parent) + os.pathsep + env.get("PATH", "")
    return env


def build(sources, output):
    command = [str(COMPILER), "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2",
               "-I", str(CORE / "include"), *map(str, sources), str(CORE / "walk_core.c"),
               "-o", str(output), "-lm"]
    subprocess.run(command, check=True, capture_output=True, text=True, env=compiler_env())
    return output


def parsed_packets(raw):
    """The records LiveDetector would parse from these bytes, as walk_replay input."""
    rows = []
    for line in raw.split(b"\n")[:-1]:
        if not line.startswith(b"CSI_DATA,"):
            continue
        try:
            record = parse_record(line.rstrip(b"\r"))
        except (ValueError, csv.Error, UnicodeError):
            continue
        fields = [record[k] for k in ("id", "local_timestamp", "rssi", "channel", "secondary_channel",
                                      "sig_mode", "bandwidth", "len")]
        rows.append(" ".join(map(str, fields + record["data"][:128])))
    return "\n".join(rows) + "\n"


def synthetic_stream(seed=7, packets=4000):
    """Router-like CSI lines with jitter, gaps, a second format, wrap-around and bad packets."""
    rng = random.Random(seed)
    lines = []
    packet_id = 0
    timestamp = 2**32 - 3_000_000  # wraps after about 3 s
    rssi = -45
    channel = [rng.randint(-30, 30) for _ in range(128)]
    for n in range(packets):
        packet_id += 1
        step = rng.choice((9_000, 10_000, 11_000))
        if rng.random() < 0.004:
            step = rng.randint(300_000, 2_500_000)  # a stall
        timestamp = (timestamp + step) % 2**32
        walking = (n // 600) % 2 == 1
        if walking or rng.random() < 0.05:
            rssi = max(-80, min(-20, rssi + rng.choice((-2, -1, 0, 1, 2) if walking else (-1, 1))))
        sig_mode, bandwidth = (0, 0) if rng.random() < 0.2 else (1, 1)
        noise = 6 if (n // 400) % 2 else 1  # changes out of step with the RSSI
        csi = [v + rng.randint(-noise, noise) for v in channel]
        if rng.random() < 0.003:
            csi = [0] * 128
        if not sig_mode:
            csi *= 3  # a longer CSI buffer
        line_id, line_ts = packet_id, timestamp
        if rng.random() < 0.003:
            line_id -= 1  # repeated id
        if rng.random() < 0.003:
            line_ts = (timestamp - 50_000) % 2**32  # timestamp steps back
        lines.append(csi_line(line_id, line_ts, rssi, sig_mode=sig_mode, bandwidth=bandwidth, csi=csi))
        if rng.random() < 0.002:
            lines.append(b"CSI_DATA,broken\n")
    return b"".join(lines)


@unittest.skipIf(COMPILER is None, "no host C compiler")
class WalkCoreHostTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        build_dir = Path(cls.directory.name)
        cls.checks = build([HOST_TEST / "test_walk_core.c"], build_dir / "test_walk_core.exe")
        cls.replay = build([HOST_TEST / "walk_replay.c"], build_dir / "walk_replay.exe")

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def test_core_checks_pass(self):
        result = subprocess.run([str(self.checks)], capture_output=True, text=True, env=compiler_env())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def assert_matches_python(self, raw, threshold=DEFAULT_THRESHOLD_DB,
                              csi_threshold=DEFAULT_CSI_THRESHOLD, mode=DEFAULT_MODE):
        expected = LiveDetector(threshold, csi_threshold=csi_threshold, mode=mode).feed(raw)
        result = subprocess.run([str(self.replay), repr(threshold), repr(csi_threshold), mode], input=parsed_packets(raw),
                                capture_output=True, text=True, check=True, env=compiler_env())
        actual = [line.split() for line in result.stdout.splitlines()]
        self.assertEqual(len(actual), len(expected))
        for (start_us, filled, complete, score, csi, walking, _), window in zip(actual, expected):
            self.assertEqual(int(start_us) / 1e6, window.start_s)
            self.assertEqual(int(filled), window.filled_bins)
            if window.score_db is None:
                self.assertEqual(complete, "0")
                self.assertEqual(walking, "0")
            else:
                self.assertEqual(complete, "1")
                self.assertEqual(float(score), window.score_db)
                self.assertAlmostEqual(float(csi), window.csi_score, places=6)  # single precision on the board
                self.assertEqual(walking == "1", window.walking)
        return expected

    def test_synthetic_stream_matches_python_detector(self):
        raw = synthetic_stream()
        for mode in MODES:
            with self.subTest(mode=mode):
                windows = self.assert_matches_python(raw, mode=mode)
                self.assertTrue(any(w.walking for w in windows))
                self.assertTrue(any(w.walking is False for w in windows))
        self.assertTrue(any(w.score_db is None for w in windows))
        # The stream has windows where only one of the two signals reaches its threshold.
        self.assertTrue(any(w.rssi_over and not w.csi_over for w in windows))
        self.assertTrue(any(w.csi_over and not w.rssi_over for w in windows))

    def test_steady_csi_score_matches_the_comparison_tool(self):
        raw = synthetic_stream(seed=5)
        expected = [w["csi_steady"] for w in scored_windows(replay(raw)[0])]
        result = subprocess.run([str(self.replay), "0.4", "0.025", "both"], input=parsed_packets(raw),
                                capture_output=True, text=True, check=True, env=compiler_env())
        actual = [float(fields[6]) for fields in map(str.split, result.stdout.splitlines()) if fields[2] == "1"]
        self.assertGreater(len(actual), 5)
        self.assertIn(len(expected) - len(actual), (0, 1))  # the board does not score an unfinished window
        for board, tool in zip(actual, expected):
            self.assertAlmostEqual(board, tool, places=5)

    def test_thresholds_are_respected(self):
        self.assert_matches_python(synthetic_stream(seed=3), threshold=0.25, csi_threshold=0.04)

    def test_local_recordings_match_python_detector(self):
        logs = sorted((ROOT / "captures").rglob("csi-serial-*.log"))
        if not logs:
            self.skipTest("no local recordings in captures/")
        for log in logs:
            with self.subTest(log=log.name):
                self.assert_matches_python(log.read_bytes())


if __name__ == "__main__":
    unittest.main()
