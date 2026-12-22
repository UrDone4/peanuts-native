"""The launcher's picked save folder at a start (SavePick.java with app/src/jvmtest's SavePickJvmTest; GameActivity.saveDir reads it): the pick Folders keeps
under the game card's title ID is found for a program of a collection, whose save is the application's (Super Mario Sunshine in 3D All-Stars).
The JVM part is skipped without a JDK."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SRC = REPO / 'app/src/main/java/dev/peanuts/app/SavePick.java'
TEST = REPO / 'app/src/jvmtest/java/dev/peanuts/app/SavePickJvmTest.java'
ACT = REPO / 'app/src/main/java/dev/peanuts/app/GameActivity.java'


class SavePickWiring(unittest.TestCase):
    def test_start_reads_the_card_pick(self):
        src = ACT.read_text(encoding='utf-8')
        self.assertIn('SavePick.picked(', src)
        self.assertNotIn('Prefs.folder(this, "save_" + id)', src)


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class SavePickJvm(unittest.TestCase):
    def test_jvm(self):
        with tempfile.TemporaryDirectory() as d:
            subprocess.run(['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', d, str(SRC), str(TEST)], check=True, capture_output=True, text=True)
            r = subprocess.run(['java', '-cp', d, 'dev.peanuts.app.SavePickJvmTest'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), 'ok')


if __name__ == '__main__':
    unittest.main()
