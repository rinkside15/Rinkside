"""Run: python -m unittest discover -s tools -p test_frontend_asset_probe.py"""
import struct
import tempfile
import unittest
from pathlib import Path
from frontend_asset_probe import inspect, unpack

class FrontendProbeTests(unittest.TestCase):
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
