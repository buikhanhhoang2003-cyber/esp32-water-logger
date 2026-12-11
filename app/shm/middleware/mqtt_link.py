"""A broker connection that sees every logger: status, configuration, heartbeats, records, replies.

paho runs the network in its own thread; results come back through Qt signals, which Qt delivers
in the GUI thread."""

from __future__ import annotations

import json
import time

from PySide6.QtCore import QObject, Signal

from . import protocol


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
        elif kind in ("heartbeat", "readings") and device_id and isinstance(document, dict):
            self.device_update.emit(device_id, kind, document)
