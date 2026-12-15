"""Replay an ESP32-S3 Router CSI recording and plot its amplitude."""

import argparse
from collections import Counter
import csv
from hashlib import sha256
import json
from pathlib import Path
import re

COLUMNS = (
    "type id mac rssi rate sig_mode mcs bandwidth smoothing not_sounding "
    "aggregation stbc fec_coding sgi noise_floor ampdu_cnt channel "
    "secondary_channel local_timestamp ant sig_len rx_format len first_word data"
).split()
MAC_ADDRESS = re.compile(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}")
TIMESTAMP_MODULUS = 2**32
PAIR_INDICES = (8, 20, 44)


def parse_record(line):
    values = next(csv.reader([line.decode("ascii")], strict=True))
    if len(values) != len(COLUMNS):
        raise ValueError("column_count")
    record = dict(zip(COLUMNS, values))
    if record["type"] != "CSI_DATA" or not MAC_ADDRESS.fullmatch(record["mac"]):
        raise ValueError("record_type_or_mac")
    try:
        for column in COLUMNS:
            if column not in ("type", "mac", "data"):
                record[column] = int(record[column])
        samples = json.loads(record["data"])
    except (ValueError, TypeError) as exc:
        raise ValueError("invalid_metadata_or_array") from exc
    length = record["len"]
    if not isinstance(samples, list) or length <= 0 or length % 2 or len(samples) != length:
        raise ValueError("array_length")
    if any(type(value) is not int or not -128 <= value <= 127 for value in samples):
        raise ValueError("value_outside_int8")
    if (record["id"] < 0 or not 1 <= record["channel"] <= 14
            or record["first_word"] not in (0, 1)
            or not -(2**31) <= record["local_timestamp"] < TIMESTAMP_MODULUS):
        raise ValueError("invalid_packet_metadata")
    record["data"] = samples
    record["local_timestamp"] %= TIMESTAMP_MODULUS
    return record


def replay(raw):
    records, failures = [], Counter()
    lines = raw.split(b"\n")
    trailing = bool(lines.pop())
    leading = bool(lines and lines[0] and not lines[0].startswith(b"CSI_DATA"))
    non_csi_lines = 0
    for line in lines[int(leading):]:
        if not line.startswith(b"CSI_DATA"):
            non_csi_lines += 1
            continue
        try:
            records.append(parse_record(line.rstrip(b"\r")))
        except UnicodeError:
            failures["invalid_ascii"] += 1
        except csv.Error:
            failures["invalid_csv"] += 1
        except ValueError as exc:
            failures[str(exc)] += 1
    return records, failures, non_csi_lines, int(leading), int(trailing)


def packet_timeline(records):
    stats = Counter()
    time_us = 0
    times = [time_us]
    max_interval = None
    for previous, current in zip(records, records[1:]):
        sequence_step = current["id"] - previous["id"]
        if sequence_step > 1:
            stats["sequence_gap_events"] += 1
            stats["missing_sequence_ids"] += sequence_step - 1
        if sequence_step <= 0:
            stats["sequence_nonincreasing_events"] += 1
        delta = (current["local_timestamp"] - previous["local_timestamp"]) % TIMESTAMP_MODULUS
        if sequence_step <= 0 or delta >= TIMESTAMP_MODULUS // 2:
            stats["excluded_timestamp_transitions"] += 1
            times.append(None)
            continue
        time_us += delta
        times.append(time_us)
        if max_interval is None or delta > max_interval["microseconds"]:
            max_interval = {"microseconds": delta, "after_id": previous["id"], "before_id": current["id"]}
    return times, max_interval, stats


def packet_format(record):
    return tuple(record[k] for k in ("channel", "secondary_channel", "sig_mode", "bandwidth", "len"))


def draw_amplitudes(path, records, times, dominant_format):
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    import numpy as np

    selected = [(time, record) for time, record in zip(times, records)
                if time is not None and packet_format(record) == dominant_format]
    indices = [index for index in PAIR_INDICES if index < dominant_format[-1] // 2]
    if not indices:
        raise ValueError("no configured I/Q pairs in the dominant format")
    seconds = np.array([time for time, _ in selected]) / 1e6
    iq = np.asarray([record["data"] for _, record in selected], dtype=float).reshape(len(selected), -1, 2)
    amplitudes = np.hypot(iq[:, :, 0], iq[:, :, 1])

    fig, axes = plt.subplots(len(indices), 1, figsize=(11, 6.3), sharex=True, squeeze=False)
    fig.subplots_adjust(left=0.10, right=0.97, bottom=0.15, top=0.82, hspace=0.18)
    fig.text(0.10, 0.94, "Wi-Fi CSI amplitude over time", fontsize=23, weight="bold", color="#14283a")
    fig.text(0.10, 0.88, f"ESP32-S3 · Channel {dominant_format[0]} · {len(selected):,} packets of the same format",
             fontsize=11, color="#506779")
    colors = ("#126b79", "#a95020", "#405eac")
    for axis, index, color in zip(axes[:, 0], indices, colors):
        axis.plot(seconds, amplitudes[:, index], color=color, lw=0.65, alpha=0.9)
        axis.set_ylabel(f"I/Q pair {index}", color=color, fontsize=10)
        axis.grid(alpha=0.16)
        axis.spines[["top", "right"]].set_visible(False)
        axis.tick_params(labelsize=9, colors="#253e50")
        axis.margins(x=0)
    axes[-1, 0].set_xlabel("Time since first packet (s)")
    fig.text(0.10, 0.047, "Amplitude = sqrt(I² + Q²), in CSI units. I/Q pair indices are zero-based.",
             color="#506779", fontsize=9)
    fig.savefig(path, dpi=170)
    plt.close(fig)
    return len(selected), indices


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw_log", type=Path)
    parser.add_argument("capture_metadata", type=Path)
    parser.add_argument("output_directory", type=Path)
    args = parser.parse_args()

    raw = args.raw_log.read_bytes()
    metadata = json.loads(args.capture_metadata.read_text(encoding="utf-8-sig"))
    if sha256(raw).hexdigest() != metadata["sha256"] or len(raw) != metadata["bytes"]:
        raise SystemExit("Raw capture does not match the recorded hash or byte count.")
    records, failures, other_lines, leading, trailing = replay(raw)
    if not records:
        raise SystemExit(f"No valid CSI records. Parse failures: {dict(failures)}.")
    times, max_interval, timing_stats = packet_timeline(records)
    packet_count = len(records)
    failed_count = sum(failures.values())
    capture_seconds = metadata["capture_seconds"]
    by_second = Counter(time // 1_000_000 for time in times if time is not None)
    dominant_format = Counter(map(packet_format, records)).most_common(1)[0][0]

    args.output_directory.mkdir(parents=True, exist_ok=True)
    plotted, pair_indices = draw_amplitudes(args.output_directory / "csi-amplitude.png", records, times, dominant_format)
    stats = {
        "capture": metadata,
        "valid_records": packet_count,
        "parse_failures": failed_count,
        "parse_failures_by_reason": dict(failures),
        "parse_success_percent": 100 * packet_count / (packet_count + failed_count),
        "valid_records_per_capture_second": packet_count / capture_seconds,
        "maximum_device_interval": max_interval,
        "missing_sequence_ids": timing_stats["missing_sequence_ids"],
        "sequence_gap_events": timing_stats["sequence_gap_events"],
        "sequence_nonincreasing_events": timing_stats["sequence_nonincreasing_events"],
        "excluded_timestamp_transitions": timing_stats["excluded_timestamp_transitions"],
        "first_sequence_id": records[0]["id"],
        "last_sequence_id": records[-1]["id"],
        "csi_array_lengths": dict(Counter(record["len"] for record in records)),
        "records_with_first_word_invalid": sum(record["first_word"] for record in records),
        "valid_records_per_device_second": [by_second[second] for second in range(max(by_second) + 1)],
        "potential_leading_fragment": leading,
        "unterminated_trailing_fragment": trailing,
        "other_complete_lines": other_lines,
        "plot": {"records": plotted, "pair_indices": pair_indices, "channel": dominant_format[0]},
    }
    result = json.dumps(stats, indent=2) + "\n"
    (args.output_directory / "csi-replay-summary.json").write_text(result, encoding="utf-8")
    print(json.dumps({key: value for key, value in stats.items() if key != "valid_records_per_device_second"}, indent=2))


if __name__ == "__main__":
    main()
