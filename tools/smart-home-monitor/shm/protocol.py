"""What the logger firmware understands, independent of USB, MQTT and the GUI.

Commands are JSON objects {"id": n, "cmd": "...", ...}; the reply echoes "id" and "cmd" and
carries "ok" plus "error" when it failed.

* USB: one line per command, '@' then the JSON. The board's log shares the port; its lines
  never start with '@', so every other line is log.
* MQTT: the command is published to <prefix>/cmd/<device_id>, the reply arrives on
  <prefix>/resp/<device_id>.
"""

from __future__ import annotations

import itertools
import json
import re
from dataclasses import dataclass

MARK = "@"
METER_TYPES = ("electric", "water")
MIN_ADDRESS = 2
MAX_ADDRESS = 247
MAX_METERS = 32
POLL_MIN_MS = 2000
POLL_MAX_MS = 3_600_000

# Commands the firmware refuses over MQTT.
USB_ONLY = {"wifi_scan", "factory_reset"}
NETWORK_KEYS = ("wifi_ssid", "wifi_password", "mqtt_uri", "mqtt_user", "mqtt_password")

_ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
_ids = itertools.count(1)


def next_id() -> int:
    return next(_ids)


def encode_usb(payload: dict) -> bytes:
    text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    return (MARK + text + "\n").encode("utf-8")


def encode_mqtt(payload: dict) -> bytes:
    return json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")


def parse_usb_line(raw: str) -> tuple[str, object]:
    """("reply", dict) for a reply line, ("log", text) for anything else."""
    line = _ANSI.sub("", raw).rstrip("\r\n")
    if line.startswith(MARK + "{"):
        try:
            value = json.loads(line[1:])
        except ValueError:
            return "log", line
        if isinstance(value, dict):
            return "reply", value
    return "log", line


def parse_addresses(text: str) -> list[int]:
    """'11-14, 20' -> [11, 12, 13, 14, 20]. Raises ValueError with a message for the user."""
    addresses: list[int] = []
    for item in re.split(r"[,\s;]+", text.strip()):
        if not item:
            continue
        match = re.fullmatch(r"(\d{1,3})(?:-(\d{1,3}))?", item)
        if not match:
            raise ValueError(f"'{item}' không phải địa chỉ hay khoảng địa chỉ (ví dụ 11 hoặc 11-20)")
        first = int(match.group(1))
        last = int(match.group(2) or first)
        if last < first:
            raise ValueError(f"Khoảng '{item}' bị ngược")
        for address in range(first, last + 1):
            if not MIN_ADDRESS <= address <= MAX_ADDRESS:
                raise ValueError(f"Địa chỉ {address} ngoài khoảng {MIN_ADDRESS}-{MAX_ADDRESS} "
                                 "(địa chỉ 1 để dành cho đồng hồ mới)")
            addresses.append(address)
    if not addresses:
        raise ValueError("Chưa nhập địa chỉ nào")
    return addresses


_TYPE_WORDS = {
    "electric": "electric", "dien": "electric", "điện": "electric", "e": "electric", "đ": "electric",
    "water": "water", "nuoc": "water", "nước": "water", "w": "water", "n": "water",
}


def parse_meter_spec(text: str) -> list[dict]:
    """Several lines such as 'điện 11-20' and 'nước 51,52', or the JSON list the app exports.

    Returns the meters sorted by address. Raises ValueError with a message for the user."""
    text = text.strip()
    if text.startswith("[") or text.startswith("{"):
        try:
            value = json.loads(text)
        except ValueError as exc:
            raise ValueError(f"JSON không hợp lệ: {exc}") from exc
        if isinstance(value, dict):
            value = value.get("meters")
        if not isinstance(value, list) or not all(isinstance(item, dict) for item in value):
            raise ValueError('JSON phải là danh sách [{"type": "electric", "addr": 11}, …]')
        meters = [{"type": item.get("type"), "addr": item.get("addr")} for item in value]
    else:
        meters = []
        for number, line in enumerate(text.splitlines(), start=1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            word, _, rest = line.partition(" ")
            kind = _TYPE_WORDS.get(word.lower())
            if kind is None:
                raise ValueError(f"Dòng {number}: đầu dòng phải là loại đồng hồ (điện / nước), gặp '{word}'")
            try:
                addresses = parse_addresses(rest)
            except ValueError as exc:
                raise ValueError(f"Dòng {number}: {exc}") from exc
            meters.extend({"type": kind, "addr": address} for address in addresses)
    problem = check_meter_list(meters)
    if problem:
        raise ValueError(problem)
    return sorted(meters, key=lambda meter: meter["addr"])


def meter_spec_text(meters: list[dict]) -> str:
    """The inverse of parse_meter_spec() for the text format, ranges merged."""
    lines = []
    for kind, word in (("electric", "điện"), ("water", "nước")):
        addresses = sorted(meter["addr"] for meter in meters if meter.get("type") == kind)
        if not addresses:
            continue
        parts = []
        start = previous = addresses[0]
        for address in addresses[1:] + [None]:
            if address is not None and address == previous + 1:
                previous = address
                continue
            parts.append(str(start) if start == previous else f"{start}-{previous}")
            if address is not None:
                start = previous = address
        lines.append(f"{word} {', '.join(parts)}")
    return "\n".join(lines)


def check_meter_list(meters: list[dict]) -> str | None:
    """Same rules as meter_list_check() in the firmware; None when valid."""
    if len(meters) > MAX_METERS:
        return f"Tối đa {MAX_METERS} đồng hồ trên một bus RS485"
    seen: set[int] = set()
    for meter in meters:
        if meter.get("type") not in METER_TYPES:
            return f"Loại đồng hồ không hợp lệ: {meter.get('type')!r}"
        address = meter.get("addr")
        if not isinstance(address, int) or not MIN_ADDRESS <= address <= MAX_ADDRESS:
            return f"Địa chỉ {address!r} ngoài khoảng {MIN_ADDRESS}-{MAX_ADDRESS}"
        if address in seen:
            return f"Địa chỉ {address} bị trùng"
        seen.add(address)
    return None


@dataclass(frozen=True)
class Topics:
    """MQTT topics of the firmware's default Kconfig values."""

    prefix: str = "water-logger"

    def command(self, device_id: str) -> str:
        return f"{self.prefix}/cmd/{device_id}"

    def response(self, device_id: str) -> str:
        return f"{self.prefix}/resp/{device_id}"

    @property
    def subscriptions(self) -> list[str]:
        return [f"{self.prefix}/status/+", f"{self.prefix}/config/+", f"{self.prefix}/resp/+",
                f"{self.prefix}/heartbeat", f"{self.prefix}/readings"]

    def classify(self, topic: str) -> tuple[str, str | None]:
        """("status"|"config"|"resp", device_id), ("heartbeat"|"readings", None) or ("other", None)."""
        parts = topic.split("/")
        base = self.prefix.split("/")
        if parts[:len(base)] != base:
            return "other", None
        rest = parts[len(base):]
        if len(rest) == 2 and rest[0] in ("status", "config", "resp", "cmd"):
            return rest[0], rest[1]
        if len(rest) == 1 and rest[0] in ("heartbeat", "readings"):
            return rest[0], None
        return "other", None


def describe_error(reply: dict) -> str:
    return str(reply.get("error") or "lỗi không rõ")


def format_rssi(rssi) -> str:
    if rssi is None:
        return "—"
    quality = "mạnh" if rssi >= -60 else "khá" if rssi >= -70 else "yếu" if rssi >= -80 else "rất yếu"
    return f"{rssi} dBm ({quality})"


_VERSION = re.compile(r"^V(\d{2})\.(\d{2})\.(\d{2})$")


def parse_version(text) -> tuple[int, int, int] | None:
    """(1, 2, 3) for "V01.02.03"; None for anything else (older firmware reported a git hash)."""
    match = _VERSION.match(str(text or "").strip())
    return tuple(int(part) for part in match.groups()) if match else None


def compare_versions(new, current) -> str:
    """How firmware `new` relates to `current`: "newer", "same", "older" or "unknown"."""
    a, b = parse_version(new), parse_version(current)
    if a is None or b is None:
        return "unknown"
    return "newer" if a > b else "same" if a == b else "older"


def format_uptime(seconds) -> str:
    if seconds is None:
        return "—"
    seconds = int(seconds)
    days, seconds = divmod(seconds, 86400)
    hours, seconds = divmod(seconds, 3600)
    minutes, seconds = divmod(seconds, 60)
    if days:
        return f"{days} ngày {hours} giờ {minutes} phút"
    if hours:
        return f"{hours} giờ {minutes} phút"
    return f"{minutes} phút {seconds} giây"
