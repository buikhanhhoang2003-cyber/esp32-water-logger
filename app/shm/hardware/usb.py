"""The board's USB serial port: its console UART at 115200 bps.

A command is one line, '@' then JSON; the reply comes back the same way. Every other line is the
board's log (it never starts with '@'). The port is read in a background thread that reports through
Qt signals, which Qt delivers in the GUI thread."""

from __future__ import annotations

import json
import re
import threading
import time

from PySide6.QtCore import QObject, Signal

CONSOLE_BAUD = 115200
MARK = "@"
_ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def encode_line(payload: dict) -> bytes:
    text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    return (MARK + text + "\n").encode("utf-8")


def parse_line(raw: str) -> tuple[str, object]:
    """("reply", dict) for a reply line, ("log", text) for anything else."""
    line = _ANSI.sub("", raw).rstrip("\r\n")
    if line.startswith(MARK + "{"):
        try:
            value = json.loads(line[1:])
        except ValueError:
            return "log", line
        if isinstance(value, dict):
            return "reply", value
    return "log", line


def list_serial_ports() -> list[tuple[str, str]]:
    """(device, description), COM2 before COM10."""
    from serial.tools import list_ports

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
            self._serial.write(encode_line(payload))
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
                kind, value = parse_line(raw.decode("utf-8", errors="replace"))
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
