# Smart Home Monitor

App Windows (Python + Qt) để cấu hình và theo dõi các board logger:

| Kết nối | Làm được |
|---|---|
| **USB** (cắm board vào máy) | Mọi thứ: Wi-Fi (quét mạng, đặt mật khẩu), broker MQTT, mã tòa, chu kỳ đọc, danh sách đồng hồ, số liệu, log, cập nhật firmware, xóa cấu hình |
| **MQTT** (board ở xa) | Danh sách đồng hồ, mã tòa, chu kỳ đọc, số liệu, khởi động lại, cập nhật firmware. Wi-Fi và broker **không** đổi được qua MQTT |

Board cần firmware logger mới (có kênh lệnh USB/MQTT). Lần đầu nạp firmware này phải qua USB:
`dev.bat flash -Port COMx`.

## Chạy

```
dev.bat shm
```

Lần đầu script tự cài PySide6, paho-mqtt, pyserial (mất vài phút). Chạy tay:
`python -m pip install -r requirements.txt` rồi `python smart_home_monitor.py`.

## Cấu hình một board mới qua USB

1. Cắm board, chọn cổng COM (CH340/CP210x), bấm **Kết nối**. Tab *Tổng quan* hiện mã thiết bị.
   Đóng `dev.bat monitor` trước: mỗi lúc chỉ một chương trình mở được cổng COM.
2. Tab **Cấu hình**: bấm *Quét Wi-Fi*, chọn mạng (chỉ mạng 2.4 GHz), nhập mật khẩu, Broker URI
   (`mqtt://103.56.160.173:1883`), tài khoản MQTT của ESP32. Bấm **Lưu xuống board**, đồng ý khởi động lại.
   Ô mật khẩu để trống nghĩa là giữ mật khẩu cũ; board không bao giờ gửi mật khẩu ra ngoài.
   Cùng tab: **Mã tòa** và **Mã trạm** (ví dụ `building_1` / `T1-01`) để phân biệt các board; gửi kèm mọi
   bản ghi. App báo khi hai board trùng tòa + trạm.
3. Tab **Đồng hồ RS485**: chọn loại, nhập địa chỉ (`12` hoặc `11-20, 25`), bấm **Thêm**. Hoặc
   **Sửa cả danh sách…** để gõ cả danh sách:
   ```
   điện 11-20
   nước 51-60
   ```
   Địa chỉ 2–247, địa chỉ 1 để dành cho đồng hồ mới, tối đa 32 đồng hồ một bus. Danh sách áp dụng ngay.
   **Lưu ra file / Nạp từ file** để chép danh sách sang board khác.
4. Tab **Số liệu**: số đọc của chu kỳ gần nhất. Bật *Tự cập nhật 5 s* để theo dõi.

## Quản lý từ xa qua MQTT

Nhập địa chỉ broker, tài khoản **admin** (mật khẩu: trên server chạy `sudo cat /etc/logsigt/admin.env`,
tài khoản do `dev.bat broker-deploy` tạo), bấm **Kết nối broker**. Danh sách bên trái hiện mọi board
(online/offline, tòa, số đồng hồ); chọn một board để quản lý như khi cắm USB.

Tài khoản ESP32 không gửi lệnh được (broker chặn); chỉ admin gửi được.

## Cập nhật firmware (OTA)

Phiên bản firmware có dạng **Vxx.yy.zz** (ví dụ `V01.02.03`), lưu ở `firmware\version.txt` và được build
vào file `.bin`. Quy trình ra một bản mới:

1. Đổi phiên bản: `dev.bat version patch` (sửa lỗi: V01.02.03 → V01.02.04), `minor` (thêm tính năng:
   → V01.03.00), `major` (thay đổi lớn: → V02.00.00), hoặc đặt hẳn `dev.bat version V01.05.00`.
   `dev.bat version` không kèm gì thì chỉ in phiên bản hiện tại.
2. `dev.bat build` → file `firmware\build\water_logger.bin`. Build dừng nếu `version.txt` sai dạng.
3. App, tab **Cập nhật firmware**: chọn file. Dòng *Phiên bản* hiện bản trong file và bản board đang chạy
   (`mới hơn` / `bằng` / `CŨ HƠN`); app hỏi lại nếu file không mới hơn.
4. Chọn nguồn tải (dưới đây) rồi bấm cập nhật. Trong lúc tải, board không gửi dữ liệu và không nhận lệnh
   (ưu tiên OTA); app chỉ chờ tin kết quả. Xong, tab *Tổng quan* hiện phiên bản mới.

- **Từ máy này**: app tự phục vụ file qua HTTP, board cùng mạng LAN tải về. Lần đầu Windows Firewall có
  thể hỏi, cho phép mạng Private.
- **Từ server**: board tải file từ server qua HTTP/HTTPS. Dùng cách này cho board ở xa; nút *Cập nhật mọi
  board online* gửi lệnh tới tất cả board, bỏ qua board đã chạy đúng phiên bản đó.

### Đặt firmware lên server (server có Caddy, không cần tên miền)

```
dev.bat build
dev.bat fw-upload -SshHost Waterlogger
```

(`Waterlogger` là tên Host trong `~/.ssh/config`; hoặc `-SshHost iot@103.56.160.173 -SshPort 24700`.)
Lệnh đọc phiên bản trong file, gửi lên server thành `/srv/logsigt/firmware/water_logger_Vxx.yy.zz.bin`,
lần đầu thêm vào Caddy một site `http://<IP server>` phục vụ `/firmware/` (kiểm tra cấu hình trước khi
reload, lỗi thì trả lại Caddyfile cũ), rồi tải thử từ máy này và so SHA-256. Cuối cùng in URL và chép
vào clipboard. ssh/sudo có thể hỏi mật khẩu.

Trong app: chọn đúng file vừa đưa lên, *Từ server*, dán URL. Có thể chỉ nhập thư mục
`http://103.56.160.173/firmware/` (có `/` ở cuối): app tự thêm tên file theo phiên bản. Trước khi gửi
lệnh, app hỏi server xem có đúng file đó không (khác kích thước, 404 hay bị chuyển hướng thì dừng).

`dev.bat fw-list` xem các file trên server, `dev.bat fw-remove water_logger_V01.00.01.bin` xóa một file.

**Mật khẩu trong file:** firmware chứa mật khẩu Wi-Fi/MQTT mặc định đặt trong `dev.bat config`; ai tải
được URL cũng đọc được. `fw-upload` cảnh báo và hỏi lại khi thấy. Với bản đưa lên server, xóa các mật khẩu
mặc định đó trong `dev.bat config` rồi build lại (board đã cấu hình bằng app không bị ảnh hưởng).

Board tải về phân vùng còn lại, so SHA-256 (app tự tính), rồi khởi động lại vào bản mới. Bản mới phải
kết nối được broker và đọc xong một chu kỳ trong 5 phút, nếu không board tự quay về bản cũ.

## Thử app không cần board

```
python tests/fake_logger.py --host <broker> --user esp32 --password <mật khẩu ESP32>
```

Một board giả trả lời đúng các lệnh qua MQTT (`ESP32_FAKE01`). Test phần giao thức: `dev.bat test`.

Giao thức lệnh, topic MQTT và dạng bản ghi: [docs/giao-thuc-lenh.md](../docs/giao-thuc-lenh.md).

## Cấu trúc mã

Ba lớp như firmware; mỗi lớp chỉ dùng các lớp bên dưới:

| Lớp | Thư mục | Nội dung |
|---|---|---|
| application | `shm/application/` | Giao diện Qt. `main_window.py`: khung cửa sổ, panel kết nối, danh sách board; `tabs/`: mỗi tab một file (`overview_tab`, `config_tab`, `meter_tab`, `readings_tab`, `ota_tab`, `log_tab`), ghép vào `MainWindow`; `common.py`, `meter_dialog.py` |
| middleware | `shm/middleware/` | Không có giao diện: `protocol.py` (lệnh, danh sách đồng hồ, topic, phiên bản), `mqtt_link.py` (kết nối broker), `client.py` (gửi lệnh tới board đang chọn qua USB hoặc MQTT, ghép trả lời theo `id`), `ota.py` (file firmware, SHA-256, máy chủ HTTP) |
| hardware | `shm/hardware/` | `usb.py`: cổng COM của board, khung dòng `@{json}` |

Test (`tests/`) theo lớp: `test_usb.py`, `test_protocol.py`, `test_ota.py`; `fake_logger.py` là board giả.
