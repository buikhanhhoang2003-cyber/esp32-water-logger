"""Sends commands to the selected logger and matches replies to them by "id"."""

from __future__ import annotations

from typing import Callable

from PySide6.QtCore import QObject, QTimer, Signal

from ..hardware.usb import UsbLink
from . import protocol
from .mqtt_link import MqttLink

ReplyFn = Callable[[dict], None]

# Seconds a reply may take: a Wi-Fi scan blocks the board for a few seconds.
TIMEOUTS = {"wifi_scan": 20.0}
DEFAULT_TIMEOUT = 6.0


class DeviceClient(QObject):
    target_changed = Signal(str, str)   # mode ("usb"|"mqtt"|""), device id or port
    event = Signal(dict)                # a message nobody waits for, e.g. {"cmd":"ota","event":"done"}

    def __init__(self, usb: UsbLink, mqtt: MqttLink):
        super().__init__()
        self.usb = usb
        self.mqtt = mqtt
        self.mode = ""
        self.device_id = ""
        self._pending: dict[int, tuple[ReplyFn | None, QTimer]] = {}
        usb.reply.connect(self._on_reply)
        mqtt.reply.connect(self._on_reply)

    def use_usb(self, port: str) -> None:
        self.mode = "usb"
        self.device_id = ""
        self.target_changed.emit("usb", port)

    def use_mqtt(self, device_id: str) -> None:
        self.mode = "mqtt"
        self.device_id = device_id
        self.target_changed.emit("mqtt", device_id)

    def clear(self) -> None:
        self.mode = ""
        self.device_id = ""
        self.target_changed.emit("", "")

    @property
    def has_target(self) -> bool:
        return (self.mode == "usb" and self.usb.is_open) or (self.mode == "mqtt" and bool(self.device_id))

    def call(self, cmd: str, callback: ReplyFn | None = None, device_id: str | None = None, **params) -> None:
        """Sends to the selected board, or over MQTT to `device_id` when given."""
        payload = {"id": protocol.next_id(), "cmd": cmd, **params}
        try:
            if device_id is not None:
                self.mqtt.send(device_id, payload)
            elif self.mode == "usb":
                self.usb.send(payload)
            elif self.mode == "mqtt":
                if cmd in protocol.USB_ONLY:
                    raise ConnectionError("Lệnh này chỉ chạy qua USB")
                self.mqtt.send(self.device_id, payload)
            else:
                raise ConnectionError("Chưa chọn thiết bị (kết nối USB hoặc chọn một board trong danh sách MQTT)")
        except Exception as exc:
            if callback:
                callback({"id": payload["id"], "cmd": cmd, "ok": False, "error": str(exc)})
            return
        timer = QTimer(self)
        timer.setSingleShot(True)
        timer.timeout.connect(lambda request_id=payload["id"]: self._on_timeout(request_id))
        timer.start(int(TIMEOUTS.get(cmd, DEFAULT_TIMEOUT) * 1000))
        self._pending[payload["id"]] = (callback, timer)

    def _on_reply(self, reply: dict) -> None:
        entry = self._pending.pop(reply.get("id"), None)
        if entry is None:
            # A late report such as how a firmware update ended, or a reply to another app.
            if "event" in reply:
                self.event.emit(reply)
            return
        callback, timer = entry
        timer.stop()
        timer.deleteLater()
        if callback:
            callback(reply)

    def _on_timeout(self, request_id: int) -> None:
        entry = self._pending.pop(request_id, None)
        if entry is None:
            return
        callback, timer = entry
        timer.deleteLater()
        if callback:
            hint = ("kiểm tra board đã nạp firmware mới (có kênh lệnh USB) và đúng cổng COM"
                    if self.mode == "usb" else "board có thể đang offline")
            callback({"id": request_id, "ok": False, "error": f"Board không trả lời: {hint}"})
