"""Dialog that edits the whole meter list as text."""

from __future__ import annotations

from PySide6.QtGui import QFont
from PySide6.QtWidgets import QDialog, QDialogButtonBox, QLabel, QMessageBox, QPlainTextEdit, QVBoxLayout

from ..middleware import protocol
from .common import APP_NAME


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
