# Run On Another PC (Step By Step)

This guide explains how to configure, build, and run the consolidated project on a clean workstation.

## 1) Required Software

- Python 3.10 or newer
- Node.js 18 or newer
- Arduino IDE (with `esp32` board package)
- STM32CubeIDE
- PuTTY (or equivalent serial terminal at `115200` baud)

## 2) Backend Setup (Flask)

```powershell
cd "<REPO_PATH>\backend"
py -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt

Copy-Item .env.example .env
Copy-Item uid_pin_db.example.json uid_pin_db.json
```

Register your RFID card UIDs with salted PBKDF2-SHA256 PIN hashes (plaintext PINs are rejected):

```powershell
py app.py --hash-pin
# Paste the generated "UID": "pbkdf2_sha256$..." entry into uid_pin_db.json
```

Set required environment variables (matching STM32 `SP_AES_KEY_LITERAL` and your SMTP credentials):

```powershell
$env:AES_KEY="REPLACE_WITH_16_CHAR_KEY"
$env:SESSION_SECRET="REPLACE_WITH_LONG_RANDOM_SECRET"
$env:SMTP_USER="your_sender@gmail.com"
$env:SMTP_APP_PASSWORD="your_16_char_app_password"
$env:SMTP_FROM="your_sender@gmail.com"
$env:OTP_RECEIVER="receiver@gmail.com"
$env:FRONTEND_ORIGIN="http://localhost:8080"

py app.py
```

Run automated backend tests:

```powershell
pip install -r requirements-dev.txt
py -m pytest -v ..\tests\test_backend.py
```

## 3) Frontend Setup (Vite + React + Supabase)

```powershell
cd "<REPO_PATH>\frontend"
npm install
Copy-Item .env.example .env
# Edit .env with your Supabase URL/publishable key and VITE_FLASK_BASE_URL=http://127.0.0.1:5000
npm run dev
```

In Supabase:
- Apply migrations in `frontend/supabase/migrations/`.
- Deploy `frontend/supabase/functions/patient/` and configure `SESSION_SECRET` (identical to backend `SESSION_SECRET`) and `ALLOWED_ORIGIN` in Edge Function secrets.

Open `http://localhost:8080` in a browser.

## 4) ESP32 Setup

1. Open `esp32\secure_passport_esp32\secure_passport_esp32.ino` in Arduino IDE.
2. Copy `arduino_secrets.example.h` $\rightarrow$ `arduino_secrets.h` in that sketch folder.
3. Fill in `SECRET_WIFI_SSID`, `SECRET_WIFI_PASS`, and `SECRET_SERVER_HOST_PRIMARY` (backend PC's LAN/hotspot IP).
4. Flash to ESP32 and open Serial Monitor at `115200`.

## 5) STM32 Setup

1. Copy `firmware\stm32\Core\Inc\secrets.example.h` $\rightarrow$ `firmware\stm32\Core\Inc\secrets.h`.
2. Set `SP_AES_KEY_LITERAL` to the exact same 16 ASCII bytes as `AES_KEY` in the backend.
3. Open `firmware\stm32` in STM32CubeIDE, build (`Debug`), and flash to STM32F429I-Discovery.

## 6) Verified Hardware Wiring

### RC522 $\rightarrow$ STM32F429I-Discovery (`SPI4`)
- `SDA / SS` $\rightarrow$ `PB4`
- `SCK` $\rightarrow$ `PE2`
- `MISO` $\rightarrow$ `PE5`
- `MOSI` $\rightarrow$ `PE6`
- `RST` $\rightarrow$ `PB7`
- `3.3V` $\rightarrow$ `3.3V` (do NOT connect to 5V)
- `GND` $\rightarrow$ `GND`

### STM32 $\leftrightarrow$ ESP32 (`UART5` $\leftrightarrow$ `Serial2` @ `38400` baud)
- `STM32 UART5_TX (PC12)` $\rightarrow$ `ESP32 RX2 (GPIO16)`
- `STM32 UART5_RX (PD2)` $\leftarrow$ `ESP32 TX2 (GPIO17)`
- `GND` $\leftrightarrow$ `GND`

### PuTTY (`USART1` via ST-LINK VCP)
- `115200` baud, 8N1, Flow control: `None`

## 7) Expected End-to-End Hardware Flow

1. Start Flask backend and React frontend; click **Activate Flask Server**.
2. Scan RFID card on RC522 (`UID:<UID>` $\rightarrow$ `/scan_uid` moves UI to PIN step).
3. Enter PIN in PuTTY (`AUTH_UID_PIN` $\rightarrow$ `/auth_uid_pin`). Wrong PINs fail immediately without sending an OTP email.
4. On valid PIN, STM32 requests OTP (`REQ_OTP` $\rightarrow$ `/generate_otp`).
5. Enter 6-digit OTP in PuTTY; STM32 generates hardware-TRNG nonce `R` & IV, computes `SHA256(UID+PIN+OTP+R)`, encrypts with AES-128-CBC, and sends `VERIFY:<IV>:<CIPHER>`.
6. Backend verifies, issues a single-use session token, and the frontend claims it to display the authorized patient profile.
