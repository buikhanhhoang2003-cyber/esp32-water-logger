"""Tab "Cập nhật firmware": pick an image, serve it or point at a server, start updates."""

from __future__ import annotations

import json
import os
import time

from PySide6.QtCore import Qt, QTimer
from PySide6.QtWidgets import (
    QFileDialog, QFormLayout, QGridLayout, QGroupBox, QHBoxLayout, QLabel, QLineEdit, QMessageBox,
    QProgressBar, QPushButton, QRadioButton, QSpinBox, QVBoxLayout, QWidget,
)

from ...middleware import ota, protocol
from ..common import APP_NAME, FIRMWARE_BUILD

# Longest an update may keep a board silent before the app asks it again.
OTA_SILENCE_S = 600


class OtaTab:
    """Part of MainWindow (a mixin): uses the widgets and state the other parts create."""

    def _build_ota_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        file_box = QGroupBox("File firmware (.bin)")
        form = QFormLayout(file_box)
        row = QHBoxLayout()
        self.ota_file = QLineEdit(self.settings.value("ota/file", ""))
        self.ota_file.setReadOnly(True)
        pick = QPushButton("Chọn file…")
        pick.clicked.connect(self._pick_firmware)
        row.addWidget(self.ota_file, 1)
        row.addWidget(pick)
        self.ota_sha = QLabel("—")
        self.ota_sha.setTextInteractionFlags(Qt.TextSelectableByMouse)
        self.ota_version = QLabel("—")
        form.addRow("File", row)
        form.addRow("Phiên bản", self.ota_version)
        form.addRow("SHA-256", self.ota_sha)
        layout.addWidget(file_box)

        source_box = QGroupBox("Board tải file từ đâu")
        grid = QGridLayout(source_box)
        self.ota_from_pc = QRadioButton("Từ máy này (board cùng mạng với máy tính)")
        self.ota_from_url = QRadioButton("Từ server (URL http:// hoặc https:// tới đúng file trên)")
        self.ota_from_pc.setChecked(self.settings.value("ota/source", "pc") == "pc")
        self.ota_from_url.setChecked(not self.ota_from_pc.isChecked())
        self.ota_port = QSpinBox()
        self.ota_port.setRange(1024, 65535)
        self.ota_port.setValue(int(self.settings.value("ota/port", 8070)))
        self.ota_url = QLineEdit(self.settings.value("ota/url", ""))
        self.ota_url.setPlaceholderText("http://103.56.160.173/firmware/  (kết thúc bằng / thì app thêm tên file theo "
                                        "phiên bản, như dev.bat fw-upload đặt)")
        grid.addWidget(self.ota_from_pc, 0, 0)
        grid.addWidget(QLabel("cổng"), 0, 1)
        grid.addWidget(self.ota_port, 0, 2)
        grid.addWidget(self.ota_from_url, 1, 0, 1, 3)
        grid.addWidget(self.ota_url, 2, 0, 1, 3)
        layout.addWidget(source_box)

        buttons = QHBoxLayout()
        update = QPushButton("Cập nhật board đang chọn")
        update.clicked.connect(self._start_ota)
        self.ota_all = QPushButton("Cập nhật mọi board online (MQTT)")
        self.ota_all.clicked.connect(self._start_ota_all)
        buttons.addWidget(update)
        buttons.addWidget(self.ota_all)
        buttons.addStretch(1)
        layout.addLayout(buttons)
        self.ota_progress = QProgressBar()
        self.ota_progress.setRange(0, 100)
        self.ota_progress.setValue(0)
        self.ota_status = QLabel("")
        self.ota_status.setWordWrap(True)
        layout.addWidget(self.ota_progress)
        layout.addWidget(self.ota_status)
        note = QLabel(
            "Board ghi firmware mới vào phân vùng còn lại, kiểm tra SHA-256 rồi mới khởi động lại vào bản mới. "
            "Bản mới phải kết nối được broker và đọc xong một chu kỳ trong 5 phút, nếu không board tự quay về "
            "bản cũ.\nTải từ máy này: Windows Firewall có thể hỏi quyền cho Python lần đầu, chọn cho phép mạng "
            "Private. Board ở xa (qua Internet) cần tải từ server.")
        note.setWordWrap(True)
        note.setStyleSheet("color: #555")
        layout.addWidget(note)
        layout.addStretch(1)
        if self.ota_file.text():
            self._describe_firmware(self.ota_file.text())
        return tab

    def _target_updating(self) -> bool:
        target = "usb" if self.client.mode == "usb" else self.client.device_id
        since = self.ota_busy.get(target)
        if since is not None and time.monotonic() - since > OTA_SILENCE_S:
            del self.ota_busy[target]   # no report: the board probably lost power; ask again
            since = None
        return since is not None

    def _show_ota(self, state: dict, firmware) -> None:
        partition = state.get("partition", "?")
        trial = " — bản mới đang chạy thử, chưa xác nhận" if state.get("pending_verify") else ""
        text = f"{firmware} ở phân vùng {partition}{trial}"
        status = state.get("state", "idle")
        if status == "running":
            written, total = int(state.get("written", 0)), int(state.get("total", 0))
            percent = int(written * 100 / total) if total else 0
            self.ota_progress.setValue(percent)
            self.ota_status.setText(f"Đang tải: {written // 1024} / {total // 1024} KB")
            text += f"; đang cập nhật {percent}%"
        elif status == "failed":
            self.ota_status.setText(f"Cập nhật lỗi: {state.get('error')}")
            text += f"; lần cập nhật trước lỗi: {state.get('error')}"
            self.ota_watch.stop()
        elif self.ota_watch.isActive() and status == "idle" and not state.get("pending_verify"):
            self.ota_watch.stop()
        self.info_labels["ota"].setText(text)

    def _on_event(self, message: dict) -> None:
        self._append_log("<< " + json.dumps(message, ensure_ascii=False))
        if message.get("cmd") != "ota":
            return
        device = message.get("_device") or "board"
        self.ota_busy.pop(message.get("_device") or "usb", None)
        self.ota_progress.setRange(0, 100)
        if message.get("event") == "done":
            self.ota_progress.setValue(100)
            self.ota_status.setText(f"{device}: đã ghi xong firmware mới, board đang khởi động lại vào bản mới…")
            self._status(f"{device}: cập nhật xong, đang khởi động lại")
            # Ask again once it had time to restart: shows the new version and its confirmation.
            QTimer.singleShot(15000, self.ota_watch.start)
        else:
            self.ota_progress.setValue(0)
            self.ota_status.setText(f"{device}: cập nhật lỗi: {message.get('error')}")
            self._status(f"{device}: cập nhật lỗi: {message.get('error')}", error=True)

    def _pick_firmware(self) -> None:
        start = self.ota_file.text() or FIRMWARE_BUILD
        path, _ = QFileDialog.getOpenFileName(self, "Chọn firmware", start, "Firmware ESP32 (*.bin)")
        if path:
            self.ota_file.setText(path)
            self.settings.setValue("ota/file", path)
            self._describe_firmware(path)

    def _show_versions(self) -> None:
        path = self.ota_file.text()
        version = ota.image_version(path) if path else None
        board = getattr(self, "board_firmware", "")
        if not path:
            self.ota_version.setText("—")
            return
        text = f"file {version or 'không rõ'}"
        if board:
            relation = protocol.compare_versions(version, board)
            note = {"newer": "mới hơn", "same": "<b>bằng</b>", "older": "<b style='color:#c0392b'>CŨ HƠN</b>",
                    "unknown": "không so được"}[relation]
            text += f" — board đang chạy {board} ({note})"
        if version and not protocol.parse_version(version):
            text += " — <span style='color:#c0392b'>không đúng dạng Vxx.yy.zz</span>"
        self.ota_version.setText(text)

    def _describe_firmware(self, path: str) -> bool:
        problem = ota.check_image(path)
        self._show_versions()
        if problem:
            self.ota_sha.setText(f"<span style='color:#c0392b'>{problem}</span>")
            return False
        size = os.path.getsize(path)
        modified = time.strftime("%Y-%m-%d %H:%M", time.localtime(os.path.getmtime(path)))
        self.ota_sha.setText(f"{ota.sha256_file(path)}  ({size // 1024} KB, sửa lúc {modified})")
        return True

    def _ota_source(self, board_ip: str | None) -> tuple[str, str] | None:
        """(url, sha256) for the chosen file and source, or None after telling the user why not."""
        path = self.ota_file.text()
        if not path or not self._describe_firmware(path):
            self._status("Chọn file firmware .bin hợp lệ trước", error=True)
            return None
        sha = ota.sha256_file(path)
        self.settings.setValue("ota/source", "pc" if self.ota_from_pc.isChecked() else "url")
        if self.ota_from_url.isChecked():
            typed = self.ota_url.text().strip()
            if not typed.startswith(("http://", "https://")):
                self._status("Nhập URL http:// hoặc https:// tới file firmware trên server", error=True)
                return None
            self.settings.setValue("ota/url", typed)
            url = ota.firmware_url(typed, path)
            found, note = ota.check_url(url, os.path.getsize(path))
            if not found:
                self._status(f"Không cập nhật: {note}", error=True)
                return None
            self._append_log(f"Kiểm tra {url}: {note}")
            return url, sha
        try:
            route = self.file_server.start(path, self.ota_port.value())
        except OSError as exc:
            self._status(f"Không mở được cổng {self.ota_port.value()} trên máy này: {exc}", error=True)
            return None
        self.settings.setValue("ota/port", self.ota_port.value())
        host = ota.local_ip_towards(board_ip)
        return f"http://{host}:{self.file_server.port}{route}", sha

    def _start_ota(self) -> None:
        if not self.client.has_target:
            self._status("Chưa chọn board", error=True)
            return
        board_ip = self.info_labels["ip"].text()
        source = self._ota_source(board_ip if board_ip and board_ip != "—" else None)
        if source is None:
            return
        url, sha = source
        target = self.target_label.text()
        version = ota.image_version(self.ota_file.text()) or "không rõ phiên bản"
        board = getattr(self, "board_firmware", "") or "?"
        question = f"Cập nhật firmware cho {target}?\n\n{board} → {version}\n\nBoard sẽ tải:\n{url}"
        relation = protocol.compare_versions(version, board)
        if relation in ("same", "older"):
            question = (f"File {version} {'BẰNG' if relation == 'same' else 'CŨ HƠN'} bản board đang chạy "
                        f"({board}).\n\n" + question)
        if QMessageBox.question(self, APP_NAME, question) != QMessageBox.Yes:
            return
        self.ota_progress.setValue(0)
        self.ota_status.setText(f"Đã gửi lệnh, board tải từ {url}")
        target = "usb" if self.client.mode == "usb" else self.client.device_id

        def started(reply: dict) -> None:
            if self._check(reply, "Cập nhật firmware"):
                self.ota_busy[target] = time.monotonic()
                self.ota_watch.stop()
                self.ota_progress.setRange(0, 0)   # busy: the board reports nothing until the end
                self.ota_status.setText("Board đang tải firmware. Trong lúc này board không gửi dữ liệu và không "
                                        "nhận lệnh; app chờ kết quả (thường 1–3 phút).")
            else:
                self.ota_status.setText(f"Không bắt đầu được: {protocol.describe_error(reply)}")

        self.client.call("ota", started, url=url, sha256=sha)

    def _start_ota_all(self) -> None:
        online = [device for device, entry in sorted(self.devices.items())
                  if (entry.get("status") or {}).get("online")]
        if not self.mqtt.connected or not online:
            self._status("Không có board online qua MQTT", error=True)
            return
        if self.ota_from_pc.isChecked():
            self._status("Cập nhật nhiều board qua MQTT cần file trên server: chọn 'Từ server' và nhập URL", error=True)
            return
        source = self._ota_source(None)
        if source is None:
            return
        url, sha = source
        version = ota.image_version(self.ota_file.text())
        current = [device for device in online
                   if version and ((self.devices[device].get("config") or {}).get("firmware")) == version]
        online = [device for device in online if device not in current]
        if not online:
            self._status(f"Mọi board online đã chạy {version}", error=True)
            return
        skipped = f"\nBỏ qua {len(current)} board đã chạy {version}." if current else ""
        if QMessageBox.question(self, APP_NAME, f"Cập nhật firmware {version or ''} cho {len(online)} board online?\n"
                                f"{', '.join(online)}{skipped}\n\nCác board tải: {url}") != QMessageBox.Yes:
            return
        self.ota_status.setText(f"Đã gửi lệnh tới {len(online)} board; kết quả từng board hiện ở Log.")
        def started(reply: dict, device: str) -> None:
            if reply.get("ok"):
                self.ota_busy[device] = time.monotonic()
                self._append_log(f"{device}: bắt đầu tải (board im lặng tới khi xong)")
            else:
                self._append_log(f"{device}: lỗi: {protocol.describe_error(reply)}")

        for device in online:
            self.client.call("ota", lambda reply, d=device: started(reply, d), device_id=device, url=url, sha256=sha)
