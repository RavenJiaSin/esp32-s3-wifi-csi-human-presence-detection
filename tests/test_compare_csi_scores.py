from contextlib import redirect_stdout
import io
from pathlib import Path
import random
from tempfile import TemporaryDirectory
import unittest

from analysis.compare_csi_scores import SCORES, best_cut, main, scored_windows, separation, steadiest_bins
from analysis.walk_detection import amplitude_change, analyze
from tests.test_walk_detection import BIN_US, csi_line, record


class SeparationTest(unittest.TestCase):
    def test_fully_separated_groups_score_one_and_equal_groups_a_half(self):
        self.assertEqual(separation([1, 2], [3, 4]), 1.0)
        self.assertEqual(separation([3, 4], [1, 2]), 0.0)
        self.assertEqual(separation([1, 1], [1, 1]), 0.5)

    def test_cut_keeps_false_alarms_within_the_limit(self):
        idle = [0.1 * i for i in range(10)]
        cut, missed, alarms = best_cut(idle, [0.85, 2, 3, 4], max_alarms=0.1)
        self.assertAlmostEqual(cut, 0.825)
        self.assertEqual((missed, alarms), (0.0, 0.1))
        self.assertEqual(best_cut(idle, [0.85, 2, 3, 4], max_alarms=0)[1:], (0.25, 0.0))

    def test_cut_without_any_useful_threshold_misses_all(self):
        self.assertEqual(best_cut([5, 6], [1, 2], max_alarms=0)[1:], (1.0, 0.0))


class SteadiestBinsTest(unittest.TestCase):
    def test_a_short_jump_is_left_out(self):
        steady, jump = [0.6, 0.8], [0.8, 0.6]
        bins = [steady] * 8 + [jump] * 4 + [steady] * 8
        self.assertGreater(amplitude_change(bins), 0.1)
        self.assertAlmostEqual(steadiest_bins(bins), 0.0)

    def test_a_lasting_change_still_counts(self):
        bins = [[0.6 + 0.01 * i, 0.8 - 0.01 * i] for i in range(20)]
        self.assertGreater(steadiest_bins(bins), 0.02)


class CommandTest(unittest.TestCase):
    def lines(self, walking, seed):
        rng = random.Random(seed)
        out = []
        for i in range(400):  # 4 s
            level = rng.choice((3, 5, 8)) if walking and i % 10 == 0 else (3 if not walking else level)
            data = [3, -4] * 33 + [level, -4] * 31
            out.append(csi_line(i + 1, i * 10_000, -30 - (rng.randrange(4) if walking else 0), csi=data))
        return b"".join(out)

    def test_windows_match_the_detector(self):
        records = [record(i + 1, i * BIN_US, -30 - i % 2) for i in range(20)]
        [window] = scored_windows(records)
        expected = analyze(records, threshold_db=0.4).windows[0]
        self.assertEqual(window["rssi"], expected.score_db)
        self.assertEqual(window["csi"], expected.csi_score)
        self.assertEqual(set(window), set(SCORES))

    def test_prints_every_score_for_labelled_recordings(self):
        with TemporaryDirectory() as directory:
            idle, walk = Path(directory) / "idle.log", Path(directory) / "walk.log"
            idle.write_bytes(self.lines(False, 1))
            walk.write_bytes(self.lines(True, 2))
            output = io.StringIO()
            with redirect_stdout(output):
                main(["--idle", str(idle), "--walk", str(walk)])
        text = output.getvalue()
        self.assertIn("沒人走動 2 個視窗，有人走動 2 個視窗", text)
        for label in SCORES.values():
            self.assertIn(label, text)
        self.assertIn("1.00", text)
        text.encode("cp950")


if __name__ == "__main__":
    unittest.main()
