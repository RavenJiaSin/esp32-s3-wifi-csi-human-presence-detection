"""Run the web page's calibration tests with Node. Skipped without Node 18 or later."""

from pathlib import Path
import re
import shutil
import subprocess
import unittest

TEST = Path(__file__).resolve().parents[1] / "firmware" / "walk-monitor" / "host_test" / "test_calibration.mjs"


def node():
    found = shutil.which("node")
    if not found:
        return None
    version = re.match(r"v(\d+)", subprocess.run([found, "--version"], capture_output=True, text=True).stdout)
    return found if version and int(version[1]) >= 18 else None


NODE = node()


@unittest.skipUnless(NODE, "needs Node 18 or later")
class CalibrationPageTest(unittest.TestCase):
    def test_calibration_core(self):
        result = subprocess.run([NODE, "--test", str(TEST)], capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
