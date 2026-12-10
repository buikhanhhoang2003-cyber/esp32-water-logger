# Hướng dẫn build, nạp và chạy

Mọi việc đều qua **một script ở gốc repo: `dev.bat`**. Script tự kích hoạt ESP-IDF, tự cài thư viện còn
thiếu, tự tìm cổng COM của board. `dev.bat help` (hoặc nhấp đúp `dev.bat`) in toàn bộ lệnh.
Nghiệm thu trước khi lắp thật: [quy-trinh-test.md](quy-trinh-test.md).

## Lệnh

| Lệnh | Việc |
|---|---|
| `dev.bat shm` | Mở Smart Home Monitor: cấu hình board qua USB (Wi-Fi, MQTT, mã tòa, danh sách đồng hồ), quản lý và cập nhật firmware qua MQTT |
| `dev.bat config` | Giá trị mặc định của firmware logger và chân RS485 (menuconfig) |
| `dev.bat build` | Build firmware logger |
| `dev.bat version [patch\|minor\|major\|Vxx.yy.zz]` | Xem / đổi phiên bản firmware (`firmware\version.txt`) |
| `dev.bat flash` | Build, nạp logger rồi mở log của board (Ctrl+] để thoát) |
| `dev.bat monitor` | Chỉ mở log của board |
| `dev.bat broker` | Chạy broker MQTT trên máy để nhận dữ liệu logger gửi lên (Ctrl+C để dừng) |
| `dev.bat bridge` | Build, nạp firmware cầu nối RS485 rồi mở app cài đặt đồng hồ DDSU666, tự kết nối |
| `dev.bat bridge-build` | Chỉ build firmware cầu nối |
| `dev.bat app` | Chỉ mở app DDSU666 (board đã có firmware cầu nối) |
| `dev.bat fw-upload -SshHost Waterlogger` | Đưa `firmware\build\water_logger.bin` lên server thành `http://<server>/firmware/water_logger_Vxx.yy.zz.bin` cho OTA (lần đầu tự cấu hình Caddy), kiểm tra tải về được, chép URL vào clipboard |
| `dev.bat fw-list` / `dev.bat fw-remove <tên file>` | Xem / xóa firmware trên server (cũng cần `-SshHost`) |
| `dev.bat test` | Chạy toàn bộ test: Smart Home Monitor, app DDSU666 và broker |
| `dev.bat clean` | Xóa thư mục build của cả hai firmware |
| `dev.bat ports` | Liệt kê cổng COM |

| Tùy chọn | Ý nghĩa |
|---|---|
| `-Port COM16` | Cổng của board. Bỏ trống thì script tự tìm cổng USB-serial; nhiều cổng thì hỏi |
| `-FlashBaud 115200` | Tốc độ nạp, mặc định 460800; giảm khi nạp hay lỗi |
| `-NoMonitor` | `flash` xong không mở log |
| `-BrokerPort 1884` | Cổng của broker, mặc định 1883 |
| `-IdfPath C:\...` | Thư mục ESP-IDF; mặc định bản `esp-idf-v5.*` mới nhất trong `C:\Espressif\frameworks` |

**Một board chỉ chạy một firmware:** `bridge` ghi đè firmware logger, `flash` ghi đè firmware cầu nối.

## Cần cài sẵn

- ESP-IDF 5.3 (đã kiểm chứng với 5.3.3 ở `C:\Espressif\frameworks\esp-idf-v5.3.3`).
- Driver USB-serial của board (CH340 với board iMaker).
- Python 3 có Tkinter cho app DDSU666; Node.js 20 trở lên cho broker.

## 1. Chạy firmware logger

```
dev.bat flash -Port COM16
dev.bat shm
```

`flash` nạp firmware (lần đầu với firmware này **bắt buộc qua USB**: nó đổi bảng phân vùng sang hai phân
vùng ứng dụng cho OTA; các bản ghi còn chờ gửi trên board cũ bị mất). `shm` mở **Smart Home Monitor**: cắm
board qua USB rồi đặt Wi-Fi, broker, mã tòa và danh sách đồng hồ ngay trên board, không cần build lại. Xem
[tools/smart-home-monitor/README.md](../tools/smart-home-monitor/README.md).

`dev.bat config` (menu **Water logger**) chỉ còn đặt **giá trị mặc định** cho board chưa cấu hình (Wi-Fi,
broker, mã tòa, chu kỳ đọc) và phần cứng (UART, TX/RX/RTS, baud: giữ mặc định UART2, GPIO16, GPIO17, `-1`,
9600 cho board iMaker và DDSU666). Cấu hình đã lưu trên board luôn được ưu tiên; *Xóa cấu hình* trong app
đưa board về các giá trị mặc định này. Board chưa có Wi-Fi hay đồng hồ vẫn khởi động và chờ app.

Log khi chạy đúng:

```
I (...) LOGGER: Starting ESP32_A1B2C3 firmware ... from partition ota_0
I (...) SETTINGS: Building=building_1 station=T1-01 poll=10000 ms Wi-Fi="HuyWifi" broker="mqtt://103.56.160.173:1883"
I (...) METERS: Meter list: 2 meter(s)
I (...) METERS:   electric meter at address 11
I (...) METERS:   water meter at address 51
I (...) WIFI: Connected
I (...) MQTT: Connected as ESP32_A1B2C3
I (...) LOGGER: Cycle duration=... ms; meters=2 ok=1 failed=0; records sent=1 pending=0
```

Đồng hồ nước chưa có profile đọc nên luôn báo `"status":"unsupported"`.

## 2. Test gửi MQTT trên máy

1. Mở một cửa sổ, chạy `dev.bat broker`. Ghi lại dòng có `(Wi-Fi)`, ví dụ `mqtt://172.16.50.146:1883`.
2. `dev.bat shm`, cắm board qua USB, tab *Cấu hình*: đặt *Broker URI* bằng dòng đó, Wi-Fi cùng mạng, lưu và khởi động lại board.
3. Cửa sổ broker hiện `KẾT NỐI`, rồi cứ 10 giây một dòng `NHẬN water-logger/readings/<device_id>`, ví dụ:

```json
{"device_id":"ESP32_A1B2C3","building":"building_1","seq":12,"boot":3,"uptime_s":130,"ts":"2026-12-09T03:00:00Z",
 "meters":[{"type":"electric","addr":11,"status":"ok","voltage_v":229.6,"current_a":0.42,"power_w":91.3,"energy_kwh":12.5}]}
```

Dạng bản ghi, topic và lệnh đầy đủ: [giao-thuc-lenh.md](giao-thuc-lenh.md).

Mọi bản tin được ghi vào `tools\local-broker\messages.jsonl`.

**Có số liệu điện để test mà không cần RS485:** trong `dev.bat config` → *Water logger*, bật
*Send simulated electric readings (test without meters)*. Mỗi chu kỳ, mỗi đồng hồ điện trong danh sách gửi số liệu giả
gần thật (điện áp quanh 230 V, dòng và công suất thay đổi, điện năng tăng dần) với `"status":"simulated"`:

```json
{"type":"electric","addr":11,"status":"simulated","voltage_v":229.7,"current_a":2.504,"power_w":546.5,"energy_kwh":100}
```

`dev.bat` cảnh báo mỗi lần build hoặc nạp khi tùy chọn này đang bật. **Tắt trước khi lắp thật.** Muốn broker bắt đăng nhập: đặt biến môi
trường `MQTT_USER` và `MQTT_PASS` trước khi chạy `dev.bat broker`, và điền cùng giá trị vào logger.

## 3. Cài đặt đồng hồ DDSU666

```
dev.bat bridge -Port COM16
```

Script nạp firmware cầu nối rồi mở app, kết nối luôn. Cách đấu dây, các tab của app và bảng thanh ghi: xem
[tools/ddsu666/README.md](../tools/ddsu666/README.md) và
[sơ đồ đấu nối](https://claude.ai/artifact/Qg4kkqgEiCsaYALGnU4vri). Cài đặt xong thì `dev.bat flash` để
nạp lại logger.

### Nhiều đồng hồ trên một bus

Mọi đồng hồ trên bus chạy 9600 bps 8N1 và mỗi cái một địa chỉ riêng 2–247 (nút trên DDSU666 chỉ đặt được
1–99). Địa chỉ 1 không dùng: đồng hồ mới xuất xưởng ở địa chỉ này. Một bus nhận tối đa 32 thiết bị.
Danh sách đồng hồ của board (loại + địa chỉ) đặt bằng Smart Home Monitor hoặc lệnh MQTT; server ánh xạ
(mã thiết bị, địa chỉ) sang phòng thật.

- **Lắp mới:** đặt địa chỉ từng đồng hồ trước khi đấu vào bus (app DDSU666 hoặc nút trên đồng hồ), dán nhãn
  địa chỉ, rồi thêm vào danh sách trong Smart Home Monitor.
- **Thay đồng hồ điện:** đấu đồng hồ mới (đang ở địa chỉ 1) vào chỗ cũ. Khi đúng một đồng hồ điện trong danh
  sách mất tín hiệu hai chu kỳ liên tiếp, logger ghi địa chỉ đó vào đồng hồ mới và đọc lại để xác nhận; bản
  ghi chu kỳ đó có `"event": "assigned"` ở đồng hồ này. Có nhiều đồng hồ cùng mất thì logger không đoán, chỉ
  báo `"new_meter": "waiting"` trong heartbeat: đặt địa chỉ bằng tay. Một đồng hồ chỉ lỡ một lần đọc không
  bị coi là đã thay. Tắt được bằng ô *Tự gán địa chỉ* trong tab *Cấu hình*.
- **Mỗi lần chỉ đấu một đồng hồ mới:** hai đồng hồ cùng ở địa chỉ 1 trả lời chồng nhau, heartbeat báo
  `"new_meter": "garbled"`.
- **Quét bus:** sau khi khởi động và mỗi khi danh sách đổi, logger dùng thời gian rảnh giữa các chu kỳ để hỏi
  một lần từng địa chỉ **trong danh sách** (danh sách trống thì bỏ qua; không dò các địa chỉ khác). Kết quả ghi
  vào log (`Bus scan done: ... do not answer: ...`), heartbeat (`"scan": {"done": true, "found": [...],
  "missing": [...]}`) và tab *Đồng hồ RS485* của app. Đồng hồ không có trong danh sách thì không được tìm: đặt
  địa chỉ khi lắp và thêm vào danh sách. Nút *Quét lại* để quét lại.

## 4. Xử lý lỗi thường gặp

| Hiện tượng | Cách xử lý |
|---|---|
| `Không tìm thấy ESP-IDF 5.x` | Cài ESP-IDF 5.3, hoặc chỉ đường bằng `-IdfPath` |
| Nạp báo `Failed to connect to ESP32` hoặc cổng bận | Đóng chương trình đang giữ cổng (cửa sổ log khác, app DDSU666, Arduino). Vẫn lỗi: giữ nút BOOT khi bắt đầu nạp, hoặc thêm `-FlashBaud 115200` |
| Smart Home Monitor báo `Board không trả lời` | Board chưa nạp firmware mới (có kênh lệnh USB), sai cổng COM, hoặc cổng đang mở ở chương trình khác (`dev.bat monitor`) |
| Log `Saved meter list is invalid` | Danh sách lưu trên board hỏng: đặt lại danh sách trong app |
| Log `New meter at address 1 left as is: ...` | Có đồng hồ mới ở địa chỉ 1 mà logger không tự gán (lý do ghi ngay sau dấu hai chấm): đặt địa chỉ bằng tay theo mục 3 |
| Log `Address 1 answers garbled` | Đang có hơn một đồng hồ mới ở địa chỉ 1: tháo bớt, đấu từng cái một |
| Log `MQTT telemetry topic is empty` | Điền mục này trong menu *Water logger* rồi build lại |
| Log `RS485 initialization failed` | Kiểm tra TX/RX/RTS trong `config`; board iMaker dùng 16/17/−1 |
| Log `No Wi-Fi network configured` / `No broker configured` | Chưa đặt Wi-Fi hoặc Broker URI: đặt bằng Smart Home Monitor qua USB |
| Log `New firmware not confirmed within 300 s` | Bản OTA mới không kết nối được broker: board đã tự quay về bản cũ |
| Lặp `Wi-Fi connecting` | Sai SSID/mật khẩu, hoặc mạng chỉ có 5 GHz (ESP32 chỉ dùng 2.4 GHz) |
| Wi-Fi đã kết nối nhưng broker không thấy `KẾT NỐI` | IP trong URI đã đổi (xem lại dòng broker in ra), hoặc mạng chặn các thiết bị nói chuyện với nhau: cho cả máy tính và ESP32 vào hotspot điện thoại |
| `Cycle dropped (MQTT offline or outbox full)` | Bình thường ở vài chu kỳ đầu, trước khi MQTT kết nối xong |
