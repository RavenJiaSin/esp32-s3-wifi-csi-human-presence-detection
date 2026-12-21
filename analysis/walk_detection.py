"""Detect walking from ESP32-S3 Router CSI recordings with the T07 RSSI method.

Each complete 2 s window of device time is split into twenty 100 ms bins.
The last RSSI of each bin is kept, and the window score is the mean absolute
difference between adjacent bins. A window scores only when all twenty bins
have data, and a score at or above the threshold counts as walking.
"""

import argparse
from collections import Counter
import csv
from dataclasses import asdict, dataclass
from hashlib import sha256
import json
from pathlib import Path
from statistics import median

from analysis.replay_csi import TIMESTAMP_MODULUS, packet_format, parse_record, replay

# RSSI is reported in whole dB, so a window score is a count of 1 dB changes
# over 19 steps. 0.4 dB means at least 8 changes (0.421 dB). Quiet rooms at both
# sites score 0–4 changes with isolated spikes of 7, while walking segments score
# 10 or more. A general default, not calibrated per site; T08 validates it.
DEFAULT_THRESHOLD_DB = 0.4
WINDOW_US = 2_000_000
BIN_US = 100_000
BINS_PER_WINDOW = WINDOW_US // BIN_US


@dataclass(frozen=True)
class Window:
    start_s: float
    filled_bins: int
    score_db: float | None
    walking: bool | None


class RssiWindows:
    """Group device-time RSSI samples into scored 2 s windows."""

    def __init__(self, threshold_db):
        self.threshold_db = threshold_db
        self.index = None
        self.bins = {}

    def push(self, time_us, rssi):
        index = time_us // WINDOW_US
        finished = []
        if self.index is None:
            self.index = index
        while self.index < index:
            finished.append(self._close())
            self.index += 1
        self.bins[time_us % WINDOW_US // BIN_US] = rssi
        return finished

    def finish(self):
        if self.index is None:
            return []
        window = self._close()
        self.index = None
        return [window]

    def _close(self):
        bins, self.bins = self.bins, {}
        start_s = self.index * WINDOW_US / 1e6
        if len(bins) < BINS_PER_WINDOW:
            return Window(start_s, len(bins), None, None)
        values = [bins[i] for i in range(BINS_PER_WINDOW)]
        score = sum(abs(b - a) for a, b in zip(values, values[1:])) / (BINS_PER_WINDOW - 1)
        return Window(start_s, len(bins), score, score >= self.threshold_db)


class DeviceClock:
    """Device time in microseconds since the first packet, as replay_csi counts it.

    A packet whose id does not increase, or whose timestamp steps backwards,
    gets None and does not advance the clock; the next step is measured from it.
    """

    def __init__(self):
        self.previous = None
        self.elapsed_us = 0

    def time_us(self, record):
        previous, self.previous = self.previous, record
        if previous is None:
            return 0
        delta = (record["local_timestamp"] - previous["local_timestamp"]) % TIMESTAMP_MODULUS
        if record["id"] <= previous["id"] or delta >= TIMESTAMP_MODULUS // 2:
            return None
        self.elapsed_us += delta
        return self.elapsed_us


@dataclass(frozen=True)
class Analysis:
    packet_format: tuple
    records_used: int
    windows: list
    complete_windows: int
    walking_windows: int
    segment_score_db: float | None
    segment_walking: bool | None


def analyze(records, threshold_db):
    """Score every 2 s window of one recording, using only its dominant packet format."""
    dominant = Counter(map(packet_format, records)).most_common(1)[0][0]
    clock = DeviceClock()
    windows = RssiWindows(threshold_db)
    finished = []
    used = 0
    for record in records:
        time_us = clock.time_us(record)
        if time_us is not None and packet_format(record) == dominant:
            used += 1
            finished += windows.push(time_us, record["rssi"])
    finished += windows.finish()

    scores = [w.score_db for w in finished if w.score_db is not None]
    segment = median(scores) if scores else None
    return Analysis(
        packet_format=dominant,
        records_used=used,
        windows=finished,
        complete_windows=len(scores),
        walking_windows=sum(1 for w in finished if w.walking),
        segment_score_db=segment,
        segment_walking=None if segment is None else segment >= threshold_db,
    )


class LiveDetector:
    """Score windows from raw serial bytes as they arrive.

    The dominant packet format is taken from the first warm-up records, which
    are then scored like the rest. A window is reported once a later packet
    shows that it has ended.
    """

    def __init__(self, threshold_db, warmup_records=100):
        self.warmup_records = warmup_records
        self.clock = DeviceClock()
        self.windows = RssiWindows(threshold_db)
        self.pending = b""
        self.warmup = []
        self.format = None

    def feed(self, chunk):
        *lines, self.pending = (self.pending + chunk).split(b"\n")
        finished = []
        for line in lines:
            if not line.startswith(b"CSI_DATA,"):
                continue
            try:
                record = parse_record(line.rstrip(b"\r"))
            except (ValueError, csv.Error, UnicodeError):
                continue
            sample = (self.clock.time_us(record), packet_format(record), record["rssi"])
            if self.format is None:
                self.warmup.append(sample)
                if len(self.warmup) < self.warmup_records:
                    continue
                self.format = Counter(f for _, f, _ in self.warmup).most_common(1)[0][0]
                samples, self.warmup = self.warmup, []
            else:
                samples = [sample]
            for time_us, packet, rssi in samples:
                if time_us is not None and packet == self.format:
                    finished += self.windows.push(time_us, rssi)
        return finished


def describe(window):
    span = f"{window.start_s:6.1f}–{window.start_s + WINDOW_US / 1e6:6.1f} 秒"
    if window.score_db is None:
        return f"{span}  資料不足（{window.filled_bins}/{BINS_PER_WINDOW} 格）"
    verdict = "走動" if window.walking else "未走動"
    return f"{span}  {window.score_db:6.3f} dB  {verdict}"


def load_records(raw_log, capture_metadata):
    raw = raw_log.read_bytes()
    metadata = json.loads(capture_metadata.read_text(encoding="utf-8-sig"))
    if sha256(raw).hexdigest() != metadata["sha256"] or len(raw) != metadata["bytes"]:
        raise SystemExit("原始檔與擷取資訊的雜湊或大小不符。")
    records = replay(raw)[0]
    if not records:
        raise SystemExit("錄製檔中沒有有效的 CSI。")
    return records, metadata


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("raw_log", type=Path)
    parser.add_argument("capture_metadata", type=Path)
    parser.add_argument("--threshold", type=float, default=DEFAULT_THRESHOLD_DB,
                        help=f"走動門檻（dB），預設 {DEFAULT_THRESHOLD_DB}")
    parser.add_argument("--output", type=Path, help="另存 walk-detection.json 的資料夾")
    args = parser.parse_args()

    records, metadata = load_records(args.raw_log, args.capture_metadata)
    result = analyze(records, args.threshold)
    for window in result.windows:
        print(describe(window))
    if result.segment_walking is None:
        verdict = "沒有完整視窗，無法判定"
    else:
        verdict = f"{result.segment_score_db:.3f} dB → {'走動段' if result.segment_walking else '未走動段'}"
    print(f"門檻 {args.threshold} dB｜完整視窗 {result.complete_windows}/{len(result.windows)}"
          f"｜走動視窗 {result.walking_windows}｜整段分數（中位數）{verdict}")

    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        summary = {"capture": metadata, "threshold_db": args.threshold, **asdict(result)}
        path = args.output / "walk-detection.json"
        path.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"判定結果：{path}")


if __name__ == "__main__":
    main()
