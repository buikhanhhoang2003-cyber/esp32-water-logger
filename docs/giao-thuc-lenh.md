# Giao thức: lệnh, topic MQTT, bản ghi

Tài liệu cho người viết server web / backend. Áp dụng từ firmware có danh sách đồng hồ (loại + địa chỉ),
cấu hình lưu trên board và lệnh qua USB/MQTT.

## Topic MQTT

`<id>` là mã thiết bị (`ESP32_XXXXXX` theo MAC), cũng là MQTT client ID của board. Mọi topic đều có dạng
`water-logger/<loại>/<id>` (`+/+/<id>`): đăng ký `+/+/ESP32_A1B2C3` để thấy mọi thứ của một board,
`water-logger/readings/+` để nhận bản ghi của mọi board.

| Topic | Hướng | Nội dung |
|---|---|---|
| `water-logger/readings/<id>` | board → | Bản ghi mỗi chu kỳ đọc (QoS 1, gửi lại khi mất mạng) |
| `water-logger/heartbeat/<id>` | board → | Trạng thái board mỗi 60 s |
| `water-logger/status/<id>` | board → | `{"online":true}` khi kết nối, `{"online":false}` khi mất (last will), retained |
| `water-logger/config/<id>` | board → | Cấu hình hiện tại (không có mật khẩu), retained, gửi lại sau mỗi thay đổi |
| `water-logger/cmd/<id>` | → board | Lệnh JSON (chỉ tài khoản `admin` được gửi) |
| `water-logger/resp/<id>` | board → | Trả lời lệnh, cùng `id` với lệnh |

Quyền trên broker (`setup-broker.sh`): tài khoản ESP32 chỉ gửi được các topic
`readings|heartbeat|status|resp|config/<client id của chính nó>`, chỉ đọc được `cmd/<client id của chính nó>`;
`backend` đọc mọi thứ; `admin` đọc mọi thứ và gửi lệnh.

## Bản ghi (`water-logger/readings/<id>`)

```json
{"building":"building_1","station":"T1-01","seq":1234,"boot":7,"uptime_s":3605,
 "ts":"2026-12-09T03:00:00Z",
 "meters":[
   {"type":"electric","addr":11,"status":"ok","voltage_v":229.6,"current_a":2.315,"power_w":486.2,"energy_kwh":1234.56},
   {"type":"electric","addr":12,"status":"timeout","voltage_v":null,"current_a":null,"power_w":null,"energy_kwh":null},
   {"type":"water","addr":51,"status":"unsupported","total_m3":null,"flow_m3h":null}]}
```

- Bản ghi, heartbeat, `status` và `config` không chứa `device_id`: lấy từ phần cuối topic
  (`water-logger/readings/ESP32_A1B2C3` → `ESP32_A1B2C3`). Riêng trả lời lệnh `info` vẫn có `device_id`
  (qua USB không có topic).
- Server ánh xạ **(device_id, addr) → phòng**; board không biết phòng.
- `building` (mã tòa) và `station` (mã trạm, ví dụ `T1-01`) do người lắp đặt đặt bằng app để nhận ra board;
  chưa đặt thì là `null`. Định danh kỹ thuật vẫn là `device_id` (theo MAC, không đổi, không trùng): server nên
  lưu theo `device_id` và dùng tòa/trạm để hiển thị. App cảnh báo khi hai board trùng tòa + trạm.
- `firmware` (trong heartbeat, `config/<id>`, `info`): phiên bản dạng `Vxx.yy.zz`, ví dụ `V01.00.03`
  (`firmware/version.txt`); so sánh được theo thứ tự chuỗi.
- Khóa chống trùng: `(device_id, seq)`. `seq` tăng liên tục qua các lần khởi động.
- `ts` null khi board chưa có giờ SNTP; bản ghi gửi lại sau đó được điền giờ nếu cùng lần khởi động.
- `status`: `ok`, `timeout`, `invalid_response`, `rejected`, `error`, `simulated` (bản test),
  `unsupported` (đồng hồ nước: chưa có profile đọc). Giá trị đọc lỗi là `null`.
- `event: "assigned"` trên một đồng hồ: đồng hồ mới vừa được tự gán địa chỉ này trong chu kỳ đó.
- Board không có đồng hồ nào trong danh sách thì không gửi bản ghi (vẫn gửi heartbeat).

**Khác bản cũ:** trước đây bản ghi có `"rooms":{"room_N":{"water":…,"electric":…}}` theo vị trí (địa chỉ
10+n / 50+n). Nay là mảng `meters` theo địa chỉ thật.

## Lệnh

Gửi `{"id":<số hoặc chuỗi>,"cmd":"<tên>",…}`. Trả lời: `{"id":…,"cmd":…,"ok":true,…}` hoặc
`{"id":…,"cmd":…,"ok":false,"error":"…"}`.

Qua USB: một dòng `@` + JSON, trả lời cũng là một dòng `@` + JSON (cổng console 115200 bps; các dòng
khác là log).

| Lệnh | Tham số | Trả về | Qua MQTT |
|---|---|---|---|
| `info` | | mã thiết bị, firmware, uptime, Wi-Fi, MQTT, hàng đợi, bus RS485, quét bus, OTA | có |
| `config_get` | | `config` (mật khẩu chỉ báo `*_password_set`), `meters`, `restart_required` | có |
| `config_set` | `building`, `station`, `poll_ms` (2000–3600000), `auto_assign`; qua USB thêm `wifi_ssid`, `wifi_password`, `mqtt_uri`, `mqtt_user`, `mqtt_password` | `restart_required` (Wi-Fi/broker áp dụng sau `restart`) | không có trường Wi-Fi/broker |
| `meter_list` | | `meters` | có |
| `meter_add` | `type` (`electric`/`water`), `addr` (2–247) | `meters` | có |
| `meter_delete` | `addr` | `meters` | có |
| `meter_set_all` | `meters: [{"type","addr"},…]` (rỗng = xóa hết) | `meters` | có |
| `readings` | | `meters` như trong bản ghi, của chu kỳ gần nhất | có |
| `bus_scan` | | hỏi lại từng địa chỉ trong danh sách (danh sách trống thì bỏ qua) trong thời gian rảnh; kết quả ở `info.bus.scan`: `found` (trả lời), `missing` (không trả lời) | có |
| `ota` | `url` (http/https tới file .bin), `sha256` (64 hex của file) | `started`; sau đó một tin `{"cmd":"ota","event":"done"\|"failed"}` cùng `id` | có |
| `restart` | | | có |
| `wifi_scan` | | `networks: [{"ssid","rssi","channel","auth"}]` | **không** |
| `factory_reset` | | xóa cấu hình đã lưu, về giá trị build, khởi động lại | **không** |

Thay đổi danh sách đồng hồ có hiệu lực ngay (chu kỳ đọc kế tiếp), được lưu flash, và board gửi lại
`water-logger/config/<id>`.

Ví dụ (trên server, tài khoản admin):

```
mosquitto_pub -u admin -P '<mật khẩu>' -t water-logger/cmd/ESP32_A1B2C3 \
  -m '{"id":1,"cmd":"meter_set_all","meters":[{"type":"electric","addr":11},{"type":"water","addr":51}]}'
mosquitto_sub -u admin -P '<mật khẩu>' -t 'water-logger/resp/#' -v
```

## Cấu hình lưu ở đâu

Trong NVS của board (namespace `devcfg`). Giá trị trong menuconfig (`dev.bat config`) chỉ là mặc định
cho board chưa được cấu hình hoặc sau `factory_reset`.

## OTA và rollback

Bảng phân vùng có hai phân vùng ứng dụng 1.5 MB (`ota_0`, `ota_1`) và hàng đợi 960 KB. Board ghi bản mới
vào phân vùng không chạy, so SHA-256, rồi khởi động vào bản mới. Bản mới phải kết nối broker (nếu có cấu
hình) và đọc xong một chu kỳ trong 300 s, nếu không board quay lại bản cũ. Server HTTPS tự ký: đặt chứng
chỉ vào `firmware/middleware/ota_update/server_cert.pem` rồi build; không có file đó thì chỉ tin CA công cộng.

**Trong lúc tải bản mới, board ưu tiên việc tải:**

- Không gửi gì lên broker: không `readings`, `heartbeat`, `config`; không chạy lệnh nào (USB hay MQTT) —
  lệnh chờ trong hàng đợi (tối đa 8), chạy sau nếu tải lỗi, mất nếu tải xong (board khởi động lại).
  Kết nối MQTT vẫn giữ (chỉ có ping) để báo kết quả.
- Vẫn đọc đồng hồ và cất bản ghi vào hàng đợi: không mất số liệu, gửi bù sau đó (bằng bản mới nếu tải xong).
- Tắt tiết kiệm điện Wi-Fi cho nhanh.
- Đứt giữa chừng thì sau 3 s tải tiếp từ byte đã ghi (`Range: bytes=N-`; server không hỗ trợ thì tải lại
  từ đầu). Bỏ cuộc sau 5 lần liền không thêm được byte nào hoặc 30 lần tổng, báo `failed` với `error`
  kèm số lần thử, ví dụ `download interrupted (5 tries)`. Lỗi không thử lại: HTTP 404/403, file quá lớn,
  ghi flash lỗi, SHA-256 sai, file trên server bị đổi giữa chừng.
- Kết thúc: một tin trên `resp/<id>` `{"id":…,"cmd":"ota","event":"done"|"failed",…}`. Server/app không
  nên gửi lệnh (kể cả `info`) cho board đang tải; board im lặng là bình thường.
