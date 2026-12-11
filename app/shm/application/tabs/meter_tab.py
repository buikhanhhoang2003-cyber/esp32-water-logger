"""Tab "Đồng hồ RS485": the meter list and the bus scan."""

from __future__ import annotations

import json

from PySide6.QtWidgets import (
    QComboBox, QDialog, QFileDialog, QGroupBox, QHBoxLayout, QLabel, QLineEdit, QMessageBox, QPushButton,
    QVBoxLayout, QWidget,
)

from ...middleware import protocol
from ..meter_dialog import MeterSpecDialog
from ..common import APP_NAME, STATUS_LABELS, TYPE_LABELS, cell, make_table


class MeterTab:
    """Part of MainWindow (a mixin): uses the widgets and state the other parts create."""

    def _build_meter_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        self.meter_table = make_table(["Loại", "Địa chỉ", "Trạng thái lần đọc cuối"])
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
            self.meter_table.setItem(row, 0, cell(TYPE_LABELS.get(meter["type"], meter["type"])))
            self.meter_table.setItem(row, 1, cell(meter["addr"], align_right=True))
            status = reading.get("status")
            self.meter_table.setItem(row, 2, cell(STATUS_LABELS.get(status, status or "—")))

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
