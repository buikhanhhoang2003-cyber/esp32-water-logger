"""Tab "Log": board log and MQTT messages, raw commands."""

from __future__ import annotations

import json
import time

from PySide6.QtGui import QFont, QTextCursor
from PySide6.QtWidgets import (
    QCheckBox, QHBoxLayout, QLineEdit, QPlainTextEdit, QPushButton, QVBoxLayout, QWidget,
)


class LogTab:
    """Part of MainWindow (a mixin): uses the widgets and state the other parts create."""

    def _build_log_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        self.log_view = QPlainTextEdit()
        self.log_view.setReadOnly(True)
        self.log_view.setMaximumBlockCount(5000)
        self.log_view.setFont(QFont("Consolas", 9))
        layout.addWidget(self.log_view, 1)
        row = QHBoxLayout()
        self.log_pause = QCheckBox("Tạm dừng")
        clear = QPushButton("Xóa")
        clear.clicked.connect(self.log_view.clear)
        self.raw_command = QLineEdit()
        self.raw_command.setPlaceholderText('lệnh JSON gửi thẳng, ví dụ {"cmd":"info"}')
        self.raw_command.returnPressed.connect(self._send_raw)
        send = QPushButton("Gửi")
        send.clicked.connect(self._send_raw)
        row.addWidget(self.log_pause)
        row.addWidget(clear)
        row.addWidget(self.raw_command, 1)
        row.addWidget(send)
        layout.addLayout(row)
        return tab

    def _append_log(self, line: str, mqtt: bool = False) -> None:
        if self.log_pause.isChecked():
            return
        if mqtt and self.client.mode == "mqtt" and self.client.device_id and self.client.device_id not in line:
            return  # only the selected board's messages
        stamp = time.strftime("%H:%M:%S")
        self.log_view.appendPlainText(f"{stamp}  {line}")
        self.log_view.moveCursor(QTextCursor.End)

    def _send_raw(self) -> None:
        text = self.raw_command.text().strip()
        if not text:
            return
        try:
            payload = json.loads(text)
            if not isinstance(payload, dict) or "cmd" not in payload:
                raise ValueError('cần một object có "cmd"')
        except ValueError as exc:
            self._status(f"Lệnh không hợp lệ: {exc}", error=True)
            return
        command = payload.pop("cmd")
        payload.pop("id", None)
        self._append_log(f">> {text}")
        self.client.call(command, lambda reply: self._append_log("<< " + json.dumps(reply, ensure_ascii=False)),
                         **payload)
