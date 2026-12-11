"""Tab "Tổng quan": the board's info, restart, factory reset."""

from __future__ import annotations

from PySide6.QtCore import Qt, QTimer
from PySide6.QtWidgets import QFormLayout, QHBoxLayout, QLabel, QMessageBox, QPushButton, QVBoxLayout, QWidget

from ...middleware import protocol
from ..common import APP_NAME


class OverviewTab:
    """Part of MainWindow (a mixin): uses the widgets and state the other parts create."""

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
