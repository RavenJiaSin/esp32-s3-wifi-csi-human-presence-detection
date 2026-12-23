import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from recording.deploy import MONITOR_SOURCE, sync_monitor_sources, write_wifi_defaults


class SyncMonitorSourcesTest(unittest.TestCase):
    def test_copies_firmware_and_drops_files_removed_from_the_repo(self):
        with TemporaryDirectory() as directory:
            project = Path(directory) / "walk-monitor"
            (project / "main").mkdir(parents=True)
            (project / "main" / "old.c").write_text("stale")
            (project / "build").mkdir()
            (project / "build" / "keep.o").write_text("object")

            sync_monitor_sources(MONITOR_SOURCE, project)

            self.assertTrue((project / "main" / "app_main.c").is_file())
            self.assertTrue((project / "components" / "walk_core" / "walk_core.c").is_file())
            self.assertTrue((project / "components" / "photo_store" / "photo_store.c").is_file())
            self.assertTrue((project / "sdkconfig.defaults").is_file())
            self.assertTrue((project / "partitions.csv").is_file())
            self.assertFalse((project / "main" / "old.c").exists())
            self.assertTrue((project / "build" / "keep.o").is_file())
            self.assertFalse((project / "host_test").exists())


class WifiDefaultsTest(unittest.TestCase):
    def test_writes_quoted_ssid_and_password(self):
        ssid, password = 'Home "2.4G"', "p\\ss 密碼"
        with TemporaryDirectory() as directory:
            path = Path(directory) / "sdkconfig.wifi"
            write_wifi_defaults(path, ssid, password)
            lines = path.read_text(encoding="utf-8").splitlines()
        self.assertEqual(lines, [
            "CONFIG_WALK_WIFI_SSID=" + json.dumps(ssid, ensure_ascii=False),
            "CONFIG_WALK_WIFI_PASSWORD=" + json.dumps(password, ensure_ascii=False),
        ])


if __name__ == "__main__":
    unittest.main()
