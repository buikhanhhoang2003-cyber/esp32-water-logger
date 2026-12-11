"""Tab "Cấu hình": Wi-Fi, broker (USB only), building, station, poll interval."""

from __future__ import annotations

from PySide6.QtCore import QTimer
from PySide6.QtWidgets import (
    QCheckBox, QComboBox, QFormLayout, QGroupBox, QHBoxLayout, QLabel, QLineEdit, QMessageBox, QPushButton,
    QSpinBox, QVBoxLayout, QWidget,
)

from ...middleware import protocol
from ..common import APP_NAME


class ConfigTab:
    """Part of MainWindow (a mixin): uses the widgets and state the other parts create."""

    def _build_config_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)

        self.network_box = QGroupBox("Wi-Fi và broker MQTT (chỉ đổi được qua USB, áp dụng sau khi khởi động lại)")
        form = QFormLayout(self.network_box)
        ssid_row = QHBoxLayout()
        self.wifi_ssid = QComboBox()
        self.wifi_ssid.setEditable(True)
        self.wifi_ssid.setMinimumWidth(260)
        self.wifi_scan_button = QPushButton("Quét Wi-Fi")
        self.wifi_scan_button.clicked.connect(self._scan_wifi)
        ssid_row.addWidget(self.wifi_ssid, 1)
        ssid_row.addWidget(self.wifi_scan_button)
        self.wifi_password = QLineEdit()
        self.wifi_password.setEchoMode(QLineEdit.Password)
        self.wifi_open = QCheckBox("Mạng không có mật khẩu")
        self.mqtt_uri = QLineEdit()
        self.mqtt_uri.setPlaceholderText("mqtt://103.56.160.173:1883")
        self.device_user = QLineEdit()
        self.device_password = QLineEdit()
        self.device_password.setEchoMode(QLineEdit.Password)
        self.device_no_password = QCheckBox("Broker không cần mật khẩu")
        show = QCheckBox("Hiện mật khẩu đang gõ")
        show.toggled.connect(lambda on: [field.setEchoMode(QLineEdit.Normal if on else QLineEdit.Password)
                                         for field in (self.wifi_password, self.device_password)])
        form.addRow("Tên mạng (SSID)", ssid_row)
        form.addRow("Mật khẩu Wi-Fi", self.wifi_password)
        form.addRow("", self.wifi_open)
        form.addRow("Broker URI", self.mqtt_uri)
        form.addRow("Tài khoản MQTT", self.device_user)
        form.addRow("Mật khẩu MQTT", self.device_password)
        form.addRow("", self.device_no_password)
        form.addRow("", show)
        self.network_note = QLabel()
        self.network_note.setWordWrap(True)
        form.addRow(self.network_note)
        layout.addWidget(self.network_box)

        general = QGroupBox("Chung (đổi được cả qua MQTT, áp dụng ngay)")
        form = QFormLayout(general)
        self.building = QLineEdit()
        self.building.setMaxLength(32)
        self.building.setPlaceholderText("ví dụ building_1")
        self.station = QLineEdit()
        self.station.setMaxLength(32)
        self.station.setPlaceholderText("ví dụ T1-01: trạm (board) này trong tòa")
        self.poll_s = QSpinBox()
        self.poll_s.setRange(protocol.POLL_MIN_MS // 1000, protocol.POLL_MAX_MS // 1000)
        self.poll_s.setSuffix(" giây")
        self.auto_assign = QCheckBox("Tự gán địa chỉ cho đồng hồ mới (địa chỉ 1) thay đồng hồ điện bị mất")
        form.addRow("Mã tòa", self.building)
        form.addRow("Mã trạm", self.station)
        station_note = QLabel("Tòa + trạm để người và server nhận ra board; gửi kèm mọi bản ghi. Mã thiết bị "
                              "(theo MAC) không đổi và vẫn là định danh trên broker.")
        station_note.setWordWrap(True)
        station_note.setStyleSheet("color: #555")
        form.addRow(station_note)
        form.addRow("Chu kỳ đọc", self.poll_s)
        form.addRow("", self.auto_assign)
        layout.addWidget(general)

        buttons = QHBoxLayout()
        load = QPushButton("Đọc từ board")
        load.clicked.connect(self.refresh_config)
        save = QPushButton("Lưu xuống board")
        save.setDefault(True)
        save.clicked.connect(self._save_config)
        buttons.addWidget(load)
        buttons.addStretch(1)
        buttons.addWidget(save)
        layout.addLayout(buttons)
        layout.addStretch(1)
        return tab

    def refresh_config(self) -> None:
        self.client.call("config_get", self._on_config)

    def _on_config(self, reply: dict) -> None:
        if not self._check(reply, "Đọc cấu hình"):
            return
        config = reply.get("config") or {}
        self.config = config
        self.wifi_ssid.setEditText(config.get("wifi_ssid", ""))
        self.wifi_password.clear()
        self.wifi_password.setPlaceholderText("đã đặt, để trống = giữ nguyên" if config.get("wifi_password_set")
                                              else "chưa đặt")
        self.wifi_open.setChecked(False)
        self.mqtt_uri.setText(config.get("mqtt_uri", ""))
        self.device_user.setText(config.get("mqtt_user", ""))
        self.device_password.clear()
        self.device_password.setPlaceholderText("đã đặt, để trống = giữ nguyên" if config.get("mqtt_password_set")
                                                else "chưa đặt")
        self.device_no_password.setChecked(False)
        self.building.setText(config.get("building", ""))
        self.station.setText(config.get("station", ""))
        self.poll_s.setValue(max(self.poll_s.minimum(), int(config.get("poll_ms", 10000)) // 1000))
        self.auto_assign.setChecked(bool(config.get("auto_assign")))
        if "meters" in reply:
            self._show_meters(reply["meters"])
        if reply.get("restart_required"):
            self._status("Cấu hình Wi-Fi/broker mới đã lưu, chờ khởi động lại board để áp dụng")

    def _scan_wifi(self) -> None:
        self.wifi_scan_button.setEnabled(False)
        self.wifi_scan_button.setText("Đang quét…")
        self.client.call("wifi_scan", self._on_wifi_scan)

    def _on_wifi_scan(self, reply: dict) -> None:
        self.wifi_scan_button.setEnabled(self.client.mode == "usb")
        self.wifi_scan_button.setText("Quét Wi-Fi")
        if not self._check(reply, "Quét Wi-Fi"):
            return
        current = self.wifi_ssid.currentText()
        self.wifi_ssid.clear()
        networks = reply.get("networks", [])
        for network in networks:
            lock = "" if network.get("auth") == "open" else " 🔒"
            self.wifi_ssid.addItem(f"{network['ssid']}   ({protocol.format_rssi(network.get('rssi'))}{lock})",
                                   network["ssid"])
        self.wifi_ssid.setEditText(current)
        self.wifi_ssid.showPopup()
        self._status(f"Thấy {len(networks)} mạng 2.4 GHz (ESP32 không thấy mạng 5 GHz)")

    def _ssid_text(self) -> str:
        index = self.wifi_ssid.findText(self.wifi_ssid.currentText())
        if index >= 0 and self.wifi_ssid.itemData(index):
            return str(self.wifi_ssid.itemData(index))
        return self.wifi_ssid.currentText().strip()

    def _save_config(self) -> None:
        params: dict = {
            "building": self.building.text().strip(),
            "station": self.station.text().strip(),
            "poll_ms": self.poll_s.value() * 1000,
            "auto_assign": self.auto_assign.isChecked(),
        }
        if self.client.mode == "usb":
            params["wifi_ssid"] = self._ssid_text()
            params["mqtt_uri"] = self.mqtt_uri.text().strip()
            params["mqtt_user"] = self.device_user.text().strip()
            if self.wifi_open.isChecked():
                params["wifi_password"] = ""
            elif self.wifi_password.text():
                if len(self.wifi_password.text()) < 8:
                    self._status("Mật khẩu Wi-Fi phải từ 8 ký tự", error=True)
                    return
                params["wifi_password"] = self.wifi_password.text()
            if self.device_no_password.isChecked():
                params["mqtt_password"] = ""
            elif self.device_password.text():
                params["mqtt_password"] = self.device_password.text()
            uri = params["mqtt_uri"]
            if uri and not uri.startswith(("mqtt://", "mqtts://")):
                self._status("Broker URI phải bắt đầu bằng mqtt:// hoặc mqtts://", error=True)
                return
        clash = [device for device, entry in self.devices.items()
                 if device != self.client.device_id and params["station"]
                 and (entry.get("config") or {}).get("building") == params["building"]
                 and (entry.get("config") or {}).get("station") == params["station"]]
        if clash and QMessageBox.question(
                self, APP_NAME, f"Board {', '.join(clash)} đã dùng tòa {params['building']} / trạm "
                f"{params['station']}. Vẫn lưu?") != QMessageBox.Yes:
            return
        self.client.call("config_set", self._on_saved, **params)

    def _on_saved(self, reply: dict) -> None:
        if not self._check(reply, "Lưu cấu hình"):
            return
        self._status("Đã lưu cấu hình xuống board")
        if reply.get("restart_required"):
            answer = QMessageBox.question(self, APP_NAME, "Đã lưu Wi-Fi / broker mới. Board cần khởi động lại để "
                                                          "dùng cấu hình này. Khởi động lại ngay?")
            if answer == QMessageBox.Yes:
                self.client.call("restart", lambda r: self._check(r, "Khởi động lại"))
                QTimer.singleShot(6000, self.refresh_info)
        self.refresh_config()
        self.refresh_info()
