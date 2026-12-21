from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from analysis.replay_csi import parse_record
from analysis.walk_detection import DEFAULT_THRESHOLD_DB, DeviceClock, LiveDetector, RssiWindows, analyze

BIN_US = 100_000


def csi_line(packet_id, timestamp, rssi, sig_mode=1, bandwidth=1):
    """One firmware CSI_DATA line in the 25-column ESP32-S3 format."""
    data = ",".join(["3", "-4"] * 64)
    return (f"CSI_DATA,{packet_id},aa:bb:cc:dd:ee:ff,{rssi},11,{sig_mode},7,{bandwidth},1,1,0,1,0,1,"
            f"-94,0,3,1,{timestamp},0,83,1,128,0,\"[{data}]\"\n").encode("ascii")


def record(packet_id, timestamp, rssi=-30, **format_fields):
    return parse_record(csi_line(packet_id, timestamp, rssi, **format_fields).rstrip(b"\n"))


def push_bins(windows, rssi_by_bin, offset_us=0):
    """Push one packet in the middle of each 100 ms bin; return finished windows."""
    finished = []
    for index, rssi in enumerate(rssi_by_bin):
        if rssi is not None:
            finished += windows.push(offset_us + index * BIN_US + 50_000, rssi)
    return finished


class WindowScoreTest(unittest.TestCase):
    def test_alternating_rssi_scores_one_db_and_is_walking(self):
        windows = RssiWindows(threshold_db=0.5)
        push_bins(windows, [-30, -31] * 10)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 1.0)
        self.assertTrue(window.walking)

    def test_constant_rssi_scores_zero_and_is_not_walking(self):
        windows = RssiWindows(threshold_db=0.5)
        push_bins(windows, [-30] * 20)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 0.0)
        self.assertFalse(window.walking)

    def test_score_equal_to_threshold_counts_as_walking(self):
        windows = RssiWindows(threshold_db=1 / 19)
        push_bins(windows, [-30] * 10 + [-31] * 10)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 1 / 19)
        self.assertTrue(window.walking)

    def test_default_threshold_needs_eight_one_db_changes(self):
        # Seven 1 dB changes (0.368 dB) appear as isolated spikes in quiet rooms.
        quiet = RssiWindows(threshold_db=DEFAULT_THRESHOLD_DB)
        push_bins(quiet, [-30, -31] * 4 + [-31] * 12)
        moving = RssiWindows(threshold_db=DEFAULT_THRESHOLD_DB)
        push_bins(moving, [-30, -31] * 4 + [-30] * 12)
        self.assertFalse(quiet.finish()[0].walking)
        self.assertTrue(moving.finish()[0].walking)

    def test_last_packet_in_each_bin_is_used(self):
        windows = RssiWindows(threshold_db=0.5)
        windows.push(0, -40)
        push_bins(windows, [-30] * 20)
        [window] = windows.finish()
        self.assertEqual(window.score_db, 0.0)

    def test_window_with_an_empty_bin_is_not_scored(self):
        windows = RssiWindows(threshold_db=0.5)
        push_bins(windows, [-30] * 5 + [None] + [-30] * 14)
        [window] = windows.finish()
        self.assertEqual(window.filled_bins, 19)
        self.assertIsNone(window.score_db)
        self.assertIsNone(window.walking)

    def test_windows_are_emitted_in_order_with_empty_gap_windows(self):
        windows = RssiWindows(threshold_db=0.5)
        push_bins(windows, [-30] * 20)
        finished = windows.push(4_050_000, -30)
        self.assertEqual([w.start_s for w in finished], [0.0, 2.0])
        self.assertEqual([w.filled_bins for w in finished], [20, 0])
        [last] = windows.finish()
        self.assertEqual((last.start_s, last.filled_bins), (4.0, 1))

    def test_finish_without_packets_returns_nothing(self):
        self.assertEqual(RssiWindows(threshold_db=0.5).finish(), [])


class DeviceClockTest(unittest.TestCase):
    def test_time_starts_at_zero_and_follows_device_timestamps(self):
        clock = DeviceClock()
        self.assertEqual(clock.time_us(record(7, 1_000_000)), 0)
        self.assertEqual(clock.time_us(record(8, 1_010_000)), 10_000)

    def test_timestamp_counter_wrap_keeps_time_increasing(self):
        clock = DeviceClock()
        clock.time_us(record(1, 2**32 - 5_000))
        self.assertEqual(clock.time_us(record(2, 5_000)), 10_000)

    def test_repeated_id_is_excluded_and_next_step_starts_from_it(self):
        clock = DeviceClock()
        clock.time_us(record(1, 0))
        clock.time_us(record(2, 10_000))
        self.assertIsNone(clock.time_us(record(2, 20_000)))
        self.assertEqual(clock.time_us(record(3, 30_000)), 20_000)

    def test_backward_timestamp_is_excluded(self):
        clock = DeviceClock()
        clock.time_us(record(1, 50_000))
        self.assertIsNone(clock.time_us(record(2, 40_000)))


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
        result = analyze(records, threshold_db=0.75)
        self.assertEqual(result.complete_windows, 3)
        self.assertEqual(result.walking_windows, 2)
        self.assertEqual(result.segment_score_db, 1.0)
        self.assertTrue(result.segment_walking)

    def test_no_complete_window_gives_no_segment_verdict(self):
        result = analyze(one_window(1, 0, [-30] * 10), threshold_db=0.5)
        self.assertIsNone(result.segment_score_db)
        self.assertIsNone(result.segment_walking)


def window_lines(first_id, first_time_us, rssi_by_bin):
    return b"".join(csi_line(first_id + i, first_time_us + i * BIN_US, rssi)
                    for i, rssi in enumerate(rssi_by_bin))


class OfflineCommandTest(unittest.TestCase):
    def run_command(self, directory, raw, metadata_changes=None):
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
             "--threshold", "0.5", "--output", str(output)],
            capture_output=True, text=True, encoding="utf-8", env={**os.environ, "PYTHONUTF8": "1"})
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
        [window] = self.feed_all(LiveDetector(threshold_db=0.5, warmup_records=5), chunks)
        self.assertEqual((window.start_s, window.score_db, window.walking), (0.0, 1.0, True))

    def test_log_lines_and_broken_csi_lines_are_skipped(self):
        lines = self.STREAM.splitlines(keepends=True)
        noisy = lines[:3] + [b"I (7306) example_connect: Got IPv4 event\n", b"CSI_DATA,12,broken\n"] + lines[3:]
        [window] = self.feed_all(LiveDetector(threshold_db=0.5, warmup_records=5), noisy)
        self.assertEqual(window.score_db, 1.0)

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
