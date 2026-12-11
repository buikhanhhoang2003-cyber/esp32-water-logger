"""Smart Home Monitor: main window."""

from __future__ import annotations

import time

from PySide6.QtCore import QSettings, QTimer
from PySide6.QtGui import QBrush, QColor
from PySide6.QtWidgets import (
    QAbstractItemView, QApplication, QCheckBox, QComboBox, QFormLayout, QGridLayout, QGroupBox, QHBoxLayout,
    QLabel, QLineEdit, QMainWindow, QPushButton, QSpinBox, QSplitter, QStatusBar, QTabWidget, QVBoxLayout,
    QWidget,
)

from ..hardware.usb import UsbLink, list_serial_ports
from ..middleware import ota, protocol
from ..middleware.client import DeviceClient
from ..middleware.mqtt_link import MqttLink
from .common import APP_NAME, cell, make_table
from .tabs.config_tab import ConfigTab
from .tabs.log_tab import LogTab
from .tabs.meter_tab import MeterTab
from .tabs.ota_tab import OtaTab
from .tabs.overview_tab import OverviewTab
from .tabs.readings_tab import ReadingsTab


class MainWindow(OverviewTab, ConfigTab, MeterTab, ReadingsTab, OtaTab, LogTab, QMainWindow):
    """Connection panel on the left (USB, broker, boards seen over MQTT), the selected board's
    tabs on the right. Each tab is a mixin in tabs/."""

    def __init__(self):
        super().__init__()
        self.setWindowTitle(APP_NAME)
        self.resize(1180, 760)
        self.settings = QSettings("Logsigt", "SmartHomeMonitor")
        self.usb = UsbLink()
        self.mqtt = MqttLink()
        self.client = DeviceClient(self.usb, self.mqtt)
        self.devices: dict[str, dict] = {}     # MQTT: device_id -> {"status","config","heartbeat","readings","seen"}
        self.meters: list[dict] = []           # list of the selected board
        self.readings: dict[int, dict] = {}    # address -> last reading
        self.config: dict = {}
        self.scan_watch = QTimer(self)
        self.scan_watch.setInterval(3000)
        self.scan_watch.timeout.connect(self._poll_scan)
        self.auto_timer = QTimer(self)
        self.auto_timer.setInterval(5000)
        self.auto_timer.timeout.connect(self._auto_refresh)
        self.file_server = ota.FileServer()
        # While a board downloads an update it answers nothing: the app only waits for the
        # {"cmd":"ota","event":...} report, then watches the restart with info.
        self.ota_busy: dict[str, float] = {}   # device downloading ("usb" over USB) -> since (monotonic)
        self.ota_watch = QTimer(self)
        self.ota_watch.setInterval(3000)
        self.ota_watch.timeout.connect(self.refresh_info)

        splitter = QSplitter()
        splitter.addWidget(self._build_connection_panel())
        splitter.addWidget(self._build_device_panel())
        splitter.setStretchFactor(1, 1)
        splitter.setSizes([340, 840])
        self.setCentralWidget(splitter)
        self.setStatusBar(QStatusBar())

        self.usb.log.connect(lambda line: self._append_log(line))
        self.usb.closed.connect(self._usb_lost)
        self.mqtt.log.connect(lambda line: self._append_log(line, mqtt=True))
        self.mqtt.state.connect(self._mqtt_state)
        self.mqtt.device_update.connect(self._device_update)
        self.client.target_changed.connect(self._target_changed)
        self.client.event.connect(self._on_event)
        self._refresh_ports()
        self._target_changed("", "")

    # ------------------------------------------------------------------ layout

    def _build_connection_panel(self) -> QWidget:
        panel = QWidget()
        layout = QVBoxLayout(panel)

        usb_box = QGroupBox("USB (cấu hình đầy đủ, kể cả Wi-Fi)")
        usb_layout = QGridLayout(usb_box)
        self.port_combo = QComboBox()
        self.port_refresh = QPushButton("↻")
        self.port_refresh.setFixedWidth(32)
        self.port_refresh.setToolTip("Tìm lại cổng COM")
        self.port_refresh.clicked.connect(self._refresh_ports)
        self.usb_button = QPushButton("Kết nối")
        self.usb_button.clicked.connect(self._toggle_usb)
        self.usb_status = QLabel("Chưa kết nối")
        usb_layout.addWidget(self.port_combo, 0, 0)
        usb_layout.addWidget(self.port_refresh, 0, 1)
        usb_layout.addWidget(self.usb_button, 1, 0, 1, 2)
        usb_layout.addWidget(self.usb_status, 2, 0, 1, 2)
        layout.addWidget(usb_box)

        mqtt_box = QGroupBox("MQTT (quản lý từ xa)")
        form = QFormLayout(mqtt_box)
        self.mqtt_host = QLineEdit(self.settings.value("mqtt/host", ""))
        self.mqtt_host.setPlaceholderText("IP hoặc tên máy broker")
        self.mqtt_port = QSpinBox()
        self.mqtt_port.setRange(1, 65535)
        self.mqtt_port.setValue(int(self.settings.value("mqtt/port", 1883)))
        self.mqtt_user = QLineEdit(self.settings.value("mqtt/user", "admin"))
        self.mqtt_password = QLineEdit()
        self.mqtt_password.setEchoMode(QLineEdit.Password)
        self.mqtt_password.setPlaceholderText("mật khẩu tài khoản admin")
        self.mqtt_tls = QCheckBox("TLS (mqtts)")
        self.mqtt_tls.setChecked(self.settings.value("mqtt/tls", "false") == "true")
        self.mqtt_button = QPushButton("Kết nối broker")
        self.mqtt_button.clicked.connect(self._toggle_mqtt)
        self.mqtt_status = QLabel("Chưa kết nối")
        self.mqtt_status.setWordWrap(True)
        form.addRow("Broker", self.mqtt_host)
        form.addRow("Cổng", self.mqtt_port)
        form.addRow("Tài khoản", self.mqtt_user)
        form.addRow("Mật khẩu", self.mqtt_password)
        form.addRow("", self.mqtt_tls)
        form.addRow(self.mqtt_button)
        form.addRow(self.mqtt_status)
        layout.addWidget(mqtt_box)

        self.device_table = make_table(["Thiết bị", "Trạng thái", "Tòa", "Trạm", "Đồng hồ"])
        self.device_table.setSelectionMode(QAbstractItemView.SingleSelection)
        self.device_table.itemSelectionChanged.connect(self._device_selected)
        layout.addWidget(QLabel("Các board thấy qua MQTT (chọn để quản lý):"))
        layout.addWidget(self.device_table, 1)
        return panel

    def _build_device_panel(self) -> QWidget:
        panel = QWidget()
        layout = QVBoxLayout(panel)
        header = QHBoxLayout()
        self.target_label = QLabel()
        font = self.target_label.font()
        font.setPointSize(font.pointSize() + 2)
        font.setBold(True)
        self.target_label.setFont(font)
        self.auto_refresh = QCheckBox("Tự cập nhật 5 s")
        self.auto_refresh.toggled.connect(lambda on: self.auto_timer.start() if on else self.auto_timer.stop())
        header.addWidget(self.target_label, 1)
        header.addWidget(self.auto_refresh)
        layout.addLayout(header)

        self.tabs = QTabWidget()
        self.tabs.addTab(self._build_overview_tab(), "Tổng quan")
        self.tabs.addTab(self._build_config_tab(), "Cấu hình")
        self.tabs.addTab(self._build_meter_tab(), "Đồng hồ RS485")
        self.tabs.addTab(self._build_readings_tab(), "Số liệu")
        self.tabs.addTab(self._build_ota_tab(), "Cập nhật firmware")
        self.tabs.addTab(self._build_log_tab(), "Log")
        layout.addWidget(self.tabs, 1)
        return panel

    # ------------------------------------------------------------------ helpers

    def _status(self, text: str, error: bool = False) -> None:
        self.statusBar().showMessage(text, 0 if error else 8000)
        self.statusBar().setStyleSheet("color: #c0392b" if error else "")

    def _check(self, reply: dict, action: str) -> bool:
        if reply.get("ok"):
            return True
        self._status(f"{action}: {protocol.describe_error(reply)}", error=True)
        return False

    # ------------------------------------------------------------------ connection

    def _refresh_ports(self) -> None:
        current = self.port_combo.currentData()
        self.port_combo.clear()
        try:
            ports = list_serial_ports()
        except ImportError:
            ports = []
            self._status("Thiếu thư viện pyserial: python -m pip install pyserial", error=True)
        for device, description in ports:
            self.port_combo.addItem(f"{device}  {description}", device)
        preferred = current or self.settings.value("usb/port", "")
        index = self.port_combo.findData(preferred)
        if index < 0:
            index = next((i for i, (_, d) in enumerate(ports)
                          if any(k in d.upper() for k in ("CH34", "CP210", "USB-SERIAL", "UART"))), 0)
        if ports:
            self.port_combo.setCurrentIndex(index)

    def _toggle_usb(self) -> None:
        if self.usb.is_open:
            self.usb.close()
            self.usb_button.setText("Kết nối")
            self.usb_status.setText("Chưa kết nối")
            if self.client.mode == "usb":
                self.client.clear()
            return
        port = self.port_combo.currentData()
        if not port:
            self._status("Không có cổng COM: cắm board vào USB rồi bấm ↻", error=True)
            return
        try:
            self.usb.open(port)
        except Exception as exc:
            self._status(f"Không mở được {port}: {exc} (cổng đang bị chương trình khác dùng?)", error=True)
            return
        self.settings.setValue("usb/port", port)
        self.usb_button.setText("Ngắt kết nối")
        self.usb_status.setText(f"Đã mở {port}, đang hỏi board…")
        self.device_table.clearSelection()
        self.client.use_usb(port)
        self.refresh_all()

    def _usb_lost(self, reason: str) -> None:
        self.usb_button.setText("Kết nối")
        self.usb_status.setText(reason)
        if self.client.mode == "usb":
            self.client.clear()
        self._status(reason, error=True)

    def _toggle_mqtt(self) -> None:
        if self.mqtt.is_open:
            self.mqtt.close()
            self.mqtt_button.setText("Kết nối broker")
            self.mqtt_status.setText("Chưa kết nối")
            if self.client.mode == "mqtt":
                self.client.clear()
            return
        host = self.mqtt_host.text().strip()
        if not host:
            self._status("Nhập địa chỉ broker", error=True)
            return
        for key, value in (("mqtt/host", host), ("mqtt/port", self.mqtt_port.value()),
                           ("mqtt/user", self.mqtt_user.text().strip()),
                           ("mqtt/tls", "true" if self.mqtt_tls.isChecked() else "false")):
            self.settings.setValue(key, value)
        try:
            self.mqtt.open(host, self.mqtt_port.value(), self.mqtt_user.text().strip(),
                           self.mqtt_password.text(), self.mqtt_tls.isChecked())
        except ImportError:
            self._status("Thiếu thư viện paho-mqtt: python -m pip install paho-mqtt", error=True)
            return
        except Exception as exc:
            self._status(f"Không kết nối được broker: {exc}", error=True)
            return
        self.mqtt_button.setText("Ngắt broker")
        self.mqtt_status.setText("Đang kết nối…")

    def _mqtt_state(self, connected: bool, message: str) -> None:
        self.mqtt_status.setText(message)
        if not connected and "từ chối" in message:
            self._status(message + " (kiểm tra tài khoản admin)", error=True)

    def _device_update(self, device_id: str, kind: str, document) -> None:
        entry = self.devices.setdefault(device_id, {})
        entry[kind] = document
        entry["seen"] = time.time()
        self._refresh_device_table()
        if self.client.mode == "mqtt" and self.client.device_id == device_id:
            if kind == "config":
                self._show_meters(document.get("meters", []))
            elif kind == "readings":
                self._show_readings(document.get("meters", []), document.get("ts"))

    def _duplicate_names(self) -> dict[tuple[str, str], list[str]]:
        """(building, station) given to more than one board."""
        names: dict[tuple[str, str], list[str]] = {}
        for device_id, entry in self.devices.items():
            config = entry.get("config") or {}
            key = (config.get("building") or "", config.get("station") or "")
            if key[1]:
                names.setdefault(key, []).append(device_id)
        return {key: devices for key, devices in names.items() if len(devices) > 1}

    def _refresh_device_table(self) -> None:
        selected = self.client.device_id if self.client.mode == "mqtt" else None
        duplicates = self._duplicate_names()
        clashing = {device for devices in duplicates.values() for device in devices}
        self.device_table.blockSignals(True)
        self.device_table.setRowCount(0)
        for device_id in sorted(self.devices):
            entry = self.devices[device_id]
            online = (entry.get("status") or {}).get("online")
            config = entry.get("config") or {}
            row = self.device_table.rowCount()
            self.device_table.insertRow(row)
            values = [device_id, "online" if online else "offline" if online is False else "?",
                      config.get("building", ""), config.get("station") or "",
                      len(config.get("meters", [])) if config else ""]
            for column, value in enumerate(values):
                item = cell(value)
                if device_id in clashing:
                    item.setForeground(QBrush(QColor("#c0392b")))
                    item.setToolTip("Tòa + trạm trùng với board khác")
                self.device_table.setItem(row, column, item)
            if device_id == selected:
                self.device_table.selectRow(row)
        self.device_table.blockSignals(False)
        if duplicates:
            text = "; ".join(f"{b or '?'} / {s}: {', '.join(sorted(d))}" for (b, s), d in duplicates.items())
            self.mqtt_status.setText(f"Đã kết nối broker. TRÙNG tòa/trạm: {text}")

    def _device_selected(self) -> None:
        rows = self.device_table.selectionModel().selectedRows()
        if not rows:
            return
        device_id = self.device_table.item(rows[0].row(), 0).text()
        self.client.use_mqtt(device_id)
        config = (self.devices.get(device_id) or {}).get("config")
        if config:
            self._show_meters(config.get("meters", []))
        self.refresh_all()

    def _target_changed(self, mode: str, target: str) -> None:
        if mode == "usb":
            self.target_label.setText(f"Board qua USB ({target})")
        elif mode == "mqtt":
            self.target_label.setText(f"{target} qua MQTT")
        else:
            self.target_label.setText("Chưa chọn board: kết nối USB hoặc chọn board trong danh sách MQTT")
        usb = mode == "usb"
        for widget in (self.wifi_ssid, self.wifi_scan_button, self.wifi_password, self.wifi_open, self.mqtt_uri,
                       self.device_user, self.device_password, self.device_no_password):
            widget.setEnabled(usb)
        self.factory_button.setEnabled(usb)
        self.network_note.setText("" if usb else "Đang quản lý qua MQTT: Wi-Fi và broker chỉ đổi được khi cắm USB.")
        self.meters = []
        self.readings = {}
        self.meter_table.setRowCount(0)
        self.readings_table.setRowCount(0)
        for label in self.info_labels.values():
            label.setText("—")

    # ------------------------------------------------------------------ refresh

    def refresh_all(self) -> None:
        self.refresh_info()
        self.refresh_config()
        self.refresh_meters()
        self.refresh_readings()

    def _auto_refresh(self) -> None:
        if not self.client.has_target or self._target_updating():
            return
        self.refresh_info()
        self.refresh_readings()

    def closeEvent(self, event) -> None:
        self.file_server.stop()
        self.usb.close()
        self.mqtt.close()
        super().closeEvent(event)


def run(argv: list[str]) -> int:
    app = QApplication(argv)
    app.setApplicationName(APP_NAME)
    window = MainWindow()
    window.show()
    return app.exec()
