"""Run: python -m unittest discover -s tools -p test_frontend_asset_probe.py"""
import struct
import io
import json
from contextlib import redirect_stdout, redirect_stderr
from unittest.mock import patch
import tempfile
import unittest
from pathlib import Path
from frontend_asset_probe import inspect, unpack
import frontend_asset_probe

class FrontendProbeTests(unittest.TestCase):
    def test_cli_emits_json_without_writing_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sentinel = root / 'existing.txt'
            sentinel.write_text('keep this file', encoding='utf-8')
            output = io.StringIO()
            with patch('sys.argv', ['frontend_asset_probe.py', tmp]), patch.object(frontend_asset_probe, 'inspect', return_value=[]), redirect_stdout(output):
                frontend_asset_probe.main()
            self.assertEqual(json.loads(output.getvalue())['version'], 1)
            self.assertEqual(list(root.iterdir()), [sentinel])
            self.assertEqual(sentinel.read_text(encoding='utf-8'), 'keep this file')

    def test_cli_rejects_output_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            sentinel = Path(tmp) / 'existing.txt'
            sentinel.write_text('keep this file', encoding='utf-8')
            with patch('sys.argv', ['frontend_asset_probe.py', tmp, '--output', str(sentinel)]), redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                frontend_asset_probe.main()
            self.assertEqual(error.exception.code, 2)
            self.assertEqual(sentinel.read_text(encoding='utf-8'), 'keep this file')

    def test_plain_entry_is_unchanged(self):
        self.assertEqual(unpack(b'Apt constant file\0DATE'), b'Apt constant file\0DATE')

    def test_literal_and_terminal_bytes(self):
        self.assertEqual(unpack(b'\x10\xfb\0\0\x07\xe0ABCD\xffEFG'), b'ABCDEFG')

    def test_overlapping_back_reference(self):
        self.assertEqual(unpack(b'\x10\xfb\0\0\x08\xe0ABCD\x04\x03\xfc'), b'ABCDABCD')

    def test_corrupt_back_reference(self):
        with self.assertRaises(ValueError):
            unpack(b'\x10\xfb\0\0\x03\0\0\xfc')

    def test_declared_length_mismatch(self):
        with self.assertRaises(ValueError):
            unpack(b'\x10\xfb\0\0\x08\xe0ABCD\xfc')

    def test_output_limit(self):
        with self.assertRaises(ValueError):
            unpack(b'\x10\xfb\xff\xff\xff\xfc')

    def test_archive_symbols_and_bounds(self):
        payload=b'Apt constant file\0GetFavouriteTeamScheduleInfo\0HOME_TEAM_ID\0'
        directory=struct.pack('>II',26,len(payload))+b'0\0'
        data=b'BIGF'+struct.pack('<I',26+len(payload))+struct.pack('>II',1,26)+directory+payload
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/'fixture.big';p.write_bytes(data)
            result=inspect(p)
            self.assertEqual(result[0]['symbols'][0]['symbol'],'GetFavouriteTeamScheduleInfo')
            p.write_bytes(data[:-1])
            with self.assertRaises(ValueError):inspect(p)

if __name__=='__main__':unittest.main()
