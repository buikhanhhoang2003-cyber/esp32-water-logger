"""Tab "Số liệu": readings of the last cycle."""

from __future__ import annotations

import time

from PySide6.QtWidgets import QHBoxLayout, QLabel, QPushButton, QVBoxLayout, QWidget

from ..common import STATUS_LABELS, TYPE_LABELS, cell, make_table, with_unit


class ReadingsTab:
    """Part of MainWindow (a mixin): uses the widgets and state the other parts create."""

    def _build_readings_tab(self) -> QWidget:
        tab = QWidget()
        layout = QVBoxLayout(tab)
        self.readings_table = make_table(["Loại", "Địa chỉ", "Trạng thái", "Điện áp", "Dòng", "Công suất",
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
                with_unit(meter.get("voltage_v"), "V") if "voltage_v" in meter else "",
                with_unit(meter.get("current_a"), "A") if "current_a" in meter else "",
                with_unit(meter.get("power_w"), "W") if "power_w" in meter else "",
                with_unit(meter.get("energy_kwh"), "kWh") if "energy_kwh" in meter else "",
                with_unit(meter.get("total_m3"), "m³") if "total_m3" in meter else "",
                with_unit(meter.get("flow_m3h"), "m³/h") if "flow_m3h" in meter else "",
            ]
            for column, value in enumerate(values):
                self.readings_table.setItem(row, column, cell(value, align_right=column >= 3))
        self.readings_note.setText(f"Số liệu chu kỳ đọc gần nhất{f' ({ts})' if ts else ''}, cập nhật {time.strftime('%H:%M:%S')}.")
        self._show_meters(self.meters)
