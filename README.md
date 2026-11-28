

# Hệ thống An ninh Đa Vùng IoT

Đồ án mô phỏng hệ thống báo động an ninh sử dụng ESP32, cảm biến PIR, công tắc cửa, còi/buzzer, OLED, MQTT và giao diện mô phỏng 3D. Toàn bộ luồng điều khiển được ghép nối qua HiveMQ Public Broker và Node-RED.

## Tính năng

- Bật/tắt báo vệ trực tiếp trên thiết bị bằng nút nhấn.
- Bật/tắt báo vệ từ xa qua MQTT và Node-RED.
- Phát hiện chuyển động tại Zone 1 bằng cảm biến PIR.
- Phát hiện mở cửa tại Zone 2 bằng công tắc cửa (reed switch mô phỏng).
- Báo động bằng còi, đèn LED và màn hình OLED SSD1306.
- Tự động thoát khỏi chế độ báo vệ sau thời gian cấu hình.
- Đồng bộ trạng thái và heartbeat qua MQTT.
- Xác thực tin nhắn bằng HMAC-SHA256.
- Chống replay bằng timestamp và sequence number.
- Gửi cảnh báo Telegram khi phát hiện xâm nhập.
- Giao diện mô phỏng 3D bằng React, Three.js và MQTT.

## Kiến trúc

```text
                      ┌─────────────────────┐
                      │  HiveMQ MQTT Broker │
                      │ broker.hivemq.com   │
                      └─────────┬───────────┘
                                │
        ┌───────────────────────┼───────────────────────┐
        │                       │                       │
┌───────▼────────┐      ┌───────▼────────┐      ┌───────▼────────┐
│ ESP32 / Wokwi  │      │    Node-RED     │      │ Web 3D / React │
│ Sensor + Alarm │◄────►│ Verify + Route  │◄────►│ Điều khiển     │
└────────────────┘      └───────┬────────┘      └────────────────┘
                                │
                        ┌───────▼────────┐
                        │ Telegram Bot   │
                        └────────────────┘
```

## Cấu trúc thư mục

```text
IOT/
├── wokwi/
│   ├── sketch.ino            # Firmware ESP32
│   └── wokwi_diagram.json    # Sơ đồ mô phỏng Wokwi
├── node_red/
│   └── nodered_flow.json     # Luồng Node-RED
├── web3d/
│   ├── src/                  # Mã nguồn ứng dụng React/Three.js
│   ├── package.json
│   ├── vite.config.ts
│   └── .env.example
└── README.md
```

## Thành phần phần cứng

| Thành phần | Chân GPIO | Chức năng |
|---|---:|---|
| Cảm biến PIR | 13 | Phát hiện chuyển động, Zone 1 |
| Công tắc cửa | 14 | Phát hiện đóng/mở cửa, Zone 2 |
| Nút ARM/DISARM | 32 | Điều khiển báo vệ tại chỗ |
| Còi/Buzzer | 25 | Phát âm báo động |
| LED báo động | 26 | Nháy khi đang báo động |
| LED ARM | 27 | Bật khi hệ thống ở chế độ ARM |
| LED mạng | 33 | Trạng thái kết nối Wi-Fi/MQTT |
| OLED SSD1306 | SDA 21, SCL 22 | Hiển thị trạng thái |

## MQTT

Broker mặc định:

```text
broker.hivemq.com:1883
```

| Topic | Chiều | Nội dung |
|---|---|---|
| `home/security/secure/sensor/<zone>` | ESP32 → trung tâm | Dữ liệu cảm biến đã ký |
| `home/security/secure/command` | Trung tâm → ESP32 | Lệnh arm, disarm hoặc kích còi |
| `home/security/secure/control` | Web → Node-RED | Yêu cầu điều khiển từ giao diện |
| `home/security/heartbeat` | ESP32 → trung tâm | Trạng thái sống của thiết bị |
| `home/security/status` | ESP32 → trung tâm | Trạng thái online/offline |
| `home/security/event` | ESP32 → trung tâm | Sự kiện ARM, DISARM và báo động |

Các tin nhắn ESP32 và Node-RED sử dụng HMAC-SHA256 với chuỗi canonical:

```text
device|zone|type|status|seq|timestamp
```

Đối với lệnh điều khiển:

```text
command|zone|duration|seq|timestamp
```

Tin nhắn chỉ được chấp nhận khi timestamp nằm trong cửa sổ hợp lệ và sequence number không cũ hơn sequence đã xử lý.

## Chạy mô phỏng ESP32 trên Wokwi

1. Mở dự án hoặc tạo ESP32 mới trên Wokwi.
2. Nạp `wokwi/wokwi_diagram.json` làm sơ đồ phần cứng.
3. Nạp nội dung `wokwi/sketch.ino` vào firmware.
4. Kiểm tra các thư viện Arduino sau đã được cài:
   - `PubSubClient`
   - `ArduinoJson`
   - `Adafruit GFX Library`
   - `Adafruit SSD1306`
5. Khởi động mô phỏng và mở Serial Monitor để theo dõi kết nối Wi-Fi/MQTT.

Nút bấm trên mô phỏng có hai chức năng:

- Từ trạng thái DISARMED: bắt đầu delay 10 giây rồi chuyển sang ARMED.
- Từ ARMED, EXIT DELAY hoặc ALARM: chuyển về DISARMED.

## Chạy Node-RED

1. Cài và khởi động Node-RED.
2. Mở **Menu > Import**.
3. Chọn `node_red/nodered_flow.json`.
4. Kiểm tra node MQTT Broker đang trỏ tới `broker.hivemq.com:1883`.
5. Deploy luồng.
6. Mở Debug để xem log xác thực HMAC, replay và cảnh báo.

Luồng Node-RED thực hiện:

- Xác thực dữ liệu cảm biến.
- Kiểm tra ARM/DISARM.
- Chống spam cảm biến.
- Ký lệnh HMAC gửi xuống ESP32.
- Đồng bộ trạng thái hệ thống.
- Gửi cảnh báo Telegram.

## Chạy giao diện Web 3D

Yêu cầu: Node.js và npm (hoặc Bun).

```bash
cd web3d
npm install
npm run dev
```

Truy cập địa chỉ do Vite hiển thị, mặc định là `http://localhost:3000`.

Build bản production:

```bash
npm run build
npm run preview
```

Kiểm tra TypeScript:

```bash
npm run lint
```

Các biến môi trường mẫu nằm trong `web3d/.env.example`.

## Cấu hình bảo mật

Mã nguồn hiện chứa các giá trị demo cho mục đích mô phỏng. Trước khi triển khai thật:

1. Thay đổi `HMAC_KEY` trong firmware và Node-RED.
2. Thay đổi Web control token trong luồng Node-RED.
3. Tạo Telegram Bot mới và thay bot token/chat ID.
4. Không commit token, password hoặc API key vào Git.
5. Sử dụng broker MQTT có xác thực và TLS khi triển khai Internet.
6. Xoay vòng ngay mọi secret đã từng được commit hoặc công khai.

## Trạng thái hệ thống

| Trạng thái | Ý nghĩa |
|---|---|
| `DISARMED` | Không giám sát, sensor không kích hoạt còi |
| `EXIT_DELAY` | Đang đếm 10 giây sau khi bấm ARM |
| `ARMED` | Đang giám sát PIR và cửa |
| `ALARM` | Còi và đèn báo đang hoạt động |
