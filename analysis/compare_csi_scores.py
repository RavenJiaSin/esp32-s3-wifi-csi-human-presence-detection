"""Compare ways to score CSI on recordings that are known to be idle or walking.

Each way gets the same aligned 2 s windows as the detector. Record a few minutes
of each, then:

    python -m analysis.compare_csi_scores --idle idle1.log idle2.log --walk walk1.log

The thresholds are chosen on the same windows that they are judged by, so the
errors are optimistic. Check a new threshold on recordings from another time.
"""

import argparse
from pathlib import Path
from statistics import median

from analysis.replay_csi import replay
from analysis.walk_detection import WalkWindows, amplitude_change, score_records

JUMP_BINS = 5  # half a second, about how long the sudden CSI jumps last
SCORES = {
    "rssi": "RSSI 變化（dB）",
    "csi": "CSI 振幅變化（目前使用）",
    "csi_steady": "CSI 振幅變化，去掉最亂的 5 格",
    "csi_steps": "CSI 相鄰格變化的中位數",
}


def distance(a, b):
    return sum((x - y) ** 2 for x, y in zip(a, b)) ** 0.5


def steadiest_bins(bins):
    """amplitude_change without the bins farthest from the typical one, so a short jump does not count."""
    typical = [median(values) for values in zip(*bins)]
    return amplitude_change(sorted(bins, key=lambda b: distance(b, typical))[:-JUMP_BINS])


def median_step(bins):
    return median(distance(a, b) for a, b in zip(bins, bins[1:]))


class BinWindows(WalkWindows):
    """Also keeps the CSI bins of every scored window."""

    def __init__(self):
        super().__init__(threshold_db=0)
        self.bins_seen = []

    def csi_score(self, bins):
        self.bins_seen.append(bins)
        return super().csi_score(bins)


def scored_windows(records):
    """One dict per complete window, with a value for every one of SCORES."""
    windows = BinWindows()
    _, _, finished = score_records(records, windows)
    complete = [w for w in finished if w.score_db is not None]
    return [{"rssi": w.score_db, "csi": w.csi_score, "csi_steady": steadiest_bins(bins),
             "csi_steps": median_step(bins)}
            for w, bins in zip(complete, windows.bins_seen, strict=True)]


def separation(idle, walk):
    """How often a walking window scores higher than an idle one (AUC): 1 is perfect, 0.5 a guess."""
    return sum((w > i) + (w == i) / 2 for w in walk for i in idle) / (len(walk) * len(idle))


def best_cut(idle, walk, max_alarms):
    """The threshold that misses the least walking within the allowed share of false alarms.

    Returns (threshold, missed share, false alarm share).
    """
    values = sorted({*idle, *walk})
    cuts = [(a + b) / 2 for a, b in zip(values, values[1:])] + [values[-1] + 1e-9]
    for cut in cuts:
        alarms = sum(v >= cut for v in idle) / len(idle)
        if alarms <= max_alarms:
            return cut, sum(v < cut for v in walk) / len(walk), alarms


def load(paths):
    windows = []
    for path in paths:
        records = replay(path.read_bytes())[0]
        if not records:
            raise SystemExit(f"{path} 沒有有效的 CSI。")
        windows += scored_windows(records)
    if not windows:
        raise SystemExit("錄製太短，沒有完整的 2 秒視窗。")
    return windows


def main(arguments=None):
    parser = argparse.ArgumentParser(description="用標記過的錄製檔比較 CSI 算法")
    parser.add_argument("--idle", type=Path, nargs="+", required=True, help="沒人走動的錄製檔（.log）")
    parser.add_argument("--walk", type=Path, nargs="+", required=True, help="全程有人走動的錄製檔（.log）")
    parser.add_argument("--max-alarms", type=float, default=0.05, help="可接受的誤報比例，預設 0.05")
    args = parser.parse_args(arguments)

    idle, walk = load(args.idle), load(args.walk)
    print(f"沒人走動 {len(idle)} 個視窗，有人走動 {len(walk)} 個視窗")
    print(f"區分能力：1 是完全分開，0.5 等於亂猜。門檻：誤報不超過 {args.max_alarms:.0%} 時漏掉最少的值。")
    for key, label in SCORES.items():
        quiet, moving = [w[key] for w in idle], [w[key] for w in walk]
        cut, missed, alarms = best_cut(quiet, moving, args.max_alarms)
        shown = f"{cut:.3f} dB" if key == "rssi" else f"{cut:.2%}"
        print(f"區分能力 {separation(quiet, moving):.2f}  漏掉 {missed:4.0%}  誤報 {alarms:4.0%}  門檻 {shown:>9}  {label}")


if __name__ == "__main__":
    main()
