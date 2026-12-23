"""Check whether web-page polling changes the board's walk sensing.

Run with nobody moving in the room. The test reads the board's USB CSI output
through four phases and scores every 2 s window with the board's own mode and
thresholds (analysis.walk_detection):

  A1  no HTTP traffic
  B   one client polling /api/status every second, like one open web page
  C   five clients polling every second, five times the page load
  A2  no HTTP traffic again, to show drift over the test

If B and C score like A1 and A2, the page does not disturb sensing.
"""

import argparse
from collections import Counter
from datetime import datetime
import json
from pathlib import Path
from statistics import mean, median
import threading
from time import monotonic, sleep
import urllib.request

from analysis.walk_detection import (DEFAULT_CSI_THRESHOLD, DEFAULT_THRESHOLD_DB, LiveDetector, describe_rule,
                                     verdict_text)
from recording.cli import CONFIG_PATH, open_port, read_chunk, read_config, wait_for_csi

ROOT = Path(__file__).resolve().parents[1]
PHASES = (("A1", "無網頁流量", 0), ("B", "1 個網頁（每秒輪詢）", 1),
          ("C", "5 個網頁（5 倍負載）", 5), ("A2", "無網頁流量（再一次）", 0))


class Poller(threading.Thread):
    """Fetch /api/status once a second, as the monitoring page does."""

    def __init__(self, base_url, stop, load_page):
        super().__init__(daemon=True)
        self.base_url, self.stop, self.load_page = base_url, stop, load_page
        self.ok = self.failed = 0
        self.latencies = []

    def fetch(self, path):
        started = monotonic()
        try:
            with urllib.request.urlopen(self.base_url + path, timeout=3) as response:
                response.read()
            self.ok += 1
            self.latencies.append(monotonic() - started)
        except OSError:
            self.failed += 1

    def run(self):
        if self.load_page:
            self.fetch("/")
        next_at = monotonic()
        while not self.stop.is_set():
            self.fetch("/api/status")
            next_at += 1
            self.stop.wait(max(0, next_at - monotonic()))


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(fraction * len(ordered)))]


def run_phase(port, name, clients, seconds, base_url, rule, raw_path):
    stop = threading.Event()
    pollers = [Poller(base_url, stop, load_page=(i == 0)) for i in range(clients)]
    for poller in pollers:
        poller.start()
    detector = LiveDetector(**rule)
    windows, lines, tail = [], 0, b""
    rssi = Counter()
    port.reset_input_buffer()
    deadline = monotonic() + seconds
    with raw_path.open("wb") as raw:
        while monotonic() < deadline:
            chunk = read_chunk(port)
            raw.write(chunk)
            # Serial chunks are small, so a marker can be split across two reads;
            # 8 carried bytes complete it without counting any marker twice.
            joined = tail + chunk
            lines += joined.count(b"CSI_DATA,")
            tail = joined[-8:]
            for window in detector.feed(chunk):
                windows.append(window)
                if window.score_db is None:
                    text = f"資料不足 {window.filled_bins}/20"
                else:
                    text = verdict_text(window.score_db, window.csi_score, window.rssi_over,
                                        window.csi_over) + ("  ← 判成走動" if window.walking else "")
                left = deadline - monotonic()
                print(f"  [{name}] 剩 {left:5.0f} 秒｜{text}", flush=True)
    stop.set()
    for line in raw_path.read_bytes().split(b"\n"):
        if line.startswith(b"CSI_DATA,"):
            fields = line.split(b",", 4)
            if len(fields) > 3 and fields[3].lstrip(b"-").isdigit():
                rssi[int(fields[3])] += 1
    for poller in pollers:
        poller.join(timeout=5)

    # The first window can straddle the phase start, so it is left out.
    windows = windows[1:]
    scores = [w.score_db for w in windows if w.score_db is not None]
    csi_scores = [w.csi_score for w in windows if w.csi_score is not None]
    latencies = [t for p in pollers for t in p.latencies]
    return {
        "phase": name,
        "clients": clients,
        "seconds": seconds,
        "csi_per_s": round(lines / seconds, 1),
        "complete_windows": len(scores),
        "incomplete_windows": len(windows) - len(scores),
        "walking_windows": sum(1 for w in windows if w.walking),
        "score_mean": round(mean(scores), 3) if scores else None,
        "score_median": round(median(scores), 3) if scores else None,
        "score_p95": round(percentile(scores, 0.95), 3) if scores else None,
        "score_max": round(max(scores), 3) if scores else None,
        "csi_score_median": round(median(csi_scores), 6) if csi_scores else None,
        "http_ok": sum(p.ok for p in pollers),
        "http_failed": sum(p.failed for p in pollers),
        "http_ms_median": round(median(latencies) * 1000) if latencies else None,
        "rssi_values": dict(sorted(rssi.items())),
        "scores": [round(s, 4) for s in scores],
        "csi_scores": [round(s, 6) for s in csi_scores],
    }


def board_status(base_url):
    with urllib.request.urlopen(base_url + "/api/status", timeout=5) as response:
        return json.loads(response.read())


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host", default="csi-walk.local", help="板子的 IP 或主機名稱")
    parser.add_argument("--seconds", type=int, default=120, help="每個階段的秒數")
    parser.add_argument("--delay", type=int, default=60, help="開始前的倒數秒數，讓人離開房間")
    args = parser.parse_args()

    port_name, _ = read_config(CONFIG_PATH)
    status = board_status(f"http://{args.host}")
    base_url = f"http://{status['wifi']['ip']}"
    settings = status["settings"]
    # Firmware from before the CSI score reports neither a mode nor a CSI threshold.
    rule = {"threshold_db": settings.get("threshold_db", DEFAULT_THRESHOLD_DB),
            "csi_threshold": settings.get("csi_threshold", DEFAULT_CSI_THRESHOLD),
            "mode": settings.get("mode", "rssi")}
    print(describe_rule(**rule))
    print(f"板子 {base_url}，頻道 {status['wifi']['channel']}，AP RSSI {status['wifi']['ap_rssi']} dBm")

    out_dir = ROOT / "captures" / f"web-load-{datetime.now():%Y%m%d-%H%M%S}"
    out_dir.mkdir(parents=True)
    results = []
    with open_port(port_name) as port:
        port.reset_input_buffer()
        wait_for_csi(port)
        for remaining in range(args.delay, 0, -1):
            if remaining % 10 == 0 or remaining <= 5:
                print(f"{remaining} 秒後開始，請離開房間，手機熱點不要動。", flush=True)
            sleep(1)
        for name, label, clients in PHASES:
            print(f"\n=== {name}：{label}，{args.seconds} 秒 ===", flush=True)
            results.append(run_phase(port, name, clients, args.seconds, base_url,
                                     rule, out_dir / f"csi-serial-{name}.log"))
    dropped = board_status(base_url)["sensing"]["dropped"]

    print("\n階段  網頁數  CSI/秒  完整窗  不足窗  誤判窗  分數中位  P95    最大    HTTP 成功/失敗  延遲中位")
    for r in results:
        print(f"{r['phase']:<4}  {r['clients']:>6}  {r['csi_per_s']:>6}  {r['complete_windows']:>6}  "
              f"{r['incomplete_windows']:>6}  {r['walking_windows']:>6}  {r['score_median']!s:>8}  "
              f"{r['score_p95']!s:>5}  {r['score_max']!s:>5}  {r['http_ok']:>7}/{r['http_failed']:<6}  "
              f"{r['http_ms_median']!s:>5} ms")
    print(f"板子累計丟棄 CSI：{dropped}")
    summary = {"board": status["wifi"], **rule,
               "dropped_after": dropped, "phases": results}
    (out_dir / "web-load-test.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"結果已存到 {out_dir}")


if __name__ == "__main__":
    main()
