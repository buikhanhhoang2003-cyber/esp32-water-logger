"""middleware/protocol.py: addresses, meter lists, topics, versions."""

import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from shm.middleware import protocol  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
