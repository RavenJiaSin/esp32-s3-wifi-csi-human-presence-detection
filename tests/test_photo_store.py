"""Build the firmware's C photo store on this computer and test it on simulated flash."""

from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest

from tests.test_walk_core import COMPILER, FIRMWARE, HOST_TEST, compiler_env

STORE = FIRMWARE / "components" / "photo_store"


@unittest.skipUnless(COMPILER, "needs a host C compiler (gcc or WALK_CC)")
class PhotoStoreTest(unittest.TestCase):
    def test_store_checks_pass(self):
        with TemporaryDirectory() as directory:
            program = Path(directory) / "test_photo_store.exe"
            subprocess.run([str(COMPILER), "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2",
                            "-I", str(STORE / "include"), str(HOST_TEST / "test_photo_store.c"),
                            str(STORE / "photo_store.c"), "-o", str(program)],
                           check=True, capture_output=True, text=True, env=compiler_env())
            result = subprocess.run([str(program)], capture_output=True, text=True, env=compiler_env())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
