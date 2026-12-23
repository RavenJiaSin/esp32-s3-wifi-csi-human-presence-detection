from hashlib import sha256
import json
from math import sqrt
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from analysis.replay_csi import parse_record
from analysis.walk_detection import (DEFAULT_THRESHOLD_DB, DeviceClock, LiveDetector, WalkWindows, analyze,
                                     csi_amplitudes, describe)

BIN_US = 100_000
STEADY = [0.6, 0.8]  # normalized amplitudes of two subcarriers
STEADY_CSI = [3, -4] * 64
# Half of the 62 I/Q pairs that count (the first two are left out) are twice as strong.
CHANGED_CSI = [3, -4] * 33 + [6, -8] * 31
# The score of a window that alternates between the two, 100 ms each: every subcarrier
# moves half its difference away from its mean.
ALTERNATING_SCORE = sqrt(31 * ((1 / 62**0.5 - 1 / 155**0.5) ** 2 + (2 / 155**0.5 - 1 / 62**0.5) ** 2)) / 2


def csi_line(packet_id, timestamp, rssi, sig_mode=1, bandwidth=1, csi=STEADY_CSI):
    """One firmware CSI_DATA line in the 25-column ESP32-S3 format."""
    data = ",".join(map(str, csi))
    return (f"CSI_DATA,{packet_id},aa:bb:cc:dd:ee:ff,{rssi},11,{sig_mode},7,{bandwidth},1,1,0,1,0,1,"
            f"-94,0,3,1,{timestamp},0,83,1,{len(csi)},0,\"[{data}]\"\n").encode("ascii")


def record(packet_id, timestamp, rssi=-30, **format_fields):
    return parse_record(csi_line(packet_id, timestamp, rssi, **format_fields).rstrip(b"\n"))


def push_bins(windows, rssi_by_bin, offset_us=0):
    """Push one packet in the middle of each 100 ms bin; return finished windows."""
    finished = []
    for index, rssi in enumerate(rssi_by_bin):
        if rssi is not None:
            finished += windows.push(offset_us + index * BIN_US + 50_000, rssi, STEADY)
    return finished


class WindowScoreTest(unittest.TestCase):
    def test_alternating_rssi_scores_one_db_and_is_walking(self):
        windows = WalkWindows(threshold_db=0.5, mode="rssi")
        push_bins(windows, [-30, -31] * 10)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 1.0)
        self.assertTrue(window.walking)

    def test_constant_rssi_scores_zero_and_is_not_walking(self):
        windows = WalkWindows(threshold_db=0.5, mode="rssi")
        push_bins(windows, [-30] * 20)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 0.0)
        self.assertFalse(window.walking)

    def test_score_equal_to_threshold_counts_as_walking(self):
        windows = WalkWindows(threshold_db=1 / 19, mode="rssi")
        push_bins(windows, [-30] * 10 + [-31] * 10)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 1 / 19)
        self.assertTrue(window.walking)

    def test_default_threshold_needs_eight_one_db_changes(self):
        # Seven 1 dB changes (0.368 dB) appear as isolated spikes in quiet rooms.
        quiet = WalkWindows(threshold_db=DEFAULT_THRESHOLD_DB, mode="rssi")
        push_bins(quiet, [-30, -31] * 4 + [-31] * 12)
        moving = WalkWindows(threshold_db=DEFAULT_THRESHOLD_DB, mode="rssi")
        push_bins(moving, [-30, -31] * 4 + [-30] * 12)
        self.assertFalse(quiet.finish()[0].walking)
        self.assertTrue(moving.finish()[0].walking)

    def test_last_packet_in_each_bin_is_used(self):
        windows = WalkWindows(threshold_db=0.5, mode="rssi")
        windows.push(0, -40, STEADY)
        push_bins(windows, [-30] * 20)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 0.0)

    def test_window_with_five_empty_bins_is_not_scored(self):
        windows = WalkWindows(threshold_db=0.5, mode="rssi")
        push_bins(windows, [-30] * 5 + [None] * 5 + [-30] * 10)
        [window] = windows.finish()
        self.assertEqual(window.filled_bins, 15)
        self.assertIsNone(window.score_db)
        self.assertIsNone(window.walking)

    def test_up_to_four_empty_bins_are_left_out_of_the_score(self):
        # The jump across the gap does not count: 12 changes of 1 dB over 14 adjacent pairs.
        windows = WalkWindows(threshold_db=0.5, mode="rssi")
        push_bins(windows, [-30, -31, -30, -31, -31] + [None] * 4 + [-60, -61] * 5 + [-61])
        [window] = windows.finish()
        self.assertEqual(window.filled_bins, 16)
        self.assertEqual(window.score_db, 12 / 14)
        self.assertTrue(window.walking)

    def test_windows_are_emitted_in_order_with_empty_gap_windows(self):
        windows = WalkWindows(threshold_db=0.5, mode="rssi")
        push_bins(windows, [-30] * 20)
        finished = windows.push(4_050_000, -30, STEADY)
        self.assertEqual([w.start_s for w in finished], [0.0, 2.0])
        self.assertEqual([w.filled_bins for w in finished], [20, 0])
        [last] = windows.finish()
        self.assertEqual((last.start_s, last.filled_bins), (4.0, 1))

    def test_finish_without_packets_returns_nothing(self):
        self.assertEqual(WalkWindows(threshold_db=0.5, mode="rssi").finish(), [])


class CsiAmplitudesTest(unittest.TestCase):
    def assert_same(self, data):
        for actual, expected in zip(csi_amplitudes(data), csi_amplitudes(STEADY_CSI), strict=True):
            self.assertAlmostEqual(actual, expected, places=12)

    def test_one_amplitude_per_subcarrier_with_unit_norm(self):
        amplitudes = csi_amplitudes(CHANGED_CSI)
        self.assertEqual(len(amplitudes), 62)
        self.assertAlmostEqual(sum(a * a for a in amplitudes), 1.0)
        self.assertAlmostEqual(amplitudes[-1], 2 * amplitudes[0])

    def test_transmit_power_does_not_count(self):
        self.assert_same([6, -8] * 64)

    def test_phase_does_not_count(self):
        self.assert_same([4, 3] * 20 + [-5, 0] * 44)

    def test_first_word_is_ignored_because_hardware_may_mark_it_invalid(self):
        self.assert_same([99, -99, 50, 7] + [3, -4] * 62)

    def test_only_the_first_128_values_count(self):
        self.assert_same(STEADY_CSI + CHANGED_CSI * 2)

    def test_csi_without_energy_is_unusable(self):
        self.assertIsNone(csi_amplitudes([99, 99, 99, 99] + [0] * 124))


class CsiScoreTest(unittest.TestCase):
    def score(self, amplitudes_by_bin):
        """The score of one window; each bin is a list of packets, or None when it is empty."""
        windows = WalkWindows(threshold_db=0.4)
        for index, packets in enumerate(amplitudes_by_bin):
            for i, amplitudes in enumerate(packets or []):
                windows.push(index * BIN_US + i, -30, amplitudes)
        [window] = windows.finish()
        return window.csi_score

    def test_steady_amplitudes_score_zero(self):
        self.assertAlmostEqual(self.score([[STEADY]] * 20), 0.0)

    def test_variances_of_the_subcarriers_add_up(self):
        # Standard deviations of 0.03 and 0.04 over the window.
        self.assertAlmostEqual(self.score([[[0.60, 0.80]], [[0.66, 0.72]]] * 10), 0.05)

    def test_a_slow_change_counts_although_neighbouring_packets_are_alike(self):
        self.assertAlmostEqual(self.score([[[0.6, 0.8]]] * 10 + [[[0.6, 0.7]]] * 10), 0.05)

    def test_noise_inside_a_bin_averages_out(self):
        self.assertAlmostEqual(self.score([[[0.5, 0.9], [0.7, 0.7]]] * 20), 0.0)

    def test_a_bin_with_more_packets_does_not_weigh_more(self):
        self.assertAlmostEqual(self.score([[[0.6, 0.8]] * 9, [[0.6, 0.9]]] * 10), 0.05)

    def test_empty_bins_are_left_out(self):
        self.assertAlmostEqual(self.score([[[0.6, 0.8]]] * 8 + [None] * 4 + [[[0.6, 0.9]]] * 8), 0.05)

    def test_window_with_too_few_bins_has_no_score(self):
        self.assertIsNone(self.score([[STEADY]]))


class FusionTest(unittest.TestCase):
    MOVING, STILL = [-30, -31] * 10, [-30] * 20

    def window(self, mode, rssi_by_bin, csi_score, csi_threshold=0.025):
        windows = WalkWindows(threshold_db=0.4, csi_threshold=csi_threshold, mode=mode)
        for index, rssi in enumerate(rssi_by_bin):
            windows.push(index * BIN_US, rssi, [0.6 + 2 * csi_score * (index % 2)])
        [window] = windows.finish()
        return window

    def test_each_mode_combines_the_two_signals(self):
        for mode, expected in (("both", [True, False, False, False]),
                               ("either", [True, True, True, False]),
                               ("rssi", [True, True, False, False]),
                               ("csi", [True, False, True, False])):
            with self.subTest(mode=mode):
                actual = [self.window(mode, rssi, csi).walking for rssi, csi in (
                    (self.MOVING, 0.04), (self.MOVING, 0.01), (self.STILL, 0.04), (self.STILL, 0.01))]
                self.assertEqual(actual, expected)

    def test_both_is_the_default_mode(self):
        windows = WalkWindows(threshold_db=0.4)
        for index, rssi in enumerate(self.MOVING):
            windows.push(index * BIN_US, rssi, STEADY)
        self.assertFalse(windows.finish()[0].walking)

    def test_unknown_mode_is_rejected(self):
        with self.assertRaises(ValueError):
            WalkWindows(threshold_db=0.4, mode="csi+rssi")

    def test_csi_score_equal_to_threshold_counts(self):
        score = self.window("both", self.MOVING, 0.03).csi_score
        self.assertTrue(self.window("both", self.MOVING, 0.03, csi_threshold=score).walking)

    def test_description_shows_both_scores_and_which_reached_the_threshold(self):
        text = describe(self.window("both", self.MOVING, 0.015))
        self.assertIn("RSSI  1.000 dB 達標", text)
        self.assertIn("CSI  1.50% 未達", text)
        self.assertTrue(text.endswith("未走動"))


def one_window(first_id, first_time_us, rssi_by_bin, **format_fields):
    return [record(first_id + i, first_time_us + i * BIN_US, rssi, **format_fields)
            for i, rssi in enumerate(rssi_by_bin)]


class AnalyzeTest(unittest.TestCase):
    def test_minority_packet_format_is_left_out(self):
        main = one_window(1, 0, [-30] * 20)
        other = [record(100 + i, 50_000 + i * BIN_US, -60, sig_mode=0) for i in range(5)]
        records = sorted(main + other, key=lambda r: r["local_timestamp"])
        for index, item in enumerate(records):
            item["id"] = index + 1
        result = analyze(records, threshold_db=0.5)
        self.assertEqual(result.records_used, 20)
        self.assertEqual([w.score_db for w in result.windows], [0.0])

    def test_segment_uses_median_of_complete_windows_only(self):
        records = (one_window(1, 0, [-30] * 20)
                   + one_window(21, 2_000_000, [-30, -31] * 10)
                   + one_window(41, 4_000_000, [-30, -31] * 10)
                   + one_window(61, 6_000_000, [-30, -31] * 5))
        result = analyze(records, threshold_db=0.75, mode="rssi")
        self.assertEqual(result.complete_windows, 3)
        self.assertEqual(result.walking_windows, 2)
        self.assertEqual(result.segment_score_db, 1.0)
        self.assertTrue(result.segment_walking)

    def test_changing_csi_and_rssi_together_are_walking(self):
        records = [record(i + 1, i * BIN_US, -30 - i % 2, csi=CHANGED_CSI if i % 2 else STEADY_CSI)
                   for i in range(20)]
        result = analyze(records, threshold_db=0.4)
        self.assertAlmostEqual(result.segment_csi_score, ALTERNATING_SCORE)
        self.assertTrue(result.segment_walking)

    def test_power_steps_with_steady_csi_are_not_walking(self):
        # A phone hotspot steps its transmit power: RSSI jumps, the channel does not change.
        records = [record(i + 1, i * BIN_US, -26 - 2 * (i % 2), csi=[6, -8] * 64 if i % 2 else STEADY_CSI)
                   for i in range(20)]
        result = analyze(records, threshold_db=0.4)
        self.assertEqual(result.segment_score_db, 2.0)
        self.assertAlmostEqual(result.segment_csi_score, 0.0)
        self.assertFalse(result.segment_walking)

    def test_packets_with_csi_without_energy_are_left_out(self):
        records = one_window(1, 0, [-30] * 20)
        records.append(record(21, 1_960_000, -90, csi=[0] * 128))
        result = analyze(records, threshold_db=0.4)
        self.assertEqual(result.records_used, 20)
        self.assertEqual(result.segment_score_db, 0.0)

    def test_csi_is_compared_only_within_the_dominant_format(self):
        records = []
        for i in range(21):
            records.append(record(2 * i + 1, i * BIN_US, -30))
            if i < 20:
                records.append(record(2 * i + 2, i * BIN_US + 50_000, -30, sig_mode=0, csi=CHANGED_CSI))
        self.assertAlmostEqual(analyze(records, threshold_db=0.4).windows[0].csi_score, 0.0)

    def test_no_complete_window_gives_no_segment_verdict(self):
        result = analyze(one_window(1, 0, [-30] * 10), threshold_db=0.5)
        self.assertIsNone(result.segment_score_db)
        self.assertIsNone(result.segment_walking)


def window_lines(first_id, first_time_us, rssi_by_bin):
    return b"".join(csi_line(first_id + i, first_time_us + i * BIN_US, rssi)
                    for i, rssi in enumerate(rssi_by_bin))


class OfflineCommandTest(unittest.TestCase):
    def run_command(self, directory, raw, metadata_changes=None, options=("--mode", "rssi"),
                    encoding="utf-8"):
        log = directory / "csi-serial-test.log"
        meta = directory / "capture-test.json"
        log.write_bytes(raw)
        metadata = {"sha256": sha256(raw).hexdigest(), "bytes": len(raw), "capture_seconds": 4.0,
                    "status": "complete", "label": "test"}
        metadata.update(metadata_changes or {})
        meta.write_text(json.dumps(metadata), encoding="utf-8")
        output = directory / "result"
        process = subprocess.run(
            [sys.executable, "-m", "analysis.walk_detection", str(log), str(meta),
             "--threshold", "0.5", "--output", str(output), *options],
            capture_output=True, text=True, encoding=encoding,
            env={**os.environ, "PYTHONUTF8": "0", "PYTHONIOENCODING": encoding})
        return process, output / "walk-detection.json"

    def test_writes_window_verdicts_and_segment_verdict(self):
        raw = window_lines(1, 0, [-30] * 20) + window_lines(21, 2_000_000, [-30, -32] * 10)
        with TemporaryDirectory() as directory:
            process, result_path = self.run_command(Path(directory), raw)
            self.assertEqual(process.returncode, 0, process.stderr)
            result = json.loads(result_path.read_text(encoding="utf-8"))
        self.assertEqual(result["threshold_db"], 0.5)
        self.assertEqual([w["walking"] for w in result["windows"]], [False, True])
        self.assertEqual(result["segment_score_db"], 1.0)
        self.assertTrue(result["segment_walking"])

    def test_default_verdict_needs_csi_and_reports_both_thresholds(self):
        raw = window_lines(1, 0, [-30, -32] * 10)
        with TemporaryDirectory() as directory:
            process, result_path = self.run_command(Path(directory), raw, options=("--csi-threshold", "0.005"))
            self.assertEqual(process.returncode, 0, process.stderr)
            result = json.loads(result_path.read_text(encoding="utf-8"))
        self.assertEqual((result["mode"], result["threshold_db"], result["csi_threshold"]), ("both", 0.5, 0.005))
        self.assertAlmostEqual(result["windows"][0]["csi_score"], 0.0)
        self.assertFalse(result["segment_walking"])

    def test_output_can_be_redirected_on_a_traditional_chinese_windows(self):
        raw = window_lines(1, 0, [-30, -32] * 10)
        with TemporaryDirectory() as directory:
            process, _ = self.run_command(Path(directory), raw, options=(), encoding="cp950")
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertIn("未走動", process.stdout)

    def test_rejects_log_that_does_not_match_its_metadata(self):
        raw = window_lines(1, 0, [-30] * 20)
        with TemporaryDirectory() as directory:
            process, result_path = self.run_command(Path(directory), raw, {"sha256": "0" * 64})
            self.assertNotEqual(process.returncode, 0)
            self.assertFalse(result_path.exists())


class LiveDetectorTest(unittest.TestCase):
    # One full window of alternating RSSI, then one packet that closes it.
    STREAM = window_lines(1, 0, [-30, -31] * 10) + csi_line(21, 2_050_000, -30)

    def feed_all(self, detector, chunks):
        finished = []
        for chunk in chunks:
            finished += detector.feed(chunk)
        return finished

    def test_lines_split_across_chunks_are_joined(self):
        chunks = [self.STREAM[i:i + 7] for i in range(0, len(self.STREAM), 7)]
        [window] = self.feed_all(LiveDetector(threshold_db=0.5, warmup_records=5, mode="rssi"), chunks)
        self.assertEqual((window.start_s, window.score_db, window.walking), (0.0, 1.0, True))

    def test_log_lines_and_broken_csi_lines_are_skipped(self):
        lines = self.STREAM.splitlines(keepends=True)
        noisy = lines[:3] + [b"I (7306) example_connect: Got IPv4 event\n", b"CSI_DATA,12,broken\n"] + lines[3:]
        [window] = self.feed_all(LiveDetector(threshold_db=0.5, warmup_records=5), noisy)
        self.assertEqual(window.score_db, 1.0)

    def test_csi_is_scored_the_same_as_in_a_recording(self):
        lines = [csi_line(i + 1, i * BIN_US, -30 - i % 2, csi=CHANGED_CSI if i % 2 else STEADY_CSI)
                 for i in range(21)]
        [window] = self.feed_all(LiveDetector(threshold_db=0.4, warmup_records=5), lines)
        offline = analyze([parse_record(line.rstrip(b"\n")) for line in lines], threshold_db=0.4)
        self.assertEqual(window, offline.windows[0])
        self.assertTrue(window.walking)

    def test_minority_format_after_warmup_is_left_out(self):
        lines = []
        for i in range(21):
            lines.append(csi_line(2 * i + 1, i * BIN_US, -30))
            lines.append(csi_line(2 * i + 2, i * BIN_US + 50_000, -60, sig_mode=0))
        [window] = self.feed_all(LiveDetector(threshold_db=0.5, warmup_records=5), lines[:-1])
        self.assertEqual(window.score_db, 0.0)

    def test_no_window_is_reported_before_warmup_ends(self):
        detector = LiveDetector(threshold_db=0.5, warmup_records=100)
        self.assertEqual(detector.feed(self.STREAM), [])


if __name__ == "__main__":
    unittest.main()
