import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class CapacityDiagnosticsTests(unittest.TestCase):
    def test_native_output_exit_and_capacity_summary(self):
        tools = Path(__file__).resolve().parents[1]
        drivers = [[sys.executable, str(tools / 'postbuild.py'), 'link']]
        if sys.platform == 'win32':
            drivers.append([shutil.which('powershell.exe'), '-NoProfile', '-ExecutionPolicy',
                            'Bypass', '-File', str(tools / 'link.ps1')])
        with tempfile.TemporaryDirectory(prefix='ci13xx capacity ') as temp:
            probe = Path(temp) / 'tool.py'
            probe.write_text('import sys\nprint(sys.argv[1],file=sys.stderr)\nsys.exit(int(sys.argv[2]))\n')
            for driver in drivers:
                for status, line, summary in [
                    (0, "region `SRAM' overflowed by 8 bytes", None),
                    (1, "ld: region `SRAM' overflowed by 1 bytes", 'CI130x SRAM overflow by 1 bytes'),
                    (2, 'Error: non-user-code partitions do not fit in Flash: test layout',
                     'non-user-code partitions do not fit in Flash: test layout'),
                    (3, 'undefined reference to setup', None),
                ]:
                    with self.subTest(driver=driver[0], status=status):
                        result = subprocess.run(driver + [sys.executable, str(probe), line, str(status)],
                                                capture_output=True, text=True, timeout=20)
                        self.assertEqual(result.returncode, status, result.stderr)
                        self.assertIn(line, result.stderr)
                        if summary:
                            self.assertIn('Sketch does not fit: ' + summary, result.stderr)
                        else:
                            self.assertNotIn('Sketch does not fit:', result.stderr)


if __name__ == '__main__':
    unittest.main()
