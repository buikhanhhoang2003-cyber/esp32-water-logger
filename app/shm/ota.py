"""Firmware files for the "ota" command: their SHA-256, and a small HTTP server on this PC so a
board on the same network can download a file without any other server."""

from __future__ import annotations

import hashlib
import os
import socket
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ESP_IMAGE_MAGIC = 0xE9
# esp_app_desc_t follows the image header (24 bytes) and the first segment header (8 bytes).
APP_DESC_OFFSET = 32
APP_DESC_MAGIC = 0xABCD5432


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as file:
        for block in iter(lambda: file.read(65536), b""):
            digest.update(block)
    return digest.hexdigest()


def image_version(path: str) -> str | None:
    """The version built into an ESP-IDF application image (firmware/version.txt), or None."""
    try:
        with open(path, "rb") as file:
            head = file.read(APP_DESC_OFFSET + 48)
    except OSError:
        return None
    if len(head) < APP_DESC_OFFSET + 48 or \
            int.from_bytes(head[APP_DESC_OFFSET:APP_DESC_OFFSET + 4], "little") != APP_DESC_MAGIC:
        return None
    version = head[APP_DESC_OFFSET + 16:APP_DESC_OFFSET + 48].split(b"\0", 1)[0]
    return version.decode("ascii", errors="replace") or None


def check_image(path: str) -> str | None:
    """None when the file looks like an ESP32 app image, else why not."""
    try:
        with open(path, "rb") as file:
            head = file.read(1)
        size = os.path.getsize(path)
    except OSError as exc:
        return str(exc)
    if not head or head[0] != ESP_IMAGE_MAGIC:
        return "không phải file firmware ESP32 (.bin của ứng dụng, ví dụ build/water_logger.bin)"
    if size > 0x180000:
        return "file lớn hơn phân vùng ứng dụng 1.5 MB"
    return None


def firmware_url(base: str, path: str) -> str:
    """`base` as typed; a folder ending in "/" gets the name dev.bat fw-upload gives the file."""
    version = image_version(path)
    if base.endswith("/") and version:
        return f"{base}water_logger_{version}.bin"
    return base


def check_url(url: str, size: int) -> tuple[bool, str]:
    """Asks the server for the file before a board does. (False, why) when the server clearly does
    not have this file; (True, note) otherwise, also when this PC cannot reach it (a board may)."""
    import urllib.error
    import urllib.request

    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *args, **kwargs):
            return None

    request = urllib.request.Request(url, method="HEAD")
    try:
        with urllib.request.build_opener(NoRedirect).open(request, timeout=6) as response:
            length = response.headers.get("Content-Length")
    except urllib.error.HTTPError as exc:
        if 300 <= exc.code < 400:
            return False, (f"server chuyển {url} sang {exc.headers.get('Location')}: chưa phục vụ thư mục firmware "
                           f"qua HTTP (chạy dev.bat fw-upload), hoặc dùng đúng URL đích")
        return False, f"server trả HTTP {exc.code} cho {url} (chưa đưa file lên? dev.bat fw-upload)"
    except (urllib.error.URLError, OSError) as exc:
        return True, f"máy này không kiểm tra được {url} ({getattr(exc, 'reason', exc)}); vẫn gửi lệnh cho board"
    if length is not None and length.isdigit() and int(length) != size:
        return False, f"file trên server ({int(length)} byte) khác file đã chọn ({size} byte)"
    return True, "server có file"


def local_ip_towards(address: str | None) -> str:
    """The address of this PC on the network that reaches `address` (no packet is sent)."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect((address or "8.8.8.8", 80))
        return probe.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        probe.close()


def parse_range(header: str | None, size: int) -> int | None:
    """First byte of "bytes=N-" when N is inside the file, else None (send the whole file)."""
    if not header or not header.startswith("bytes=") or not header.endswith("-"):
        return None
    try:
        start = int(header[len("bytes="):-1])
    except ValueError:
        return None
    return start if 0 <= start < size else None


class FileServer:
    """Serves one file at http://<this PC>:<port>/<file name> until stopped."""

    def __init__(self):
        self._httpd: ThreadingHTTPServer | None = None
        self.path = ""
        self.port = 0
        self.requests: list[str] = []

    @property
    def running(self) -> bool:
        return self._httpd is not None

    def start(self, path: str, port: int) -> str:
        """Returns the URL path ("/water_logger.bin")."""
        self.stop()
        name = os.path.basename(path)
        server = self

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802 (http.server API)
                server.requests.append(f"{self.client_address[0]} {self.path}")
                if self.path != "/" + name:
                    self.send_error(404)
                    return
                try:
                    with open(path, "rb") as file:
                        data = file.read()
                except OSError:
                    self.send_error(500)
                    return
                # "Range: bytes=N-": the board continues a broken download from byte N.
                start = parse_range(self.headers.get("Range"), len(data))
                if start is None:
                    self.send_response(200)
                    start = 0
                else:
                    self.send_response(206)
                    self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(data) - start))
                self.end_headers()
                self.wfile.write(data[start:])

            def log_message(self, *args):
                pass

        self._httpd = ThreadingHTTPServer(("0.0.0.0", port), Handler)
        self.path = path
        self.port = self._httpd.server_address[1]
        threading.Thread(target=self._httpd.serve_forever, name="ota-file-server", daemon=True).start()
        return "/" + name

    def stop(self) -> None:
        if self._httpd is not None:
            self._httpd.shutdown()
            self._httpd.server_close()
        self._httpd = None
