#!/usr/bin/env bash
# Puts logger firmware images where Caddy serves them over HTTP, for over-the-air updates.
# Run by `dev.bat fw-upload` (as root, through sudo):
#
#   setup-firmware.sh <public IP or host> <image.bin>...     copy images, set Caddy up the first time
#
# Images go to /srv/logsigt/firmware and are served as http://<host>/firmware/<name>.
# The first time, a site "http://<host>" is appended to /etc/caddy/Caddyfile; the configuration
# is validated before Caddy reloads, and the previous Caddyfile is put back if it does not validate.
set -euo pipefail

DIR=/srv/logsigt/firmware
CADDYFILE=/etc/caddy/Caddyfile
MARK="# logsigt-firmware"
NAME_PATTERN='^water_logger_V[0-9][0-9]\.[0-9][0-9]\.[0-9][0-9]\.bin$'

if [[ $EUID -ne 0 ]]; then
    echo "LỖI: chạy bằng sudo." >&2
    exit 1
fi

list() {
    echo "Firmware trên server ($DIR):"
    if compgen -G "$DIR/*.bin" > /dev/null; then
        for file in "$DIR"/*.bin; do
            printf '  %-28s %8s KB  %s  sha256 %s\n' "$(basename "$file")" "$(( $(stat -c %s "$file") / 1024 ))" \
                "$(date -r "$file" '+%Y-%m-%d %H:%M')" "$(sha256sum "$file" | cut -c1-16)…"
        done
    else
        echo "  (chưa có file nào)"
    fi
}

HOST="${1:-}"
shift || true
if [[ ! "$HOST" =~ ^[A-Za-z0-9.-]+$ ]] || [[ $# -eq 0 ]]; then
    echo "Cách dùng: setup-firmware.sh <IP hoặc tên server> <file.bin>..." >&2
    exit 1
fi

if ! command -v caddy > /dev/null || [[ ! -f "$CADDYFILE" ]]; then
    echo "LỖI: không thấy Caddy ($CADDYFILE). Script này cần Caddy cài trên server (không chạy trong Docker)." >&2
    exit 1
fi

install -d -m 755 /srv/logsigt "$DIR"
for file in "$@"; do
    name="$(basename "$file")"
    if [[ ! "$name" =~ $NAME_PATTERN ]]; then
        echo "LỖI: $name: tên file phải có dạng water_logger_Vxx.yy.zz.bin" >&2
        exit 1
    fi
    install -m 644 "$file" "$DIR/$name"
    echo "Đã chép $name vào $DIR"
done

if ! grep -qF "$MARK" "$CADDYFILE"; then
    backup="$CADDYFILE.logsigt-bak"
    cp -p "$CADDYFILE" "$backup"
    cat >> "$CADDYFILE" <<EOF

$MARK: firmware cho OTA của logger qua HTTP theo IP (thêm bởi dev.bat fw-upload)
http://$HOST {
	handle_path /firmware/* {
		root * $DIR
		file_server
	}
	handle {
		respond 404
	}
}
EOF
    if ! caddy validate --config "$CADDYFILE" --adapter caddyfile > /tmp/logsigt-caddy-validate.log 2>&1; then
        cp -p "$backup" "$CADDYFILE"
        echo "LỖI: cấu hình Caddy mới không hợp lệ, đã trả lại $CADDYFILE như cũ (Caddy không bị đổi)." >&2
        tail -5 /tmp/logsigt-caddy-validate.log >&2
        echo "Gửi nội dung 'sudo cat $CADDYFILE' để viết khối phù hợp với cấu hình đang có." >&2
        exit 2
    fi
    systemctl reload caddy
    echo "Đã thêm site http://$HOST (đường dẫn /firmware/) vào $CADDYFILE và reload Caddy."
    echo "Bản Caddyfile cũ: $backup"
fi

if command -v curl > /dev/null; then
    sleep 1
    for file in "$@"; do
        name="$(basename "$file")"
        code="$(curl -s -o /dev/null -w '%{http_code}' -H "Host: $HOST" "http://127.0.0.1/firmware/$name" || true)"
        echo "Kiểm tra trên server: http://$HOST/firmware/$name -> HTTP $code"
    done
fi
list
