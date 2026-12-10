import json
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from shm import protocol  # noqa: E402


class UsbFraming(unittest.TestCase):
    def test_encode(self):
        line = protocol.encode_usb({"id": 1, "cmd": "info"})
        self.assertEqual(line, b'@{"id":1,"cmd":"info"}\n')

    def test_reply_and_log_lines(self):
        self.assertEqual(protocol.parse_usb_line('@{"id":3,"ok":true}\r\n'), ("reply", {"id": 3, "ok": True}))
        kind, text = protocol.parse_usb_line("\x1b[0;32mI (1234) LOGGER: Cycle duration=10 ms\x1b[0m\r")
        self.assertEqual(kind, "log")
        self.assertEqual(text, "I (1234) LOGGER: Cycle duration=10 ms")
        self.assertEqual(protocol.parse_usb_line("@{broken")[0], "log")
        self.assertEqual(protocol.parse_usb_line("@[1,2]")[0], "log")

    def test_unicode_ssid(self):
        line = protocol.encode_usb({"cmd": "config_set", "wifi_ssid": "Nhà Huy"})
        self.assertEqual(json.loads(line[1:].decode("utf-8"))["wifi_ssid"], "Nhà Huy")


class Addresses(unittest.TestCase):
    def test_ranges(self):
        self.assertEqual(protocol.parse_addresses("11-13, 20 25"), [11, 12, 13, 20, 25])

    def test_errors(self):
        for text in ("", "1", "248", "13-11", "abc", "5-"):
            with self.assertRaises(ValueError, msg=text):
                protocol.parse_addresses(text)


class MeterSpec(unittest.TestCase):
    def test_text(self):
        meters = protocol.parse_meter_spec("điện 11-13\n# comment\nnước 51, 52\nelectric 2")
        self.assertEqual([m["addr"] for m in meters], [2, 11, 12, 13, 51, 52])
        self.assertEqual(meters[-1]["type"], "water")

    def test_json(self):
        meters = protocol.parse_meter_spec('{"meters":[{"type":"water","addr":60},{"type":"electric","addr":12}]}')
        self.assertEqual(meters, [{"type": "electric", "addr": 12}, {"type": "water", "addr": 60}])

    def test_round_trip(self):
        meters = protocol.parse_meter_spec("dien 11-14, 16\nnuoc 51")
        text = protocol.meter_spec_text(meters)
        self.assertEqual(text, "điện 11-14, 16\nnước 51")
        self.assertEqual(protocol.parse_meter_spec(text), meters)

    def test_rejects(self):
        for text in ("gas 11", "điện 11\nnước 11", "điện 2-40"):
            with self.assertRaises(ValueError, msg=text):
                protocol.parse_meter_spec(text)

    def test_check(self):
        self.assertIsNone(protocol.check_meter_list([]))
        self.assertIsNotNone(protocol.check_meter_list([{"type": "electric", "addr": 1}]))
        self.assertIsNotNone(protocol.check_meter_list([{"type": "electric", "addr": "11"}]))


class TopicNames(unittest.TestCase):
    def test_classify(self):
        topics = protocol.Topics()
        self.assertEqual(topics.command("ESP32_ABC"), "water-logger/cmd/ESP32_ABC")
        self.assertEqual(topics.classify("water-logger/resp/ESP32_ABC"), ("resp", "ESP32_ABC"))
        self.assertEqual(topics.classify("water-logger/status/ESP32_ABC"), ("status", "ESP32_ABC"))
        self.assertEqual(topics.classify("water-logger/heartbeat/ESP32_ABC"), ("heartbeat", "ESP32_ABC"))
        self.assertEqual(topics.classify("water-logger/readings/ESP32_ABC"), ("readings", "ESP32_ABC"))
        self.assertEqual(topics.classify("water-logger/heartbeat"), ("other", None))
        self.assertEqual(topics.classify("other/heartbeat/ESP32_ABC"), ("other", None))

    def test_every_topic_is_kind_then_device(self):
        topics = protocol.Topics()
        self.assertEqual(sorted(topics.subscriptions),
                         sorted(f"water-logger/{kind}/+" for kind in
                                ("readings", "heartbeat", "status", "config", "resp")))


class VersionTest(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(protocol.parse_version("V01.02.03"), (1, 2, 3))
        self.assertIsNone(protocol.parse_version("1c76564-dirty"))
        self.assertIsNone(protocol.parse_version("V1.2.3"))

    def test_compare(self):
        self.assertEqual(protocol.compare_versions("V01.00.01", "V01.00.00"), "newer")
        self.assertEqual(protocol.compare_versions("V01.00.00", "V01.00.00"), "same")
        self.assertEqual(protocol.compare_versions("V00.09.99", "V01.00.00"), "older")
        self.assertEqual(protocol.compare_versions("V01.00.00", "1c76564-dirty"), "unknown")


class FirmwareUrlTest(unittest.TestCase):
    def test_folder_gets_versioned_name(self):
        import tempfile
        from shm import ota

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


if __name__ == "__main__":
    unittest.main()
