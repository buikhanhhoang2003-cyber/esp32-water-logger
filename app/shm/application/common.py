"""Pieces every part of the window shares: names shown to the user, table helpers."""

from __future__ import annotations

import os

from PySide6.QtCore import Qt
from PySide6.QtWidgets import QAbstractItemView, QHeaderView, QTableWidget, QTableWidgetItem

APP_NAME = "Smart Home Monitor"
# Where dev.bat build puts the firmware image (app/shm/application -> repository root).
FIRMWARE_BUILD = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..",
                                               "firmware", "build"))
TYPE_LABELS = {"electric": "Điện", "water": "Nước"}
STATUS_LABELS = {
    "ok": "OK", "simulated": "Giả lập", "timeout": "Không trả lời", "invalid_response": "Phản hồi lỗi",
    "rejected": "Từ chối", "error": "Lỗi", "pending": "Chưa đọc", "unsupported": "Chưa hỗ trợ",
}


def cell(text, align_right: bool = False) -> QTableWidgetItem:
    item = QTableWidgetItem("" if text is None else str(text))
    item.setFlags(item.flags() & ~Qt.ItemIsEditable)
    if align_right:
        item.setTextAlignment(Qt.AlignRight | Qt.AlignVCenter)
    return item


def with_unit(value, unit: str = "") -> str:
    if value is None:
        return "—"
    return f"{value:g}{(' ' + unit) if unit else ''}"


def make_table(headers: list[str]) -> QTableWidget:
    table = QTableWidget(0, len(headers))
    table.setHorizontalHeaderLabels(headers)
    table.verticalHeader().setVisible(False)
    table.setSelectionBehavior(QAbstractItemView.SelectRows)
    table.setEditTriggers(QAbstractItemView.NoEditTriggers)
    table.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
    table.setAlternatingRowColors(True)
    return table
