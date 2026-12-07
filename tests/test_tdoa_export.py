"""Offline CLI regression for hardware time arithmetic and refusal of unsynced data."""
import csv
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / 'tools' / 'tdoa_export.py'


class ExportTimes(unittest.TestCase):
    def test_exact_common_epoch_and_refusals(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            epoch = 1800000000000000123
            data = {'global': {'core:datatype': 'cf32_le', 'core:sample_rate': 1000000},
                    'captures': [{'core:sample_start': 0, 'core:frequency': 100000000,
                                  'sdrx:block_sample_offset': 2, 'sdrx:device_time_ns': str(epoch)}]}
            a, b = [root / (s + '.sigmf-meta') for s in ('one', 'two')]
            for path in (a, b):
                path.with_suffix('.sigmf-data').write_bytes(bytes(8*100))
                path.write_text(json.dumps(data))
            out = root/'diff.csv'
            command = [sys.executable, str(TOOL), '--common-clock', 'test-pps', '--station', 'A', str(a), '0', '0', '0',
                       '--station', 'B', str(b), '17', '1', '1', '--output', str(out)]
            subprocess.run(command, check=True)
            with out.open() as f:
                r = list(csv.DictReader(f)); self.assertEqual(int(r[0]['device_arrival_ns']), epoch + 2000)
                self.assertEqual(int(r[1]['tdoa_ns_vs_first']), 17000)
            out.unlink()
            for invalid in [None, 123.5]:
                data['captures'][0]['sdrx:device_time_ns'] = invalid
                b.write_text(json.dumps(data)); result = subprocess.run(command, capture_output=True)
                self.assertNotEqual(result.returncode, 0); self.assertFalse(out.exists())
            data['captures'][0]['sdrx:device_time_ns'] = str(epoch)
            data['captures'][0]['core:frequency'] += 1000
            b.write_text(json.dumps(data)); self.assertNotEqual(subprocess.run(command,capture_output=True).returncode,0)
            self.assertFalse(out.exists())


if __name__ == '__main__':
    unittest.main()
