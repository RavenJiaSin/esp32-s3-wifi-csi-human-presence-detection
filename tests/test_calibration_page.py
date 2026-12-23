"""Run the web page's tests with Node. Skipped without Node 18 or later."""

from pathlib import Path
import re
import shutil
import subprocess
import unittest

TESTS = Path(__file__).resolve().parents[1] / "firmware" / "walk-monitor" / "host_test"


def node():
    found = shutil.which("node")
    if not found:
        return None
    version = re.match(r"v(\d+)", subprocess.run([found, "--version"], capture_output=True, text=True).stdout)
    return found if version and int(version[1]) >= 18 else None


NODE = node()


@unittest.skipUnless(NODE, "needs Node 18 or later")
class MonitorPageTest(unittest.TestCase):
    def run_node(self, name):
        result = subprocess.run([NODE, "--test", str(TESTS / name)], capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_calibration_core(self):
        self.run_node("test_calibration.mjs")

    def test_page_core(self):
        self.run_node("test_page_core.mjs")


if __name__ == "__main__":
    unittest.main()
