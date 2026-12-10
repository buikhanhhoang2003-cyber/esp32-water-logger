# Quy trình test đầy đủ

Dùng để nghiệm thu firmware logger + Smart Home Monitor + broker trước khi lắp thật. Làm theo thứ tự: mỗi phần
dựa vào phần trước. Mỗi bước có mã (ví dụ `B3`) để ghi kết quả vào bảng cuối tài liệu.

Ký hiệu: **Làm** = thao tác, **Đạt khi** = kết quả phải thấy.

## 0. Chuẩn bị

| Cần | Ghi chú |
|---|---|
| 2 board ESP32 iMaker (CH340) + cáp USB | Board thứ hai để thử trùng tòa/trạm và OTA nhiều board |
| Ít nhất 2 đồng hồ DDSU666 + 1 đồng hồ "mới" (địa chỉ 1) | Đấu bus RS485 A/B, 9600 8N1 |
| Wi-Fi 2.4 GHz mà board và máy tính cùng vào được | Có quyền tắt/bật để thử mất mạng |
| Máy Windows có ESP-IDF 5.3.3, `dev.bat` chạy được | |
| Broker trên server `103.56.160.173` đã cài `setup-broker.sh` **bản mới** | Mục D. Có mật khẩu `esp32` và `admin` |

Trước khi nạp, đặt địa chỉ hai đồng hồ thành **11** và **12** (`dev.bat bridge`, hoặc bằng nút trên đồng hồ).
Đồng hồ thứ ba để nguyên địa chỉ 1 (đồng hồ mới xuất xưởng). Dán nhãn địa chỉ lên từng cái.

Trong `dev.bat config` → *Water logger*: **tắt** *Send simulated electric readings*.

## A. Test trên máy (không cần board)

| Mã | Làm | Đạt khi |
|---|---|---|
| A1 | `dev.bat test` | Mọi phần báo OK (Smart Home Monitor, app DDSU666, broker) |
| A2 | `dev.bat build` | Build xong, không lỗi; log in kích thước app và còn trống ≥ 20 % phân vùng 1.5 MB |

## B. Nạp lần đầu qua USB

| Mã | Làm | Đạt khi |
|---|---|---|
| B1 | `dev.bat flash -Port COMx` (board chưa có cấu hình hoặc vừa xóa cấu hình) | Nạp xong, log mở ra. Có dòng `Starting ESP32_XXXXXX firmware ... from partition ota_0`. Ghi lại mã `ESP32_XXXXXX` |
| B2 | Nhìn 3 LED lúc khởi động | Cả 3 sáng nửa giây (thử đèn). Sau đó NETWORK tắt (chưa có broker), SYSTEM nháy đôi đều |
| B3 | Đọc log | Không có `Guru Meditation`, không tự khởi động lại; có dòng báo chưa có Wi-Fi/broker và board chờ cấu hình |
| B4 | Đóng log (Ctrl+]) | Cổng COM được nhả ra cho app |

Lần đầu nạp firmware này bắt buộc qua USB vì bảng phân vùng thay đổi. Hàng đợi bản ghi cũ trên board bị mất.

## C. Smart Home Monitor qua USB

`dev.bat shm`, chọn cổng COM, bấm **Kết nối**.

### C1. Kết nối và thông tin

| Mã | Làm | Đạt khi |
|---|---|---|
| C1.1 | Bấm **Kết nối** | Tab *Tổng quan* hiện đúng mã thiết bị như B1, firmware, uptime, `partition ota_0` |
| C1.2 | Để `dev.bat monitor` mở cùng lúc rồi bấm Kết nối | App báo không mở được cổng (cổng bận). Đóng monitor thì kết nối lại được |
| C1.3 | Tab *Log* | Thấy log của board chạy liên tục; các dòng lệnh `@{...}` không lẫn vào |

### C2. Cấu hình Wi-Fi, broker, tòa/trạm

| Mã | Làm | Đạt khi |
|---|---|---|
| C2.1 | Tab *Cấu hình* → **Quét Wi-Fi** | Danh sách mạng 2.4 GHz có RSSI; mạng thử nghiệm có trong danh sách |
| C2.2 | Nhập mật khẩu Wi-Fi 7 ký tự → **Lưu xuống board** | Bị từ chối, báo mật khẩu phải 8–63 ký tự. Cấu hình không đổi |
| C2.3 | Broker URI `http://103.56.160.173:1883` → Lưu | Bị từ chối: URI phải bắt đầu `mqtt://` hoặc `mqtts://` |
| C2.4 | Chu kỳ đọc 1000 ms → Lưu | Bị từ chối (giới hạn 2000–3600000) |
| C2.5 | Nhập đúng: Wi-Fi + mật khẩu, `mqtt://103.56.160.173:1883`, user `esp32` + mật khẩu, Mã tòa `building_1`, Mã trạm `T1-01`, chu kỳ 10000 → Lưu, đồng ý khởi động lại | App báo đã lưu, board khởi động lại. Log có `Building=building_1 ... Wi-Fi="..." broker="mqtt://103.56.160.173:1883"`, rồi `WIFI: Connected`, `MQTT: Connected as ESP32_XXXXXX`. LED NETWORK nháy chậm → nháy nhanh → sáng đứng |
| C2.6 | Kết nối lại app → **Đọc từ board** | Các ô hiện đúng giá trị vừa lưu. Ô mật khẩu **trống** (board không gửi mật khẩu ra), có ghi chú đã đặt mật khẩu |
| C2.7 | Tìm trong tab *Log* và log `dev.bat monitor` chữ mật khẩu Wi-Fi/MQTT vừa nhập | Không thấy ở đâu |
| C2.8 | Đổi chỉ Mã trạm thành `T1-02`, để trống ô mật khẩu → Lưu | Board không đòi khởi động lại; vẫn kết nối Wi-Fi/broker (mật khẩu cũ được giữ). Đầu tab hiện `building_1 / T1-02` |
| C2.9 | Đặt sai mật khẩu MQTT → Lưu, khởi động lại | LED NETWORK nháy nhanh (Wi-Fi có, broker từ chối). Đặt lại đúng thì sáng đứng |

### C3. Lưu khi mất điện (NVS)

| Mã | Làm | Đạt khi |
|---|---|---|
| C3.1 | Rút nguồn board 10 s, cắm lại | Board tự vào Wi-Fi và broker; cấu hình (tòa, trạm, chu kỳ, danh sách đồng hồ) giữ nguyên |

### C4. Danh sách đồng hồ RS485

Tab *Đồng hồ RS485*.

| Mã | Làm | Đạt khi |
|---|---|---|
| C4.1 | Loại *điện*, địa chỉ `11` → **Thêm**; lặp lại với `12` | Danh sách có 11, 12 (loại điện) |
| C4.2 | Thêm lại `11` | Báo địa chỉ đã có trong danh sách |
| C4.3 | Thêm địa chỉ `1`, rồi `248` | Cả hai bị từ chối (1 để dành cho đồng hồ mới; tối đa 247) |
| C4.4 | Loại *nước*, địa chỉ `51` → Thêm | Có thêm 51 loại nước |
| C4.5 | Chọn 51 → **Xóa** | 51 mất khỏi danh sách |
| C4.6 | **Sửa cả danh sách…**, gõ `điện 11-12` và `nước 51` (mỗi dòng một loại) → OK | Danh sách đúng 3 đồng hồ |
| C4.7 | **Sửa cả danh sách…**, gõ `điện 2-40` (39 đồng hồ) | Bị từ chối: tối đa 32 đồng hồ |
| C4.8 | **Lưu ra file…**, **Xóa hết**, rồi **Nạp từ file…** | Sau Xóa hết danh sách rỗng. Nạp lại thì về đúng 3 đồng hồ |
| C4.9 | Khi danh sách rỗng (giữa bước C4.8), xem broker (mục E) | Không có bản ghi `readings` nào; `heartbeat` vẫn đến |
| C4.10 | Khởi động lại board | Danh sách vẫn còn |

### C5. Đọc số liệu RS485 thật

Danh sách: điện 11, điện 12, nước 51. Đấu đồng hồ 11 và 12 vào bus, chưa đấu đồng hồ địa chỉ 1.

| Mã | Làm | Đạt khi |
|---|---|---|
| C5.1 | Tab *Số liệu* → **Đọc lại**, bật *Tự cập nhật 5 s* | 11, 12: `ok`, điện áp khớp màn hình đồng hồ (sai lệch < 1 V), điện năng khớp số trên đồng hồ. 51: `unsupported` |
| C5.2 | Cắm tải vào sau đồng hồ 11 | Dòng và công suất của 11 tăng tương ứng |
| C5.3 | Nhìn LED METERS | Nháy chậm (vì 51 luôn `unsupported`). Xóa 51 khỏi danh sách thì thành chớp ngắn sau mỗi chu kỳ. Thêm lại 51 |
| C5.4 | Rút dây A/B của cả bus | Sau một chu kỳ: 11, 12 `timeout`, LED METERS sáng đứng. Cắm lại thì về `ok` |
| C5.5 | Đổi chu kỳ thành 5000 ms | Bản ghi đến đều mỗi khoảng 5 s (mục E). Đặt lại 10000 |

### C6. Quét bus và tự gán địa chỉ

| Mã | Làm | Đạt khi |
|---|---|---|
| C6.1 | Danh sách 11, 12, 51; thêm địa chỉ 13 (không có đồng hồ) → **Quét lại** | Vài giây sau khung *Quét bus* báo `KHÔNG trả lời 13, 51` (51 nếu chưa đấu đồng hồ nước), `trả lời 11, 12`; log có `Bus scan done: ... do not answer: 13,51`. Xóa 13. Xóa hết danh sách → *Quét lại*: báo `bỏ qua: danh sách đồng hồ trống`, log `Bus scan skipped` |
| C6.2 | Thay đồng hồ: tháo đồng hồ 12, đấu đồng hồ mới (địa chỉ 1) vào | Sau 2 chu kỳ 12 bị `timeout`; chu kỳ kế tiếp logger ghi địa chỉ 12 vào đồng hồ mới. Bản ghi có `"event":"assigned"` ở addr 12, chu kỳ sau `ok`. Màn hình đồng hồ mới hiện địa chỉ 12 |
| C6.3 | Rút cả 11 và 12, đấu một đồng hồ ở địa chỉ 1 | Logger **không** tự gán; heartbeat có `"new_meter":"waiting"`, log `New meter at address 1 left as is: ...` |
| C6.4 | Đấu hai đồng hồ cùng địa chỉ 1 | Heartbeat có `"new_meter":"garbled"`, log `Address 1 answers garbled` |
| C6.5 | Bỏ ô *Tự gán địa chỉ* → Lưu, lặp lại C6.2 | Không gán; heartbeat báo đồng hồ mới đang chờ |
| C6.6 | Bật lại *Tự gán*, đặt lại bus về 11 + 12 | 11, 12 `ok` |

## D. Broker trên server

| Mã | Làm | Đạt khi |
|---|---|---|
| D1 | `dev.bat broker-deploy -SshHost iot@103.56.160.173 -SshPort 24700` (nhập mật khẩu SSH khi được hỏi) | Kết thúc bằng `OK: đăng nhập, phân quyền topic và lưu dữ liệu đều hoạt động`. Có file `/etc/logsigt/admin.env` |
| D2 | Trên server: `mosquitto_sub -u admin -P '<admin>' -t 'water-logger/#' -v` | Thấy `status`, `config`, `readings`, `heartbeat` của board, topic nào cũng dạng `water-logger/<loại>/ESP32_XXXXXX` |
| D3 | Dùng tài khoản `esp32` gửi lệnh: `mosquitto_pub -u esp32 -P '<esp32>' -t water-logger/cmd/ESP32_XXXXXX -m '{"id":1,"cmd":"restart"}'` | Board **không** khởi động lại (broker chặn) |
| D4 | Dùng `esp32` gửi giả board khác: `mosquitto_pub -u esp32 -P '<esp32>' -i ESP32_XXXXXX -t water-logger/config/ESP32_KHAC -m x` | Không có tin nào trên `water-logger/config/ESP32_KHAC` ở D2 |
| D5 | Dùng tài khoản sai mật khẩu kết nối broker | Bị từ chối |

## E. Quản lý qua MQTT

Rút USB, cấp nguồn board bằng cục sạc. Mở `dev.bat shm` → nhập `103.56.160.173`, user `admin` + mật khẩu → **Kết nối broker**.

| Mã | Làm | Đạt khi |
|---|---|---|
| E1 | Xem danh sách bên trái | Board hiện `online`, đúng tòa/trạm, số đồng hồ |
| E2 | Rút nguồn board | Khoảng 1 phút sau (keepalive) board chuyển `offline`. Cắm lại thì `online` |
| E3 | Kết nối broker lại từ đầu (đóng app, mở lại) | Board hiện ngay với tòa/trạm/đồng hồ (tin `status` và `config` là retained) |
| E4 | Chọn board → *Tổng quan* | Hiện như C1.1; có RSSI Wi-Fi, IP, hàng đợi `pending 0` |
| E5 | Đổi Mã tòa/trạm/chu kỳ qua MQTT → Lưu | Thành công; bản ghi kế tiếp mang giá trị mới; `config/<id>` cập nhật |
| E6 | Tab *Cấu hình* khi đang qua MQTT | Các ô Wi-Fi/broker bị khóa; nút Quét Wi-Fi, Xóa cấu hình không dùng được |
| E7 | Thử đổi Wi-Fi bằng tay: `mosquitto_pub -u admin ... -t water-logger/cmd/ESP32_XXXXXX -m '{"id":7,"cmd":"config_set","wifi_ssid":"x"}'` | `resp/<id>` trả `"ok":false`, báo chỉ đổi qua USB. Board không đổi Wi-Fi |
| E8 | Tương tự với `{"id":8,"cmd":"factory_reset"}` và `{"id":9,"cmd":"wifi_scan"}` | Cả hai bị từ chối |
| E9 | Lặp lại C4.1–C4.6 qua MQTT (thêm, trùng, sai địa chỉ, xóa, sửa cả danh sách) | Kết quả như qua USB; mỗi thay đổi thấy ngay tin mới trên `config/<id>` |
| E10 | Tab *Số liệu* qua MQTT | Như C5.1 |
| E11 | **Khởi động lại board** | Board offline rồi online lại; `boot` trong bản ghi tăng 1 |
| E12 | Gửi lệnh tới board đang offline | App báo hết thời gian chờ, không treo |

### E13. Hai board: trùng tòa/trạm

| Mã | Làm | Đạt khi |
|---|---|---|
| E13.1 | Board thứ hai: làm B1, C2.5 với cùng broker, Mã tòa `building_1`, Mã trạm `T1-02` | Cả hai board hiện trong danh sách |
| E13.2 | Đặt board thứ hai Mã trạm trùng board một | App hỏi lại trước khi lưu. Chọn lưu thì cả hai dòng tô đỏ, thanh trạng thái báo `TRÙNG tòa/trạm` |
| E13.3 | Sửa lại cho khác | Hết tô đỏ và hết cảnh báo |

## F. Mất mạng, mất điện, hàng đợi

| Mã | Làm | Đạt khi |
|---|---|---|
| F1 | Ghi lại `seq` mới nhất. Tắt router Wi-Fi 10 phút | LED NETWORK nháy chậm; log báo mất Wi-Fi; board vẫn đọc đồng hồ (LED METERS vẫn chớp) |
| F2 | Bật lại router | Board tự kết nối lại. Các bản ghi trong lúc mất mạng được gửi bù; trên server `seq` liền mạch, không thiếu số, `ts` đúng thời điểm đọc |
| F3 | Tắt router, đợi 5 phút, **rút nguồn** board, cắm lại rồi mới bật router | Bản ghi trước lúc rút nguồn vẫn được gửi (hàng đợi nằm trên flash); `boot` tăng 1; `seq` tiếp tục, không quay về 0 |
| F4 | Tắt broker (hoặc chặn cổng 1883) 5 phút, rồi bật lại | Như F2; LED NETWORK nháy nhanh trong lúc broker không tới được |
| F5 | Heartbeat sau F2–F4 | `queue_pending` về 0, `queue_dropped` = 0 |

## G. Cập nhật firmware (OTA)

Chuẩn bị bản mới: `dev.bat version patch` (ví dụ V01.00.00 → V01.00.01), `dev.bat build`.
File: `firmware\build\water_logger.bin`.

| Mã | Làm | Đạt khi |
|---|---|---|
| G0 | Chọn file `.bin` cũ hơn hoặc bằng bản board đang chạy → Cập nhật | Dòng *Phiên bản* báo `bằng` / `CŨ HƠN`; app hỏi lại trước khi gửi lệnh. Bấm No |
| G1 | Board cùng mạng LAN với máy tính. Tab *Cập nhật firmware*, chọn file mới, nguồn **Từ máy này** → **Cập nhật board đang chọn** (cho phép qua Windows Firewall nếu hỏi) | Dòng *Phiên bản* báo `file V01.00.01 — board đang chạy V01.00.00 (mới hơn)`. Thanh tiến độ chạy liên tục (board im lặng khi tải), rồi báo `done`; board khởi động lại. *Tổng quan*: firmware `V01.00.01`, partition chuyển `ota_0` → `ota_1`. Log có `New firmware confirmed: no rollback` sau khi kết nối broker và xong một chu kỳ |
| G2 | Kiểm cấu hình sau G1 | Wi-Fi, broker, tòa/trạm, danh sách đồng hồ giữ nguyên; `seq` tiếp tục |
| G3 | Gửi lệnh OTA với SHA-256 sai (sửa một ký tự): dùng *Từ server* với URL đúng hoặc `mosquitto_pub` | Báo `failed`, lỗi SHA-256 không khớp; board **không** khởi động lại, vẫn chạy bản cũ |
| G4 | URL không tồn tại (`http://192.168.x.x:1/none.bin`) | Báo `failed`, không tới được server; board vẫn chạy |
| G5 | File không phải firmware (ví dụ một file .txt đổi tên .bin) | App hoặc board từ chối; board vẫn chạy |
| G6 | **Thử rollback:** OTA một bản mới; ngay khi board báo `done` và bắt đầu khởi động lại, tắt router Wi-Fi | Bản mới chạy nhưng không tới được broker. Sau 300 s log `New firmware not confirmed within 300 s: returning to the previous one`, board khởi động lại vào phân vùng cũ (partition đổi lại). Bật router: board online với bản cũ |
| G7 | Rút nguồn giữa lúc đang tải (khoảng 50 %) | Cắm lại: board chạy bản cũ bình thường; OTA lại thì thành công |
| G7b | Trong lúc tải: theo dõi `mosquitto_sub -t 'water-logger/#' -v` | Board không gửi `readings`/`heartbeat`/`config` cho tới tin `ota` `done`/`failed`; sau đó `seq` liền mạch (bản ghi trong lúc tải được gửi bù) |
| G7c | Ngắt Wi-Fi của router khoảng 10 s giữa lúc tải | Log `... trying again in 3 s`, rồi `Continuing the download from byte N`; kết quả `done` |
| G8 | (Board ở xa) `dev.bat version patch`, `dev.bat build`, `dev.bat fw-upload -SshHost Waterlogger`; app: chọn file, *Từ server*, dán URL (hoặc `http://103.56.160.173/firmware/`) → **Cập nhật board đang chọn**, rồi thử **Cập nhật mọi board online (MQTT)** | `fw-upload` kết thúc bằng `Xong` và URL; board báo `done` và chạy bản mới |
| G9 | Trong app nhập URL tới file chưa có trên server (ví dụ đổi phiên bản trong URL) | App dừng trước khi gửi lệnh: `server trả HTTP 404` |

## H. Xóa cấu hình

| Mã | Làm | Đạt khi |
|---|---|---|
| H1 | Qua USB: **Xóa cấu hình (về mặc định)**, xác nhận | Board khởi động lại, mọi giá trị về mặc định trong `dev.bat config`; danh sách đồng hồ rỗng. Mã thiết bị không đổi |
| H2 | Cấu hình lại như C2.5 + C4.6 | Board chạy lại bình thường |

## I. Chạy dài

| Mã | Làm | Đạt khi |
|---|---|---|
| I1 | Để 2 board chạy 24 giờ với đồng hồ thật, chu kỳ 10 s | Không tự khởi động lại (`boot` không đổi, `reset_reason` không phải `panic`/`task_wdt`/`brownout`) |
| I2 | So bản ghi trên server trong 24 giờ | `seq` liền mạch; khoảng 8640 bản ghi mỗi board; tỉ lệ `ok` > 99 % |
| I3 | So `min_free_heap` trong heartbeat đầu và cuối | Không giảm dần (không rò bộ nhớ) |
| I4 | So `energy_kwh` đầu và cuối với số trên màn hình đồng hồ | Khớp |

## Bảng ghi kết quả

Phiên bản firmware: ________  Ngày: ________  Người test: ________  Board: ________

| Mã | Đạt / Không | Ghi chú | Mã | Đạt / Không | Ghi chú |
|---|---|---|---|---|---|
| A1 | | | E1–E4 | | |
| A2 | | | E5–E8 | | |
| B1–B4 | | | E9–E12 | | |
| C1 | | | E13 | | |
| C2.1–C2.4 | | | F1–F2 | | |
| C2.5–C2.9 | | | F3 | | |
| C3 | | | F4–F5 | | |
| C4 | | | G0–G2 | | |
| C5 | | | G3–G5 | | |
| C6.1–C6.2 | | | G6 | | |
| C6.3–C6.6 | | | G7–G9 | | |
| D1–D2 | | | H1–H2 | | |
| D3–D5 | | | I1–I4 | | |

Khi một bước không đạt: lưu log (`dev.bat monitor`, hoặc tab *Log* của app), tin `resp/<id>` liên quan và
heartbeat gần nhất, ghi vào cột ghi chú.
