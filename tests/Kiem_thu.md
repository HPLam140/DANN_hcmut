# Kiểm thử NPK theo ppm

Hai thư mục mã nguồn dùng bản GatewayPacket_SF9_SPI và N01_RF_check của ngày 29/12/2026. Dashboard dựa trên FarmTB_Timer_DHT11. Không cần chép thư mục tests vào Arduino IDE.

## Thay đổi trong mã nguồn

- SoilNode/Node.cpp hiển thị N/P/K theo ppm cho lệnh sample và giá trị trung bình theo mã phiên khi bật chế độ gỡ lỗi.
- GatewayPacket/FarmLogic.h thay nhãn LCD, tên trường SD và giữ nguyên khóa ThingsBoard.
- GatewayPacket/GatewayWorker.cpp ghi trung bình và kết quả hiệu chuẩn cùng mã phiên khi đủ mẫu.
- GatewayPacket/TbPayload.h đọc được dữ liệu cũ và mới, kể cả bản ghi chưa gửi. Cần cập nhật công cụ bên ngoài đọc trực tiếp thẻ SD để hỗ trợ cả hai nhóm tên cột.

| Chỉ số | SD trước đây | SD mới | Trung bình trên ThingsBoard | Sau hiệu chuẩn |
|---|---|---|---|---|
| N | n_mg_kg | n_ppm | N01_raw_n | N01_n |
| P | p_mg_kg | p_ppm | N01_raw_p | N01_p |
| K | k_mg_kg | k_ppm | N01_raw_k | N01_k |

N01 là ví dụ. N02 đến N12 dùng tiền tố tương ứng. Gói này chỉ bật lịch đo cho N01. Cấu hình LoRa, gói tin, mã cảm biến, cách lấy trung bình và hệ số hiệu chuẩn lưu trong bộ nhớ flash đều được giữ nguyên.

## Biên dịch lại bằng Arduino CLI 1.6.1

Dùng Arduino-ESP32 3.3.12 cùng các thư viện ghi trong hướng dẫn PDF. Chạy từ thư mục chứa hai sketch.

```sh
arduino-cli compile --fqbn esp32:esp32:weact_studio_esp32c3:CDCOnBoot=cdc SoilNode
arduino-cli compile --fqbn esp32:esp32:nodemcu-32s GatewayPacket
```

| Bo | Dung lượng chương trình | Biến toàn cục |
|---|---|---|
| WeAct Studio ESP32C3 | 408 850 / 1 310 720 byte (31%) | 15 620 byte |
| NodeMCU-32S | 1 246 968 / 1 310 720 byte (95%) | 67 972 byte |

## Kiểm thử mô phỏng đã đạt

- Đọc khung Modbus có CRC hợp lệ, lấy trung bình 5 mẫu và truyền qua định dạng gói LoRa. Với cấu hình mặc định, N/P/K là 328, 805, 804 ppm. EC 1759 µS/cm cho TDS 1125,76 ppm. Hệ số 0,64 chỉ dùng cho TDS.
- Thử riêng N có gain 1,25 và offset −2 ppm. Kết quả là 408 ppm, trung bình vẫn là 328 ppm. Đây chỉ là dữ liệu mô phỏng, không cần nhập các hệ số này lên bo.
- Đọc bản ghi v2 và v3 cũ, bản ghi dùng tên mới và dữ liệu có cả hai kiểu tên. Kiểm tra giá trị 0, số thập phân, trường bị thiếu và giá trị null. Nếu không đủ mẫu, gateway không phát số NPK mới.
- Kiểm tra SF9, thử gửi lại, mất phản hồi, UV, dữ liệu không khí và phân biệt N01 với N12. Các phép thử chạy trên máy tính, không phát sóng LoRa.
- Kiểm tra 12 trang dashboard, 36 thẻ NPK, biểu đồ, tên cột xuất và hộp hiệu chuẩn dùng RPC giả lập.

Chạy lại trên Linux với g++ hỗ trợ C++17, Node.js và mã nguồn ArduinoJson 7.3.2. Thay đường dẫn bên dưới bằng đường dẫn thực đến thư mục src của thư viện.

```sh
ARDUINOJSON_SRC=/path/to/ArduinoJson/src sh tests/run.sh
```

Chưa kiểm tra trên bo, đầu dò, thẻ SD hay tài khoản ThingsBoard thực tế. Xem bước 5 trong hướng dẫn PDF để kiểm tra cùng một phiên đo. Không dùng kết quả mô phỏng để xác nhận đơn vị hoặc độ chính xác của đầu dò.
