"""middleware/ota.py: firmware images, URLs and the file server."""

import os
import sys
import tempfile
import unittest
import urllib.request

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from shm.middleware import ota  # noqa: E402


class FirmwareUrlTest(unittest.TestCase):
    def test_folder_gets_versioned_name(self):
        header = bytearray(80)
        header[0] = 0xE9
        header[32:36] = (0xABCD5432).to_bytes(4, "little")
        header[48:57] = b"V01.02.03"
        with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as file:
            file.write(bytes(header))
        try:
            self.assertEqual(ota.image_version(file.name), "V01.02.03")
            self.assertEqual(ota.firmware_url("http://h/firmware/", file.name),
                             "http://h/firmware/water_logger_V01.02.03.bin")
            self.assertEqual(ota.firmware_url("http://h/x.bin", file.name), "http://h/x.bin")
        finally:
            os.unlink(file.name)


class FileServerRangeTest(unittest.TestCase):
    """The board continues a broken download with "Range: bytes=N-"."""

    def test_parse_range(self):
        self.assertEqual(ota.parse_range("bytes=100-", 1000), 100)
        self.assertIsNone(ota.parse_range(None, 1000))
        self.assertIsNone(ota.parse_range("bytes=1000-", 1000))
        self.assertIsNone(ota.parse_range("bytes=0-99", 1000))
        self.assertIsNone(ota.parse_range("bytes=x-", 1000))

    def test_serves_rest_of_file(self):
        data = bytes(range(256)) * 40
        with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as file:
            file.write(data)
        server = ota.FileServer()
        try:
            route = server.start(file.name, 0)
            url = f"http://127.0.0.1:{server.port}{route}"
            with urllib.request.urlopen(url, timeout=5) as response:
                self.assertEqual((response.status, response.read()), (200, data))
            request = urllib.request.Request(url, headers={"Range": "bytes=5000-"})
            with urllib.request.urlopen(request, timeout=5) as response:
                self.assertEqual(response.status, 206)
                self.assertEqual(response.headers["Content-Range"], f"bytes 5000-{len(data) - 1}/{len(data)}")
                self.assertEqual(response.read(), data[5000:])
        finally:
            server.stop()
            os.unlink(file.name)


if __name__ == "__main__":
    unittest.main()
