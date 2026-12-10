"""Smart Home Monitor: main window."""

from __future__ import annotations

import json
import os
import time

from PySide6.QtCore import QSettings, Qt, QTimer
from PySide6.QtGui import QBrush, QColor, QFont, QTextCursor
from PySide6.QtWidgets import (
    QAbstractItemView, QApplication, QCheckBox, QComboBox, QDialog, QDialogButtonBox, QFileDialog,
    QFormLayout, QGridLayout, QGroupBox, QHBoxLayout, QHeaderView, QLabel, QLineEdit, QMainWindow,
    QMessageBox, QPlainTextEdit, QProgressBar, QPushButton, QRadioButton, QSpinBox, QSplitter, QStatusBar,
    QTableWidget, QTableWidgetItem, QTabWidget, QVBoxLayout, QWidget,
)

from . import ota, protocol
from .client import DeviceClient
from .links import MqttLink, UsbLink, list_serial_ports

APP_NAME = "Smart Home Monitor"
# Longest an update may keep a board silent before the app asks it again.
OTA_SILENCE_S = 600
TYPE_LABELS = {"electric": "Điện", "water": "Nước"}
STATUS_LABELS = {
    "ok": "OK", "simulated": "Giả lập", "timeout": "Không trả lời", "invalid_response": "Phản hồi lỗi",
    "rejected": "Từ chối", "error": "Lỗi", "pending": "Chưa đọc", "unsupported": "Chưa hỗ trợ",
}


def _item(text, align_right: bool = False) -> QTableWidgetItem:
    item = QTableWidgetItem("" if text is None else str(text))
    item.setFlags(item.flags() & ~Qt.ItemIsEditable)
    if align_right:
        item.setTextAlignment(Qt.AlignRight | Qt.AlignVCenter)
    return item


def _number(value, unit: str = "") -> str:
    if value is None:
        return "—"
    return f"{value:g}{(' ' + unit) if unit else ''}"


def _table(headers: list[str]) -> QTableWidget:
    table = QTableWidget(0, len(headers))
    table.setHorizontalHeaderLabels(headers)
    table.verticalHeader().setVisible(False)
    table.setSelectionBehavior(QAbstractItemView.SelectRows)
    table.setEditTriggers(QAbstractItemView.NoEditTriggers)
    table.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
    table.setAlternatingRowColors(True)
    return table


class MeterSpecDialog(QDialog):
    """Edits the whole meter list as text: one line per type, addresses and ranges."""

    def __init__(self, parent, meters: list[dict]):
        super().__init__(parent)
        self.setWindowTitle("Cả danh sách đồng hồ")
        self.resize(520, 420)
        self.meters: list[dict] = []
        layout = QVBoxLayout(self)
        layout.addWidget(QLabel(
            "Mỗi dòng: loại đồng hồ rồi địa chỉ, cách nhau bằng dấu phẩy, có thể dùng khoảng.\n"
            "Ví dụ:\n    điện 11-20, 25\n    nước 51-60\n"
            "Địa chỉ 2-247 (địa chỉ 1 để dành cho đồng hồ mới), tối đa 32 đồng hồ.\n"
            "Danh sách này THAY THẾ toàn bộ danh sách trên board."))
        self.editor = QPlainTextEdit(protocol.meter_spec_text(meters))
        self.editor.setFont(QFont("Consolas", 11))
        layout.addWidget(self.editor)
        self.preview = QLabel()
        self.preview.setWordWrap(True)
        layout.addWidget(self.preview)
        buttons = QDialogButtonBox(QDialogButtonBox.Ok | QDialogButtonBox.Cancel)
        buttons.button(QDialogButtonBox.Ok).setText("Gửi xuống board")
        buttons.accepted.connect(self._accept)
        buttons.rejected.connect(self.reject)
        layout.addWidget(buttons)
        self.editor.textChanged.connect(self._update_preview)
        self._update_preview()

    def _update_preview(self) -> None:
        text = self.editor.toPlainText()
        if not text.strip():
            self.preview.setText("Danh sách trống: board sẽ không đọc đồng hồ nào.")
            return
        try:
            meters = protocol.parse_meter_spec(text)
        except ValueError as exc:
            self.preview.setText(f"<span style='color:#c0392b'>{exc}</span>")
            return
        electric = sum(1 for meter in meters if meter["type"] == "electric")
        self.preview.setText(f"{len(meters)} đồng hồ: {electric} điện, {len(meters) - electric} nước.")

    def _accept(self) -> None:
        text = self.editor.toPlainText()
        try:
            self.meters = protocol.parse_meter_spec(text) if text.strip() else []
        except ValueError as exc:
            QMessageBox.warning(self, APP_NAME, str(exc))
            return
        self.accept()


class MainWindow(QMainWindow):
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

        self.device_table = _table(["Thiết bị", "Trạng thái", "Tòa", "Trạm", "Đồng hồ"])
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

    def _build_overview_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        grid = QFormLayout()
        self.info_labels: dict[str, QLabel] = {}
        for key, label in [
            ("device_id", "Mã thiết bị"), ("firmware", "Firmware"), ("building", "Tòa / trạm"),
            ("uptime", "Thời gian chạy"), ("reset_reason", "Lý do khởi động"), ("ts", "Giờ trên board (UTC)"),
            ("wifi", "Wi-Fi"), ("ip", "Địa chỉ IP"), ("mqtt", "Broker MQTT"), ("queue", "Hàng đợi bản ghi"),
            ("bus", "Bus RS485"), ("scan", "Quét bus"), ("ota", "Firmware / cập nhật"), ("heap", "RAM trống"),
        ]:
            value = QLabel("—")
            value.setTextInteractionFlags(Qt.TextSelectableByMouse)
            value.setWordWrap(True)
            self.info_labels[key] = value
            grid.addRow(label + ":", value)
        layout.addLayout(grid)
        buttons = QHBoxLayout()
        refresh = QPushButton("Đọc lại")
        refresh.clicked.connect(self.refresh_info)
        restart = QPushButton("Khởi động lại board")
        restart.clicked.connect(self._restart)
        self.factory_button = QPushButton("Xóa cấu hình (về mặc định)")
        self.factory_button.clicked.connect(self._factory_reset)
        buttons.addWidget(refresh)
        buttons.addStretch(1)
        buttons.addWidget(restart)
        buttons.addWidget(self.factory_button)
        layout.addLayout(buttons)
        layout.addStretch(1)
        return tab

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

    def _build_meter_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        self.meter_table = _table(["Loại", "Địa chỉ", "Trạng thái lần đọc cuối"])
        layout.addWidget(self.meter_table, 1)

        add_row = QHBoxLayout()
        self.add_type = QComboBox()
        for kind in protocol.METER_TYPES:
            self.add_type.addItem(TYPE_LABELS[kind], kind)
        self.add_addresses = QLineEdit()
        self.add_addresses.setPlaceholderText("địa chỉ, ví dụ 12 hoặc 11-20, 25")
        self.add_addresses.returnPressed.connect(self._add_meters)
        add = QPushButton("Thêm")
        add.clicked.connect(self._add_meters)
        delete = QPushButton("Xóa dòng đã chọn")
        delete.clicked.connect(self._delete_meters)
        add_row.addWidget(QLabel("Thêm đồng hồ:"))
        add_row.addWidget(self.add_type)
        add_row.addWidget(self.add_addresses, 1)
        add_row.addWidget(add)
        add_row.addWidget(delete)
        layout.addLayout(add_row)

        bulk = QHBoxLayout()
        edit_all = QPushButton("Sửa cả danh sách…")
        edit_all.clicked.connect(self._edit_all)
        clear = QPushButton("Xóa hết")
        clear.clicked.connect(self._clear_meters)
        export = QPushButton("Lưu ra file…")
        export.clicked.connect(self._export_meters)
        import_ = QPushButton("Nạp từ file…")
        import_.clicked.connect(self._import_meters)
        reload_ = QPushButton("Đọc lại")
        reload_.clicked.connect(self.refresh_meters)
        for button in (edit_all, clear, export, import_):
            bulk.addWidget(button)
        bulk.addStretch(1)
        bulk.addWidget(reload_)
        layout.addLayout(bulk)

        scan_box = QGroupBox("Quét bus RS485 (kiểm tra các địa chỉ trong danh sách)")
        scan_layout = QHBoxLayout(scan_box)
        self.scan_button = QPushButton("Quét lại")
        self.scan_button.clicked.connect(self._start_scan)
        self.scan_label = QLabel("Board tự hỏi từng địa chỉ trong danh sách sau khi khởi động và khi danh sách "
                                 "thay đổi; danh sách trống thì không quét.")
        self.scan_label.setWordWrap(True)
        scan_layout.addWidget(self.scan_button)
        scan_layout.addWidget(self.scan_label, 1)
        layout.addWidget(scan_box)
        return tab

    def _build_readings_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        self.readings_table = _table(["Loại", "Địa chỉ", "Trạng thái", "Điện áp", "Dòng", "Công suất",
                                      "Điện năng", "Nước tổng", "Lưu lượng"])
        layout.addWidget(self.readings_table, 1)
        row = QHBoxLayout()
        self.readings_note = QLabel("Số liệu của chu kỳ đọc gần nhất trên board.")
        refresh = QPushButton("Đọc lại")
        refresh.clicked.connect(self.refresh_readings)
        row.addWidget(self.readings_note, 1)
        row.addWidget(refresh)
        layout.addLayout(row)
        return tab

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

    # ------------------------------------------------------------------ helpers

    def _status(self, text: str, error: bool = False) -> None:
        self.statusBar().showMessage(text, 0 if error else 8000)
        self.statusBar().setStyleSheet("color: #c0392b" if error else "")

    def _check(self, reply: dict, action: str) -> bool:
        if reply.get("ok"):
            return True
        self._status(f"{action}: {protocol.describe_error(reply)}", error=True)
        return False

    def _append_log(self, line: str, mqtt: bool = False) -> None:
        if self.log_pause.isChecked():
            return
        if mqtt and self.client.mode == "mqtt" and self.client.device_id and self.client.device_id not in line:
            return  # only the selected board's messages
        stamp = time.strftime("%H:%M:%S")
        self.log_view.appendPlainText(f"{stamp}  {line}")
        self.log_view.moveCursor(QTextCursor.End)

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
                item = _item(value)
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

    def _target_updating(self) -> bool:
        target = "usb" if self.client.mode == "usb" else self.client.device_id
        since = self.ota_busy.get(target)
        if since is not None and time.monotonic() - since > OTA_SILENCE_S:
            del self.ota_busy[target]   # no report: the board probably lost power; ask again
            since = None
        return since is not None

    def refresh_info(self) -> None:
        if self._target_updating():
            return
        self.client.call("info", self._on_info)

    def _on_info(self, reply: dict) -> None:
        if not self._check(reply, "Đọc thông tin board"):
            if self.client.mode == "usb":
                self.usb_status.setText("Board không trả lời lệnh")
            return
        name = " / ".join(part for part in (reply.get("building"), reply.get("station")) if part)
        suffix = f" — {name}" if name else ""
        if self.client.mode == "usb":
            self.usb_status.setText(f"Đã kết nối {reply.get('device_id')}")
            self.target_label.setText(f"{reply.get('device_id')}{suffix} qua USB ({self.usb.port})")
        elif self.client.mode == "mqtt":
            self.target_label.setText(f"{reply.get('device_id')}{suffix} qua MQTT")
        wifi = reply.get("wifi") or {}
        broker = reply.get("mqtt") or {}
        queue = reply.get("queue") or {}
        bus = reply.get("bus") or {}
        scan = bus.get("scan") or {}
        labels = self.info_labels
        labels["device_id"].setText(str(reply.get("device_id", "—")))
        labels["firmware"].setText(f"{reply.get('firmware', '—')} (ESP-IDF {reply.get('idf', '?')})")
        labels["building"].setText(f"{reply.get('building') or '—'} / {reply.get('station') or 'chưa đặt trạm'}")
        labels["uptime"].setText(f"{protocol.format_uptime(reply.get('uptime_s'))} (lần khởi động {reply.get('boot')})")
        labels["reset_reason"].setText(str(reply.get("reset_reason", "—")))
        labels["ts"].setText(str(reply.get("ts") or "chưa đồng bộ giờ (chưa có mạng)"))
        if not wifi.get("ssid"):
            labels["wifi"].setText("chưa cấu hình")
        else:
            state = f"đã kết nối, sóng {protocol.format_rssi(wifi.get('rssi'))}" if wifi.get("connected") else "đang kết nối…"
            labels["wifi"].setText(f"{wifi['ssid']}: {state}")
        labels["ip"].setText(str(wifi.get("ip") or "—"))
        if not broker.get("configured"):
            labels["mqtt"].setText("chưa cấu hình")
        else:
            labels["mqtt"].setText(f"{broker.get('uri')}: {'đã kết nối' if broker.get('connected') else 'chưa kết nối'}")
        if queue.get("ready"):
            labels["queue"].setText(f"{queue.get('pending')} bản ghi chờ gửi, bị mất {queue.get('dropped')}, "
                                    f"seq kế tiếp {queue.get('next_seq')}")
        else:
            labels["queue"].setText("không có phân vùng hàng đợi")
        new_meter = {"none": "không có", "waiting": "CÓ đồng hồ mới chờ gán địa chỉ",
                     "garbled": "nhiều đồng hồ mới cùng lúc (cắm từng cái)"}.get(bus.get("new_meter"), bus.get("new_meter"))
        labels["bus"].setText(f"{'hoạt động' if bus.get('ready') else 'LỖI khởi tạo RS485'}; "
                              f"{reply.get('meter_count', 0)} đồng hồ trong danh sách; địa chỉ 1: {new_meter}")
        self._show_scan(scan)
        self.board_firmware = reply.get("firmware") or ""
        self._show_ota(reply.get("ota") or {}, reply.get("firmware"))
        self._show_versions()
        labels["heap"].setText(f"{reply.get('free_heap', 0) // 1024} KB (thấp nhất {reply.get('min_free_heap', 0) // 1024} KB)")

    def _show_scan(self, scan: dict) -> None:
        found = [int(address) for address in scan.get("found", [])]
        missing = [int(address) for address in scan.get("missing", [])]
        if scan.get("done"):
            if not found and not missing:
                text = "bỏ qua: danh sách đồng hồ trống"
            elif missing:
                text = (f"xong: KHÔNG trả lời {', '.join(map(str, missing))}"
                        + (f"; trả lời {', '.join(map(str, found))}" if found else ""))
            else:
                text = f"xong: cả {len(found)} địa chỉ trong danh sách đều trả lời"
            self.scan_watch.stop()
        elif scan.get("next"):
            asked = len(found) + len(missing)
            text = f"đang quét, tới địa chỉ {scan['next']} ({asked} địa chỉ đã hỏi)" + (
                f"; không trả lời {', '.join(map(str, missing))}" if missing else "")
        else:
            text = "chưa quét"
        self.info_labels["scan"].setText(text)
        self.scan_label.setText("Quét bus: " + text)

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

    def refresh_meters(self) -> None:
        self.client.call("meter_list", self._on_meter_list)

    def _on_meter_list(self, reply: dict) -> None:
        if self._check(reply, "Đọc danh sách đồng hồ"):
            self._show_meters(reply.get("meters", []))

    def _show_meters(self, meters: list[dict]) -> None:
        self.meters = sorted(meters, key=lambda meter: meter.get("addr", 0))
        self.meter_table.setRowCount(0)
        for meter in self.meters:
            row = self.meter_table.rowCount()
            self.meter_table.insertRow(row)
            reading = self.readings.get(meter["addr"], {})
            self.meter_table.setItem(row, 0, _item(TYPE_LABELS.get(meter["type"], meter["type"])))
            self.meter_table.setItem(row, 1, _item(meter["addr"], align_right=True))
            status = reading.get("status")
            self.meter_table.setItem(row, 2, _item(STATUS_LABELS.get(status, status or "—")))

    def refresh_readings(self) -> None:
        self.client.call("readings", self._on_readings)

    def _on_readings(self, reply: dict) -> None:
        if self._check(reply, "Đọc số liệu"):
            self._show_readings(reply.get("meters", []), None)

    def _show_readings(self, meters: list[dict], ts) -> None:
        self.readings = {meter["addr"]: meter for meter in meters if "addr" in meter}
        self.readings_table.setRowCount(0)
        for meter in meters:
            row = self.readings_table.rowCount()
            self.readings_table.insertRow(row)
            status = meter.get("status")
            values = [
                TYPE_LABELS.get(meter.get("type"), meter.get("type")), meter.get("addr"),
                STATUS_LABELS.get(status, status),
                _number(meter.get("voltage_v"), "V") if "voltage_v" in meter else "",
                _number(meter.get("current_a"), "A") if "current_a" in meter else "",
                _number(meter.get("power_w"), "W") if "power_w" in meter else "",
                _number(meter.get("energy_kwh"), "kWh") if "energy_kwh" in meter else "",
                _number(meter.get("total_m3"), "m³") if "total_m3" in meter else "",
                _number(meter.get("flow_m3h"), "m³/h") if "flow_m3h" in meter else "",
            ]
            for column, value in enumerate(values):
                self.readings_table.setItem(row, column, _item(value, align_right=column >= 3))
        self.readings_note.setText(f"Số liệu chu kỳ đọc gần nhất{f' ({ts})' if ts else ''}, cập nhật {time.strftime('%H:%M:%S')}.")
        self._show_meters(self.meters)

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

    # ------------------------------------------------------------------ actions

    def _pick_firmware(self) -> None:
        start = self.ota_file.text() or os.path.join(os.path.dirname(__file__), "..", "..", "..", "firmware", "build")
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

    def _restart(self) -> None:
        if QMessageBox.question(self, APP_NAME, "Khởi động lại board?") != QMessageBox.Yes:
            return
        self.client.call("restart", lambda reply: self._check(reply, "Khởi động lại")
                         and self._status("Board đang khởi động lại…"))
        QTimer.singleShot(6000, self.refresh_all)

    def _factory_reset(self) -> None:
        if QMessageBox.warning(self, APP_NAME, "Xóa toàn bộ cấu hình đã lưu trên board (Wi-Fi, broker, danh sách "
                               "đồng hồ) và quay về giá trị lúc build firmware?",
                               QMessageBox.Yes | QMessageBox.No) != QMessageBox.Yes:
            return
        self.client.call("factory_reset", lambda reply: self._check(reply, "Xóa cấu hình")
                         and self._status("Đã xóa cấu hình, board đang khởi động lại…"))
        QTimer.singleShot(6000, self.refresh_all)

    def _meters_changed(self, reply: dict, action: str) -> None:
        if self._check(reply, action):
            self._show_meters(reply.get("meters", []))
            self._status(f"{action}: board đang có {len(self.meters)} đồng hồ")
            self.scan_watch.start()

    def _add_meters(self) -> None:
        try:
            addresses = protocol.parse_addresses(self.add_addresses.text())
        except ValueError as exc:
            self._status(str(exc), error=True)
            return
        kind = self.add_type.currentData()
        existing = {meter["addr"] for meter in self.meters}
        clash = [address for address in addresses if address in existing]
        if clash:
            self._status(f"Địa chỉ đã có trong danh sách: {', '.join(map(str, clash))}", error=True)
            return
        if len(addresses) == 1:
            self.client.call("meter_add", lambda reply: self._meters_changed(reply, "Thêm đồng hồ"),
                             type=kind, addr=addresses[0])
        else:
            meters = self.meters + [{"type": kind, "addr": address} for address in addresses]
            problem = protocol.check_meter_list(meters)
            if problem:
                self._status(problem, error=True)
                return
            self.client.call("meter_set_all", lambda reply: self._meters_changed(reply, "Thêm đồng hồ"),
                             meters=meters)
        self.add_addresses.clear()

    def _delete_meters(self) -> None:
        rows = sorted({index.row() for index in self.meter_table.selectionModel().selectedRows()})
        if not rows:
            self._status("Chọn dòng cần xóa trong bảng", error=True)
            return
        addresses = [self.meters[row]["addr"] for row in rows]
        if QMessageBox.question(self, APP_NAME, f"Xóa đồng hồ địa chỉ {', '.join(map(str, addresses))}?") != QMessageBox.Yes:
            return
        if len(addresses) == 1:
            self.client.call("meter_delete", lambda reply: self._meters_changed(reply, "Xóa đồng hồ"),
                             addr=addresses[0])
        else:
            meters = [meter for meter in self.meters if meter["addr"] not in addresses]
            self.client.call("meter_set_all", lambda reply: self._meters_changed(reply, "Xóa đồng hồ"),
                             meters=meters)

    def _edit_all(self) -> None:
        dialog = MeterSpecDialog(self, self.meters)
        if dialog.exec() == QDialog.Accepted:
            self.client.call("meter_set_all", lambda reply: self._meters_changed(reply, "Ghi cả danh sách"),
                             meters=dialog.meters)

    def _clear_meters(self) -> None:
        if QMessageBox.question(self, APP_NAME, "Xóa toàn bộ danh sách đồng hồ trên board?") != QMessageBox.Yes:
            return
        self.client.call("meter_set_all", lambda reply: self._meters_changed(reply, "Xóa hết"), meters=[])

    def _export_meters(self) -> None:
        path, _ = QFileDialog.getSaveFileName(self, "Lưu danh sách đồng hồ", "meters.json", "JSON (*.json)")
        if path:
            with open(path, "w", encoding="utf-8") as file:
                json.dump({"meters": self.meters}, file, ensure_ascii=False, indent=2)
            self._status(f"Đã lưu {len(self.meters)} đồng hồ vào {path}")

    def _import_meters(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Nạp danh sách đồng hồ", "", "JSON hoặc text (*.json *.txt)")
        if not path:
            return
        try:
            with open(path, encoding="utf-8") as file:
                meters = protocol.parse_meter_spec(file.read())
        except (OSError, ValueError) as exc:
            self._status(f"Không đọc được {path}: {exc}", error=True)
            return
        if QMessageBox.question(self, APP_NAME, f"Thay danh sách trên board bằng {len(meters)} đồng hồ trong file?") \
                == QMessageBox.Yes:
            self.client.call("meter_set_all", lambda reply: self._meters_changed(reply, "Nạp từ file"), meters=meters)

    def _start_scan(self) -> None:
        self.client.call("bus_scan", lambda reply: self._check(reply, "Quét bus") and self.scan_watch.start())

    def _poll_scan(self) -> None:
        if not self.client.has_target:
            self.scan_watch.stop()
            return
        self.refresh_info()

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
