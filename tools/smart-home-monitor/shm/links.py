"""Ways to reach a logger: its USB serial port, or the MQTT broker.

Both run their I/O in a background thread and report through Qt signals, which Qt delivers in
the GUI thread.
"""

from __future__ import annotations

import threading
import time

from PySide6.QtCore import QObject, Signal

from . import protocol

CONSOLE_BAUD = 115200


def list_serial_ports() -> list[tuple[str, str]]:
    """(device, description), COM2 before COM10."""
    from serial.tools import list_ports
    import re

    def key(port):
        match = re.match(r"(\D*)(\d+)$", port.device)
        return (match.group(1), int(match.group(2))) if match else (port.device, 0)

    return [(port.device, port.description or "") for port in sorted(list_ports.comports(), key=key)]


class UsbLink(QObject):
    """The board's console UART over USB: replies are '@' lines, everything else is log."""

    reply = Signal(dict)
    log = Signal(str)
    closed = Signal(str)          # reason; empty when closed on request

    def __init__(self):
        super().__init__()
        self._serial = None
        self._thread: threading.Thread | None = None
        self._stop = threading.Event()
        self._write_lock = threading.Lock()
        self.port = ""

    @property
    def is_open(self) -> bool:
        return self._serial is not None

    def open(self, port: str) -> None:
        import serial

        link = serial.Serial()
        link.port = port
        link.baudrate = CONSOLE_BAUD
        link.timeout = 0.2
        # Released before opening: on boards with the auto-reset circuit, asserting DTR/RTS
        # would hold the ESP32 in reset or in the bootloader.
        link.dtr = False
        link.rts = False
        link.open()
        self._serial = link
        self.port = port
        self._stop.clear()
        self._thread = threading.Thread(target=self._read_loop, name="usb-link", daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=1.0)
        self._thread = None
        if self._serial is not None:
            try:
                self._serial.close()
            except Exception:
                pass
        self._serial = None

    def send(self, payload: dict) -> None:
        if self._serial is None:
            raise ConnectionError("Chưa kết nối USB")
        with self._write_lock:
            self._serial.write(protocol.encode_usb(payload))
            self._serial.flush()

    def reset_board(self) -> None:
        """Pulse EN through RTS, as esptool does (boards with the auto-reset circuit)."""
        if self._serial is None:
            return
        self._serial.dtr = False
        self._serial.rts = True
        time.sleep(0.15)
        self._serial.rts = False

    def _read_loop(self) -> None:
        pending = b""
        reason = ""
        while not self._stop.is_set():
            try:
                chunk = self._serial.read(512)
            except Exception as exc:  # unplugged
                reason = f"Mất kết nối USB: {exc}"
                break
            if not chunk:
                continue
            pending += chunk
            while b"\n" in pending:
                raw, pending = pending.split(b"\n", 1)
                kind, value = protocol.parse_usb_line(raw.decode("utf-8", errors="replace"))
                if kind == "reply":
                    self.reply.emit(value)
                elif value:
                    self.log.emit(value)
            if len(pending) > 16384:  # no newline for a long time: not a text console
                pending = b""
        if reason:
            serial_port, self._serial = self._serial, None
            try:
                serial_port.close()
            except Exception:
                pass
            self.closed.emit(reason)


class MqttLink(QObject):
    """A broker connection that sees every logger: status, configuration, heartbeats, records."""

    reply = Signal(dict)              # with "_device": device_id added
    log = Signal(str)
    device_update = Signal(str, str, object)   # device_id, kind ("status"|"config"|"heartbeat"|"readings"), document
    state = Signal(bool, str)         # connected, message

    def __init__(self, topics: protocol.Topics | None = None):
        super().__init__()
        self.topics = topics or protocol.Topics()
        self._client = None
        self.connected = False

    def open(self, host: str, port: int, user: str, password: str, tls: bool = False) -> None:
        import paho.mqtt.client as mqtt

        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,
                             client_id=f"smart-home-monitor-{int(time.time()) % 100000}")
        if user:
            client.username_pw_set(user, password or None)
        if tls:
            client.tls_set()
        client.on_connect = self._on_connect
        client.on_disconnect = self._on_disconnect
        client.on_message = self._on_message
        client.reconnect_delay_set(1, 30)
        self._client = client
        client.connect_async(host, port, keepalive=30)
        client.loop_start()

    def close(self) -> None:
        if self._client is not None:
            try:
                self._client.disconnect()
                self._client.loop_stop()
            except Exception:
                pass
        self._client = None
        self.connected = False

    @property
    def is_open(self) -> bool:
        return self._client is not None

    def send(self, device_id: str, payload: dict) -> None:
        if self._client is None or not self.connected:
            raise ConnectionError("Chưa kết nối MQTT")
        info = self._client.publish(self.topics.command(device_id), protocol.encode_mqtt(payload), qos=1)
        if info.rc != 0:
            raise ConnectionError(f"Không gửi được lệnh (mã {info.rc})")

    # paho callbacks: run in paho's network thread

    def _on_connect(self, client, userdata, flags, reason_code, properties=None):
        if reason_code.is_failure:
            self.connected = False
            self.state.emit(False, f"Broker từ chối: {reason_code}")
            return
        self.connected = True
        for topic in self.topics.subscriptions:
            client.subscribe(topic, qos=1)
        self.state.emit(True, "Đã kết nối broker")

    def _on_disconnect(self, client, userdata, flags, reason_code, properties=None):
        self.connected = False
        if self._client is not None:
            self.state.emit(False, f"Mất kết nối broker ({reason_code}), đang thử lại…")

    def _on_message(self, client, userdata, message):
        import json

        text = message.payload.decode("utf-8", errors="replace")
        kind, device_id = self.topics.classify(message.topic)
        self.log.emit(f"{message.topic}  {text[:400]}")
        try:
            document = json.loads(text) if text else None
        except ValueError:
            return
        if kind == "resp" and isinstance(document, dict):
            document["_device"] = device_id
            self.reply.emit(document)
        elif kind in ("status", "config") and device_id:
            if document is None:  # retained message cleared
                return
            self.device_update.emit(device_id, kind, document)
        elif kind in ("heartbeat", "readings") and isinstance(document, dict) and document.get("device_id"):
            self.device_update.emit(str(document["device_id"]), kind, document)
