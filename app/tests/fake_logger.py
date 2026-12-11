"""A pretend logger on MQTT, to try Smart Home Monitor without a board.

    python tests/fake_logger.py --host 127.0.0.1 --user esp32 --password ... [--device ESP32_FAKE01]

Answers the same commands as the firmware (meter list, config without Wi-Fi/broker, readings)
and publishes its status, retained configuration and a record every 10 s.
"""

from __future__ import annotations

import argparse
import json
import math
import random
import sys
import threading
import time

import paho.mqtt.client as mqtt

PREFIX = "water-logger"


class FakeLogger:
    def __init__(self, device_id: str):
        self.device_id = device_id
        self.updating = False   # like the firmware: silent while an update downloads
        self.config = {"building": "building_1", "station": "", "poll_ms": 10000, "auto_assign": True}
        self.meters = [{"type": "electric", "addr": 11}, {"type": "electric", "addr": 12},
                       {"type": "water", "addr": 51}]
        self.started = time.time()
        self.seq = 0
        self.client: mqtt.Client | None = None

    # ---------------------------------------------------------------- commands

    def readings(self) -> list[dict]:
        result = []
        for meter in self.meters:
            if meter["type"] == "water":
                result.append({**meter, "status": "unsupported", "total_m3": None, "flow_m3h": None})
            elif meter["addr"] % 5 == 0:
                result.append({**meter, "status": "timeout", "voltage_v": None, "current_a": None,
                               "power_w": None, "energy_kwh": None})
            else:
                current = round(2 + math.sin(time.time() / 30 + meter["addr"]), 3)
                result.append({**meter, "status": "ok", "voltage_v": round(229 + random.random(), 1),
                               "current_a": current, "power_w": round(229 * current * 0.95, 1),
                               "energy_kwh": round(100 + meter["addr"] + (time.time() - self.started) / 3600, 2)})
        return result

    def run(self, request: dict) -> dict:
        reply = {"id": request.get("id"), "cmd": request.get("cmd")}
        command = request.get("cmd")
        error = None
        if command == "info":
            reply.update(device_id=self.device_id, firmware="V01.00.00", idf="none", building=self.config["building"],
                         station=self.config["station"],
                         uptime_s=int(time.time() - self.started), boot=1, reset_reason="power_on",
                         ts=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), free_heap=150000,
                         min_free_heap=140000, meter_count=len(self.meters),
                         wifi={"ssid": "FakeWifi", "connected": True, "rssi": -58, "ip": "192.168.1.77"},
                         mqtt={"uri": "mqtt://fake", "configured": True, "connected": True},
                         queue={"ready": True, "pending": 0, "dropped": 0, "next_seq": self.seq},
                         bus={"ready": True, "new_meter": "none",
                              "scan": {"done": True, "next": 0,
                                       "found": [m["addr"] for m in self.meters if m["addr"] % 5],
                                       "missing": [m["addr"] for m in self.meters if not m["addr"] % 5]}})
        elif command == "config_get":
            reply["config"] = {**self.config, "wifi_ssid": "FakeWifi", "wifi_password_set": True,
                               "mqtt_uri": "mqtt://fake", "mqtt_user": "esp32", "mqtt_password_set": True}
            reply["meters"] = self.meters
            reply["restart_required"] = False
        elif command == "config_set":
            if any(key in request for key in ("wifi_ssid", "wifi_password", "mqtt_uri", "mqtt_user", "mqtt_password")):
                error = "Wi-Fi and broker settings can only be changed over USB (Smart Home Monitor)"
            else:
                for key in ("building", "station", "poll_ms", "auto_assign"):
                    if key in request:
                        self.config[key] = request[key]
                reply["restart_required"] = False
                self.publish_config()
        elif command in ("meter_list", "meter_add", "meter_delete", "meter_set_all"):
            meters = list(self.meters)
            if command == "meter_add":
                if any(m["addr"] == request.get("addr") for m in meters):
                    error = "this address is already in the meter list"
                else:
                    meters.append({"type": request.get("type"), "addr": request.get("addr")})
            elif command == "meter_delete":
                if not any(m["addr"] == request.get("addr") for m in meters):
                    error = "this address is not in the meter list"
                meters = [m for m in meters if m["addr"] != request.get("addr")]
            elif command == "meter_set_all":
                meters = [{"type": m["type"], "addr": m["addr"]} for m in request.get("meters", [])]
            if error is None and command != "meter_list":
                self.meters = sorted(meters, key=lambda m: m["addr"])
                self.publish_config()
            reply["meters"] = self.meters
        elif command == "readings":
            reply["meters"] = self.readings()
        elif command == "ota":
            url, sha = request.get("url"), request.get("sha256")
            if not isinstance(url, str) or not url.startswith(("http://", "https://")):
                error = '"url" must be an http:// or https:// address of the .bin file'
            elif not isinstance(sha, str) or len(sha) != 64:
                error = '"sha256" must be the 64 hex digits of the .bin file\'s SHA-256'
            else:
                reply["started"] = True
                threading.Thread(target=self.download, args=(request.get("id"), url, sha), daemon=True).start()
        elif command in ("bus_scan", "restart"):
            pass
        elif command in ("wifi_scan", "factory_reset"):
            error = "only available over USB (Smart Home Monitor)"
        else:
            error = "unknown command"
        reply["ok"] = error is None
        if error:
            reply["error"] = error
        return reply

    def download(self, request_id, url: str, sha: str) -> None:
        """Fetches the image like the firmware does and reports how it ended."""
        import hashlib
        import urllib.request

        report = {"id": request_id, "cmd": "ota"}
        self.updating = True
        try:
            data = urllib.request.urlopen(url, timeout=20).read()
            if hashlib.sha256(data).hexdigest() != sha.lower():
                report.update(event="failed", ok=False,
                              error="SHA-256 of the downloaded image does not match: wrong or damaged file")
            else:
                report.update(event="done", ok=True)
                print(f"downloaded {len(data)} bytes, SHA-256 ok")
        except Exception as exc:
            report.update(event="failed", ok=False, error=f"cannot reach the server: {exc}")
        self.updating = False
        self.client.publish(f"{PREFIX}/resp/{self.device_id}", json.dumps(report), qos=1)

    # ---------------------------------------------------------------- MQTT

    def publish_config(self) -> None:
        document = {"firmware": "V01.00.00", **self.config, "meters": self.meters}
        self.client.publish(f"{PREFIX}/config/{self.device_id}", json.dumps(document), qos=1, retain=True)

    def on_connect(self, client, userdata, flags, reason_code, properties=None):
        if reason_code.is_failure:
            print(f"broker refused: {reason_code}", file=sys.stderr)
            return
        client.publish(f"{PREFIX}/status/{self.device_id}", json.dumps({"online": True}),
                       qos=1, retain=True)
        client.subscribe(f"{PREFIX}/cmd/{self.device_id}", qos=1)
        self.publish_config()
        print(f"{self.device_id} online")

    def on_message(self, client, userdata, message):
        if self.updating:
            print(f"<< {message.payload.decode(errors='replace')}  (updating: not run)")
            return
        try:
            request = json.loads(message.payload)
        except ValueError:
            request = {}
        reply = self.run(request if isinstance(request, dict) else {})
        print(f"<< {message.payload.decode(errors='replace')}\n>> {json.dumps(reply)[:200]}")
        client.publish(f"{PREFIX}/resp/{self.device_id}", json.dumps(reply), qos=1)

    def records(self):
        while True:
            time.sleep(self.config["poll_ms"] / 1000)
            record = {"building": self.config["building"],
                      "station": self.config["station"] or None, "seq": self.seq, "boot": 1,
                      "uptime_s": int(time.time() - self.started),
                      "ts": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "meters": self.readings()}
            self.seq += 1
            if self.updating:
                continue
            self.client.publish(f"{PREFIX}/readings/{self.device_id}", json.dumps(record), qos=1)

    def start(self, host: str, port: int, user: str, password: str) -> None:
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=self.device_id)
        if user:
            client.username_pw_set(user, password)
        client.will_set(f"{PREFIX}/status/{self.device_id}", json.dumps({"online": False}),
                        qos=1, retain=True)
        client.on_connect = self.on_connect
        client.on_message = self.on_message
        self.client = client
        client.connect(host, port, keepalive=30)
        threading.Thread(target=self.records, daemon=True).start()
        client.loop_forever()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=1883)
    parser.add_argument("--user", default="")
    parser.add_argument("--password", default="")
    parser.add_argument("--device", default="ESP32_FAKE01")
    args = parser.parse_args()
    FakeLogger(args.device).start(args.host, args.port, args.user, args.password)


if __name__ == "__main__":
    main()
