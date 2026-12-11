"""hardware/usb.py: '@' line framing on the USB serial port."""

import json
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from shm.hardware import usb  # noqa: E402


class UsbFraming(unittest.TestCase):
    def test_encode(self):
        line = usb.encode_line({"id": 1, "cmd": "info"})
        self.assertEqual(line, b'@{"id":1,"cmd":"info"}\n')

    def test_reply_and_log_lines(self):
        self.assertEqual(usb.parse_line('@{"id":3,"ok":true}\r\n'), ("reply", {"id": 3, "ok": True}))
        kind, text = usb.parse_line("\x1b[0;32mI (1234) LOGGER: Cycle duration=10 ms\x1b[0m\r")
        self.assertEqual(kind, "log")
        self.assertEqual(text, "I (1234) LOGGER: Cycle duration=10 ms")
        self.assertEqual(usb.parse_line("@{broken")[0], "log")
        self.assertEqual(usb.parse_line("@[1,2]")[0], "log")

    def test_unicode_ssid(self):
        line = usb.encode_line({"cmd": "config_set", "wifi_ssid": "Nhà Huy"})
        self.assertEqual(json.loads(line[1:].decode("utf-8"))["wifi_ssid"], "Nhà Huy")


if __name__ == "__main__":
    unittest.main()
