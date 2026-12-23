"""Detect walking from ESP32-S3 Router CSI recordings with RSSI and CSI together.

Each complete 2 s window of device time is split into twenty 100 ms bins and
gets two scores:

RSSI  The last RSSI of each bin is kept; the score is the mean absolute
      difference between adjacent bins, in dB.
CSI   The amplitude of every subcarrier, relative to the whole packet, which takes
      out power and phase. It is averaged over each bin; the score is how far
      those averages move over the window: the square root of the variances
      over the bins, added up over the subcarriers.

Up to four bins may be empty; they are left out of both scores. A score at or
above its threshold counts, and the mode says whether walking needs both signals
(the default), either one, RSSI alone (the original T07 method) or CSI alone.
"""

import argparse
from collections import Counter
import csv
from dataclasses import asdict, dataclass
from hashlib import sha256
import json
from math import sqrt
from pathlib import Path
from statistics import median

from analysis.replay_csi import TIMESTAMP_MODULUS, packet_format, parse_record, replay

# RSSI is reported in whole dB, so a window score is a count of 1 dB changes
# over 19 steps. 0.4 dB means at least 8 changes (0.421 dB). Quiet rooms at both
# sites score 0–4 changes with isolated spikes of 7, while walking segments score
# 10 or more. A general default, not calibrated per site; T08 validates it.
DEFAULT_THRESHOLD_DB = 0.4
# Provisional. In recordings of 2026-12-23 without labels, windows with a steady RSSI had
# a median of 0.016 and windows with a moving RSSI 0.032, with much overlap. Calibrate it
# at each site. Not comparable with the CSI scores before that day, which measured the
# distance between adjacent packets.
DEFAULT_CSI_THRESHOLD = 0.025
MODES = ("both", "either", "rssi", "csi")
DEFAULT_MODE = "both"
# The LLTF part of the CSI, without the first word, which the hardware may mark invalid.
CSI_VALUES = slice(4, 128)
WINDOW_US = 2_000_000
BIN_US = 100_000
BINS_PER_WINDOW = WINDOW_US // BIN_US
MIN_BINS = 16  # A short stall in the Wi-Fi traffic must not throw the whole window away.


def csi_amplitudes(data):
    """The amplitude of every subcarrier, scaled so that their squares add up to 1.

    That takes out the transmit power and the phase. None when the CSI carries no energy.
    """
    values = data[CSI_VALUES]
    powers = [values[i] ** 2 + values[i + 1] ** 2 for i in range(0, len(values) - 1, 2)]
    energy = sum(powers)
    return [sqrt(power / energy) for power in powers] if energy else None


def amplitude_change(bins):
    """How far the amplitudes move over a window: 0 when the channel stays as it is.

    bins holds the average amplitudes of each bin. The variances of the subcarriers over
    the bins add up, so 0.02 means that the channel moves by 2 % of its size.
    """
    variance = 0.0
    for values in zip(*bins):
        mean = sum(values) / len(values)
        variance += sum((v - mean) ** 2 for v in values) / len(values)
    return sqrt(variance)


@dataclass(frozen=True)
class Window:
    start_s: float
    filled_bins: int
    score_db: float | None = None
    csi_score: float | None = None
    rssi_over: bool | None = None
    csi_over: bool | None = None
    walking: bool | None = None


def combine(mode, rssi_over, csi_over):
    if mode == "both":
        return rssi_over and csi_over
    if mode == "either":
        return rssi_over or csi_over
    return csi_over if mode == "csi" else rssi_over


class WalkWindows:
    """Group device-time RSSI and CSI amplitudes into scored 2 s windows."""

    def __init__(self, threshold_db, csi_threshold=DEFAULT_CSI_THRESHOLD, mode=DEFAULT_MODE):
        if mode not in MODES:
            raise ValueError(f"unknown mode {mode!r}")
        self.threshold_db = threshold_db
        self.csi_threshold = csi_threshold
        self.mode = mode
        self.index = None
        self.bins = {}
        self.amplitudes = {}  # bin: (number of packets, sum of their amplitudes)

    def push(self, time_us, rssi, amplitudes):
        """Add one packet, with its csi_amplitudes."""
        index = time_us // WINDOW_US
        finished = []
        if self.index is None:
            self.index = index
        while self.index < index:
            finished.append(self._close())
            self.index += 1
        bin_index = time_us % WINDOW_US // BIN_US
        self.bins[bin_index] = rssi
        count, total = self.amplitudes.get(bin_index, (0, [0.0] * len(amplitudes)))
        self.amplitudes[bin_index] = count + 1, [a + b for a, b in zip(total, amplitudes)]
        return finished

    def finish(self):
        if self.index is None:
            return []
        window = self._close()
        self.index = None
        return [window]

    def csi_score(self, bins):
        return amplitude_change(bins)

    def _close(self):
        bins, self.bins = self.bins, {}
        amplitudes, self.amplitudes = self.amplitudes, {}
        start_s = self.index * WINDOW_US / 1e6
        if len(bins) < MIN_BINS:
            return Window(start_s, len(bins))
        # Only bins right after one another are compared, so a gap adds no change of its own.
        steps = [abs(bins[i] - bins[i - 1]) for i in bins if i - 1 in bins]
        score = sum(steps) / len(steps)
        csi_score = self.csi_score([[a / count for a in total] for count, total in amplitudes.values()])
        rssi_over = score >= self.threshold_db
        csi_over = csi_score >= self.csi_threshold
        return Window(start_s, len(bins), score, csi_score, rssi_over, csi_over,
                      combine(self.mode, rssi_over, csi_over))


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


class PacketScorer:
    """Feed the packets of one format into windows."""

    def __init__(self, packet_format, windows):
        self.format = packet_format
        self.windows = windows
        self.used = 0

    def push(self, time_us, packet, rssi, amplitudes):
        if time_us is None or packet != self.format or amplitudes is None:
            return []
        self.used += 1
        return self.windows.push(time_us, rssi, amplitudes)


@dataclass(frozen=True)
class Analysis:
    packet_format: tuple
    records_used: int
    windows: list
    complete_windows: int
    walking_windows: int
    segment_score_db: float | None
    segment_csi_score: float | None
    segment_walking: bool | None


def score_records(records, windows):
    """Feed one recording into windows, using only its dominant packet format.

    Returns the format, the number of packets used and the finished windows.
    """
    dominant = Counter(map(packet_format, records)).most_common(1)[0][0]
    clock = DeviceClock()
    scorer = PacketScorer(dominant, windows)
    finished = []
    for record in records:
        finished += scorer.push(clock.time_us(record), packet_format(record), record["rssi"],
                                csi_amplitudes(record["data"]))
    return dominant, scorer.used, finished + windows.finish()


def analyze(records, threshold_db, csi_threshold=DEFAULT_CSI_THRESHOLD, mode=DEFAULT_MODE):
    """Score every 2 s window of one recording, using only its dominant packet format."""
    dominant, used, finished = score_records(records, WalkWindows(threshold_db, csi_threshold, mode))
    complete = [w for w in finished if w.score_db is not None]
    score_db = median(w.score_db for w in complete) if complete else None
    csi_score = median(w.csi_score for w in complete) if complete else None
    return Analysis(
        packet_format=dominant,
        records_used=used,
        windows=finished,
        complete_windows=len(complete),
        walking_windows=sum(1 for w in finished if w.walking),
        segment_score_db=score_db,
        segment_csi_score=csi_score,
        segment_walking=(combine(mode, score_db >= threshold_db, csi_score >= csi_threshold)
                         if complete else None),
    )


class LiveDetector:
    """Score windows from raw serial bytes as they arrive.

    The dominant packet format is taken from the first warm-up records, which
    are then scored like the rest. A window is reported once a later packet
    shows that it has ended.
    """

    def __init__(self, threshold_db, warmup_records=100, csi_threshold=DEFAULT_CSI_THRESHOLD,
                 mode=DEFAULT_MODE):
        self.warmup_records = warmup_records
        self.clock = DeviceClock()
        self.windows = WalkWindows(threshold_db, csi_threshold, mode)
        self.pending = b""
        self.warmup = []
        self.scorer = None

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
            sample = (self.clock.time_us(record), packet_format(record), record["rssi"],
                      csi_amplitudes(record["data"]))
            if self.scorer is None:
                self.warmup.append(sample)
                if len(self.warmup) < self.warmup_records:
                    continue
                dominant = Counter(sample[1] for sample in self.warmup).most_common(1)[0][0]
                self.scorer = PacketScorer(dominant, self.windows)
                samples, self.warmup = self.warmup, []
            else:
                samples = [sample]
            for sample in samples:
                finished += self.scorer.push(*sample)
        return finished


def verdict_text(score_db, csi_score, rssi_over, csi_over):
    """Both scores and whether each reached its threshold. CSI is shown in percent.

    Only characters that cp950 can encode, so the output can be redirected on Windows.
    """
    return (f"RSSI {score_db:6.3f} dB {'達標' if rssi_over else '未達'}"
            f"  CSI {csi_score * 100:5.2f}% {'達標' if csi_over else '未達'}")


def describe(window):
    span = f"{window.start_s:6.1f}–{window.start_s + WINDOW_US / 1e6:6.1f} 秒"
    if window.score_db is None:
        return f"{span}  資料不足（{window.filled_bins}/{BINS_PER_WINDOW} 格）"
    scores = verdict_text(window.score_db, window.csi_score, window.rssi_over, window.csi_over)
    return f"{span}  {scores}  {'走動' if window.walking else '未走動'}"


MODE_TEXT = {"both": "RSSI 和 CSI 都達門檻", "either": "RSSI 或 CSI 達門檻", "rssi": "只看 RSSI", "csi": "只看 CSI"}


def describe_rule(threshold_db, csi_threshold, mode):
    note = "（暫定值）" if csi_threshold == DEFAULT_CSI_THRESHOLD else ""
    return f"{MODE_TEXT[mode]}｜門檻 RSSI {threshold_db} dB、CSI {csi_threshold * 100:g}%{note}"


def add_rule_arguments(parser):
    parser.add_argument("--threshold", type=float, default=DEFAULT_THRESHOLD_DB,
                        help=f"RSSI 走動門檻（dB），預設 {DEFAULT_THRESHOLD_DB}")
    parser.add_argument("--csi-threshold", type=float, default=DEFAULT_CSI_THRESHOLD,
                        help=f"CSI 走動門檻，0.01 代表 1%%，預設 {DEFAULT_CSI_THRESHOLD}（尚未校準）")
    parser.add_argument("--mode", choices=MODES, default=DEFAULT_MODE,
                        help="both：兩者都達門檻（預設）；either：任一達門檻；rssi：只看 RSSI；csi：只看 CSI")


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
    add_rule_arguments(parser)
    parser.add_argument("--output", type=Path, help="另存 walk-detection.json 的資料夾")
    args = parser.parse_args()

    records, metadata = load_records(args.raw_log, args.capture_metadata)
    result = analyze(records, args.threshold, args.csi_threshold, args.mode)
    for window in result.windows:
        print(describe(window))
    print(describe_rule(args.threshold, args.csi_threshold, args.mode))
    if result.segment_walking is None:
        verdict = "沒有完整視窗，無法判定"
    else:
        scores = verdict_text(result.segment_score_db, result.segment_csi_score,
                              result.segment_score_db >= args.threshold,
                              result.segment_csi_score >= args.csi_threshold)
        verdict = f"{scores} → {'走動段' if result.segment_walking else '未走動段'}"
    print(f"完整視窗 {result.complete_windows}/{len(result.windows)}｜走動視窗 {result.walking_windows}"
          f"｜整段分數（中位數）{verdict}")

    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        summary = {"capture": metadata, "threshold_db": args.threshold,
                   "csi_threshold": args.csi_threshold, "mode": args.mode, **asdict(result)}
        path = args.output / "walk-detection.json"
        path.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"判定結果：{path}")


if __name__ == "__main__":
    main()
