# Secure Digital Medical Passport System

An academic biomedical and embedded systems project combining RFID hardware identification, multi-factor challenge-response cryptography, a Wi-Fi telemetry bridge, and a web-based medical passport portal.

> **Project Status Notice:** This repository is an academic engineering prototype designed for demonstration and portfolio evaluation. Software builds, unit tests, and security unit tests pass in local simulation, while end-to-end physical hardware testing (STM32 + RC522 + ESP32) and live Supabase cloud verification remain pending hardware bench availability. The system is **not** production-hardened or certified for HIPAA, GDPR, or ISO 27001 compliance.

---

## 1. Introduction & Problem Statement

In emergency care and clinical triage, medical responders often need rapid access to critical patient information—blood type, allergies, active treatments, and emergency notes—without exposing sensitive records to unauthorized casual lookups such as reading a raw RFID badge serial number.

**Secure Digital Medical Passport** addresses this problem by requiring **two-device physical possession, knowledge, and time-limited verification** before unlocking patient data:

1. **Something you have:** A physical MIFARE/RFID card scanned by an RC522 reader attached to an STM32F429 microcontroller.
2. **Something you know:** A user PIN verified against a salted PBKDF2-SHA256 hash prior to triggering OTP dispatch.
3. **Time-bound second factor & cryptographic proof:** A 6-digit email OTP combined with an STM32 hardware-TRNG nonce (`R`), hashed via SHA-256 and transmitted inside an AES-128-CBC encrypted challenge-response frame.

---

## 2. Project Overview

| Component | Platform / Location | Responsibility |
| :--- | :--- | :--- |
| **RFID Reader** | `MFRC522 / RC522` (`SPI4`) | Detects RFID tags and reads raw card UIDs for the STM32 MCU. |
| **Embedded Security Core** | `STM32F429I-Discovery` (`firmware/stm32/`) | Reads UID via `SPI4`, prompts PIN/OTP over `USART1` (PuTTY `115200` baud), generates 16-byte IV and nonce `R` via STM32 hardware `RNG`, computes `SHA256(UID + PIN + OTP + R)`, encrypts `{uid, hash, r}` with AES-128-CBC, drives `LD3`/`LD4` status LEDs, and communicates with ESP32 over `UART5` (`38400` baud). |
| **Wi-Fi Telemetry Bridge** | `ESP32-WROOM` (`esp32/`) | Listens on `Serial2` (`GPIO16`/`GPIO17`, `38400` baud), parses STM32 UART frames (`UID:`, `PIN_PROGRESS:`, `AUTH_UID_PIN:`, `REQ_OTP:`, `OTP_PROGRESS:`, `OTP:`, `VERIFY:`), forwards HTTP requests to Flask over LAN Wi-Fi, and returns reliable `ACK:`/`NACK:` frames. |
| **Authentication & Session Backend** | Flask (`backend/app.py`) | Validates PBKDF2-SHA256 PINs, enforces per-UID PIN lockouts and per-IP rate limits, sends 6-digit SMTP OTPs, decrypts AES-128-CBC `/verify` payloads, checks SQLite-persisted OTPs and single-use nonces, records live bridge events, and mints single-use HMAC-SHA256 session tokens. |
| **Web Frontend** | React + Vite (`frontend/`) | Polls `/api/events` for live RFID/PIN/OTP progression, claims single-use session tokens upon authentication success, verifies active sessions, and displays the authorized patient passport view. |
| **Clinical Database & Private Storage** | Supabase (`frontend/supabase/`) | Stores patient records (`public.patients`) behind Row Level Security and patient avatars inside a private `patient-photos` storage bucket, serving records and signed photo URLs exclusively through the `patient` Edge Function after HMAC bearer token validation. |

---

## 3. System Architecture

### Hardware-to-Cloud Architecture

```mermaid
flowchart LR
    Card["RFID Card / Tag"] -->|"13.56 MHz RF"| RC522["RC522 Reader Module"]
    RC522 -->|"SPI4 (PB4 / PE2 / PE5 / PE6 / PB7)"| STM32["STM32F429I-Discovery Firmware"]
    PuTTY["Operator Terminal / PuTTY"] <-->|"USART1 ST-LINK VCP (115200 baud)"| STM32
    STM32 <-->|"UART5 <-> Serial2 (38400 baud)\nAES-128-CBC payload inside VERIFY frame"| ESP32["ESP32-WROOM Wi-Fi Bridge"]

    ESP32 -->|"Unencrypted LAN HTTP (Port 5000)\n/scan_uid, /auth_uid_pin, /generate_otp, /verify"| Flask["Flask Auth Backend + SQLite WAL"]
    Flask -->|"SMTP STARTTLS (Port 587)"| Email["User Email (6-Digit OTP)"]

    Browser["React + Vite Frontend (Port 8080)"] <-->|"HTTP + CORS (/api/events, /api/session/*)"| Flask
    Browser -->|"HTTPS + Bearer HMAC Session Token"| EdgeFn["Supabase Edge Function (/functions/v1/patient)"]
    EdgeFn -->|"Service Role Query (RLS protected)"| PG[("Supabase PostgreSQL: patients")]
    EdgeFn -->|"Signed URL (Private Bucket)"| Bucket[("Supabase Storage: patient-photos")]

    Browser -.->|"Dev-only local launcher (/local-api/*)"| ViteDev["Vite Dev Middleware (vite.config.ts)"]
```

> **Transport Note:** Communication between the ESP32 bridge and the Flask backend currently runs over unencrypted local HTTP (`Port 5000`). Although the `/verify` payload protects `{uid, hash, r}` with AES-128-CBC application-layer encryption, endpoint frames such as `/auth_uid_pin`, `/scan_uid`, and `/generate_otp` are not protected by transport-layer TLS. See [Section 10 — Security Considerations](#10-security-considerations).

### Mode 3 Authentication Sequence (`SP_FLOW_FULL_SECURE`)

```mermaid
sequenceDiagram
    autonumber
    actor User as Cardholder / Operator
    participant STM as STM32F429 + RC522
    participant ESP as ESP32-WROOM Bridge
    participant API as Flask Backend + SQLite
    participant Web as React Web App
    participant Supa as Supabase Edge Function

    User->>STM: Tap RFID card on RC522
    STM->>ESP: UART5 "UID:<UID>"
    ESP->>API: HTTP POST /scan_uid
    Web-->>API: Poll GET /api/events (moves UI to PIN step)

    User->>STM: Enter PIN in PuTTY (USART1)
    STM->>ESP: UART5 "PIN_PROGRESS:<UID>:<n>" -> "AUTH_UID_PIN:<UID>:<PIN>"
    ESP->>API: HTTP POST /auth_uid_pin
    API->>API: Verify PBKDF2-SHA256 PIN hash & lockout window
    API-->>ESP: HTTP 200 (access_granted) or 401/423/429
    ESP-->>STM: UART5 "ACK:ACCESS_GRANTED" or "NACK:*"

    Note over STM,API: OTP is only requested after PIN verification succeeds
    STM->>ESP: UART5 "REQ_OTP:<UID>"
    ESP->>API: HTTP POST /generate_otp
    API-->>User: Send 6-digit OTP via SMTP; store SHA-256(UID:OTP)
    ESP-->>STM: UART5 "ACK:OTP_SENT"

    User->>STM: Enter 6-digit OTP in PuTTY (USART1)
    STM->>STM: Hardware RNG generates 16B IV + 16B Nonce R
    STM->>STM: Hash = SHA256(UID + PIN + OTP + R)
    STM->>STM: AES-128-CBC encrypt {uid, hash, r}
    STM->>ESP: UART5 "VERIFY:<IV_HEX>:<CIPHER_HEX>"
    ESP->>API: HTTP POST /verify {iv, ciphertext}
    API->>API: Decrypt AES-128-CBC & verify unique Nonce R
    API->>API: Check PBKDF2 PIN, OTP & SHA256; mint HMAC token (jti)
    API-->>ESP: HTTP 200 (access_granted)
    ESP-->>STM: UART5 "ACK:ACCESS_GRANTED" (LD3 Green LED)

    Web-->>API: Poll GET /api/events -> sees access_granted
    Web->>API: POST /api/session/claim {uid} -> receives single-use Bearer token
    Web->>Supa: POST /functions/v1/patient (Authorization: Bearer token)
    Supa->>Supa: Verify HMAC-SHA256 token & expiry
    Supa-->>Web: Patient record + short-lived signed photo URL
```

---

## 4. Authentication Workflow & Firmware Flow Modes

### Integrated Default Workflow (`SP_FLOW_FULL_SECURE = Mode 3`)

1. **RFID UID Identification:** When a card is presented to the RC522 module (`SPI4`), STM32 reads the UID and transmits `UID:<UID>` over `UART5`. The ESP32 posts `/scan_uid` to Flask, pushing a `uid_scanned` event consumed by the frontend live stepper.
2. **Pre-OTP PIN Verification:** The operator enters the cardholder PIN via PuTTY (`USART1`). STM32 streams `PIN_PROGRESS:<UID>:<count>` updates, then sends `AUTH_UID_PIN:<UID>:<PIN>`. Flask checks the salted PBKDF2-HMAC-SHA256 hash in `uid_pin_db.json` and enforces failed-attempt lockouts before permitting OTP generation.
3. **Time-Limited OTP Dispatch:** Only after `ACK:ACCESS_GRANTED` from `/auth_uid_pin` does STM32 transmit `REQ_OTP:<UID>`. Flask generates a cryptographic 6-digit OTP (`secrets`), stores `SHA-256(UID:OTP)` in SQLite with a `180s` TTL (`OTP_TTL_SECONDS`) and `10s` resend cooldown (`OTP_COOLDOWN_SECONDS`), and emails the code via SMTP.
4. **Hardware-TRNG Challenge-Response Encryption:** STM32 generates a 16-byte initialization vector (`iv`) and 16-byte nonce (`r`) using the STM32F429 hardware `RNG` peripheral (failing closed if `HAL_RNG` returns an error or zero output). It computes `SHA256(UID + PIN + OTP + R)` via `tiny_sha256`, PKCS7-pads the JSON `{"uid":"...","hash":"...","r":"..."}` payload, encrypts it using AES-128-CBC (`tiny-AES-c`), and transmits `VERIFY:<IV_HEX>:<CIPHER_HEX>`.
5. **Session Issuance & Protected Data Retrieval:** Flask decrypts the payload, rejects replayed nonces via SQLite (`used_nonces`, `600s` TTL), verifies the SHA-256 digest using `hmac.compare_digest` against valid PBKDF2 PIN and active OTP candidates, clears failure counters, and stores an HMAC-SHA256 session (`jti`, `600s` TTL). The frontend claims the token once via `/api/session/claim`, verifies it via `/api/session/verify`, retrieves patient clinical details from Supabase `/functions/v1/patient`, and revokes it on logout via `/api/session/logout`.

### Diagnostic Firmware Flow Modes

In [`firmware/stm32/Core/Src/secure_passport_stm32.c`](firmware/stm32/Core/Src/secure_passport_stm32.c), `SP_FLOW_MODE` supports two diagnostic bench modes alongside the default `SP_FLOW_FULL_SECURE` (`Mode 3`):

| Mode Macro | Value | Purpose | ESP32 Sketch Compatibility | Behavior Notes |
| :--- | :---: | :--- | :--- | :--- |
| `SP_FLOW_STEP_UID_PIN` | `1` | Bench test RFID UID + PIN verification only | [`step1_uid_pin_bridge`](esp32/step1_uid_pin_bridge/step1_uid_pin_bridge.ino) or main [`secure_passport_esp32`](esp32/secure_passport_esp32/secure_passport_esp32.ino) | Sends `UID:<UID>` and `AUTH_UID_PIN:<UID>:<PIN>` to `/auth_uid_pin`; skips OTP and AES encryption. |
| `SP_FLOW_STEP_OTP_ONLY` | `2` | Bench test OTP generation and entry only | [`step2_otp_bridge`](esp32/step2_otp_bridge/step2_otp_bridge.ino) or main [`secure_passport_esp32`](esp32/secure_passport_esp32/secure_passport_esp32.ino) | Sends `REQ_OTP:<UID>` (`/generate_otp`) and `OTP:<UID>:<OTP>` (`/verify_otp_simple`); standalone diagnostic test without prior PIN gate. |
| `SP_FLOW_FULL_SECURE` | `3` (default) | Complete multi-factor authentication flow | Main [`secure_passport_esp32`](esp32/secure_passport_esp32/secure_passport_esp32.ino) | Enforces UID scan → PIN gate → OTP dispatch → TRNG AES-128-CBC + SHA-256 `/verify` → claimable session. |

---

## 5. Technology Stack

| Layer | Technologies & Libraries |
| :--- | :--- |
| **STM32 Firmware** | C, STM32F4xx HAL & CMSIS (`RNG`, `SPI`, `UART`, `GPIO`), `tiny-AES-c` (`AES128`), `tiny_sha256`, custom `MFRC522` SPI4 driver, STM32CubeIDE project metadata |
| **ESP32 Bridge Firmware** | Arduino C++ (`esp32:esp32:esp32`), `WiFi.h`, `HTTPClient.h`, hardware `Serial2` UART |
| **Backend API** | Python 3.10+, Flask `3.0.3`, PyCryptodome `3.20.0` (AES-128-CBC), SQLite3 (WAL mode), `hashlib` (PBKDF2-HMAC-SHA256 & SHA-256), `hmac`, `secrets`, `smtplib` |
| **Frontend Web App** | React `18.3.1`, TypeScript `5.8.3`, Vite `5.4.19`, Tailwind CSS `3.4.17`, shadcn/ui (Radix UI), React Router `6.30.1`, TanStack React Query `5.83.0`, `lucide-react` |
| **Database & Cloud Auth** | Supabase PostgreSQL (Row Level Security), Supabase Private Storage (`patient-photos`), Supabase Edge Functions (Deno + Web Crypto HMAC verification) |
| **Testing & Quality** | `pytest` `8.3.4` (Flask test client & temp SQLite), `vitest` `3.2.4` + JSDOM, ESLint `9.32.0`, STM32CubeIDE headless ARM GCC build, `arduino-cli` |

---

## 6. Hardware Architecture & Pinout

### Target Hardware

- **Microcontroller Board:** STMicroelectronics `STM32F429I-DISC1` (`STM32F429ZITx`, ARM Cortex-M4 with hardware `RNG`)
- **RFID Module:** NXP `MFRC522` / RC522 (13.56 MHz SPI interface, **3.3V only**)
- **Wi-Fi Co-Processor:** `ESP32-WROOM` DevKit (`esp32:esp32:esp32`)
- **Host Serial Interface:** ST-LINK Virtual COM Port (`USART1` @ `115200` baud, 8N1)

### Verified Pin Connections

#### RC522 → STM32F429I-Discovery (`SPI4`, `BaudRatePrescaler = 64`)

| RC522 Pin | STM32 Pin | Function |
| :--- | :--- | :--- |
| `SDA / SS` | `PB4` | SPI4 Chip Select (software-controlled in `mfrc522.c`) |
| `SCK` | `PE2` | SPI4 Clock |
| `MISO` | `PE5` | SPI4 MISO |
| `MOSI` | `PE6` | SPI4 MOSI |
| `RST` | `PB7` | RC522 Hardware Reset |
| `3.3V` | `3.3V` | Power (**do not connect to 5V**) |
| `GND` | `GND` | Common Ground |

> **CubeMX Legacy Label Note:** [`RFID.ioc` / `main.h`](firmware/stm32/Core/Inc/main.h) still retains earlier unused `PB6`/`PC7` label definitions alongside `LD3` (`PG13`, Green) and `LD4` (`PG14`, Red). Active runtime SPI4 communication and reset control in [`mfrc522.c`](firmware/stm32/Core/Src/mfrc522.c) and [`stm32f4xx_hal_msp.c`](firmware/stm32/Core/Src/stm32f4xx_hal_msp.c) use `PB4`, `PB7`, `PE2`, `PE5`, and `PE6`.

#### STM32 ↔ ESP32 (`UART5` ↔ `Serial2` @ `38400` baud, 8N1)

| STM32 Pin | ESP32 Pin | Direction |
| :--- | :--- | :--- |
| `PC12` (`UART5_TX`) | `GPIO16` (`RX2`) | STM32 → ESP32 |
| `PD2` (`UART5_RX`) | `GPIO17` (`TX2`) | ESP32 → STM32 |
| `GND` | `GND` | Common Ground |

#### Host Operator Console (`USART1` via ST-LINK VCP)

- **Baud Rate:** `115200` baud, `8N1`, Flow Control: `None` (`PA9` TX / `PA10` RX).

---

## 7. Repository Structure

```text
Secure-Digital-Medical-Passport/
├── backend/
│   ├── app.py                        # Flask API, PBKDF2 PIN check, AES-CBC decrypt, SQLite WAL state, HMAC sessions
│   ├── .env.example                  # Sanitized environment variable template
│   ├── uid_pin_db.example.json       # Example salted PBKDF2-SHA256 UID->PIN hash map
│   ├── requirements.txt              # Runtime Python dependencies (Flask, PyCryptodome)
│   └── requirements-dev.txt          # Development & test dependencies (pytest)
├── esp32/
│   ├── secure_passport_esp32/        # Main Mode 1/2/3 UART-to-HTTP Wi-Fi bridge + arduino_secrets.example.h
│   ├── step1_uid_pin_bridge/         # Standalone Step 1 UID+PIN diagnostic bridge + secrets template
│   └── step2_otp_bridge/             # Standalone Step 2 OTP diagnostic bridge + secrets template
├── firmware/stm32/
│   ├── .project / .cproject          # STM32CubeIDE project configuration (STM32F429ZITx)
│   ├── Core/Inc/
│   │   ├── secrets.example.h         # 16-byte AES-128 pre-shared key template (copy to secrets.h)
│   │   ├── secure_passport_stm32.h   # Protocol, context, and mode definitions
│   │   ├── mfrc522.h / aes.h / tiny_sha256.h
│   └── Core/Src/
│       ├── main.c                    # Peripheral init (USART1, UART5, SPI4, RC522) and application loop
│       ├── secure_passport_stm32.c   # CMSIS RNG, UART frame state machine, SHA-256 & AES-128-CBC builder
│       └── mfrc522.c / aes.c / tiny_sha256.c / stm32f4xx_hal_msp.c
├── frontend/
│   ├── .env.example                  # Vite Supabase & Flask base URL template
│   ├── vite.config.ts                # Vite configuration (port 8080) + dev-only Flask launcher middleware
│   ├── src/
│   │   ├── lib/bridgeApi.ts          # Flask polling, session claim/verify/logout helpers
│   │   ├── lib/patientApi.ts         # Authenticated Edge Function patient fetcher
│   │   ├── pages/                    # Landing live bridge workflow & authenticated patient dashboard
│   │   ├── components/medpassport/   # Stepper UI, RFID pulse, PIN/OTP progress, SecurityReport, PatientView
│   │   └── test/                     # Vitest unit & security tests
│   └── supabase/
│       ├── config.toml               # Supabase project configuration
│       ├── migrations/               # RLS lockdown on patients + private patient-photos bucket
│       └── functions/patient/        # HMAC-verified Deno Edge Function serving patient data & signed photo URLs
├── docs/
│   ├── RUN_ON_ANOTHER_PC.md          # Workstation setup & bench walkthrough guide
│   └── images/                       # Curated non-sensitive cryptographic diagrams + image guide
├── tests/
│   ├── README.md                     # Test suite documentation
│   └── test_backend.py               # Automated pytest suite for auth, crypto, lockouts, replay & sessions
├── .gitignore                        # Excludes .env, secrets.h, arduino_secrets.h, uid_pin_db.json, build/venv artifacts
└── README.md
```

---

## 8. Installation and Configuration

For a linear workstation walkthrough, see also [docs/RUN_ON_ANOTHER_PC.md](docs/RUN_ON_ANOTHER_PC.md).

### 8.1 Flask Backend (`backend/`)

> **Important:** `backend/app.py` reads configuration directly from OS environment variables (`os.environ`); `python-dotenv` is not used. Copy `.env.example` as a reference and export variables in your shell before running `app.py`.

1. Create a virtual environment and install dependencies:
   ```powershell
   cd backend
   py -m venv .venv
   .\.venv\Scripts\Activate.ps1
   pip install -r requirements.txt
   ```
2. Copy templates and hash real card PINs (plaintext entries are rejected at runtime):
   ```powershell
   Copy-Item .env.example .env
   Copy-Item uid_pin_db.example.json uid_pin_db.json
   py app.py --hash-pin
   ```
   Copy each generated `"UID": "pbkdf2_sha256$..."` pair into `backend/uid_pin_db.json` (gitignored).
3. Export required environment variables and start the server (`0.0.0.0:5000`):
   ```powershell
   $env:AES_KEY="REPLACE_WITH_16_CHAR_KEY"          # Must match STM32 SP_AES_KEY_LITERAL (16 bytes)
   $env:SESSION_SECRET="REPLACE_WITH_LONG_RANDOM_HEX_SECRET"  # Must match Supabase Edge Function SESSION_SECRET
   $env:SMTP_USER="your_sender@gmail.com"
   $env:SMTP_APP_PASSWORD="your_16_char_app_password"
   $env:SMTP_FROM="your_sender@gmail.com"
   $env:OTP_RECEIVER="receiver@gmail.com"
   $env:FRONTEND_ORIGIN="http://localhost:8080"
   py app.py
   ```
   Key variables documented in [`backend/.env.example`](backend/.env.example): `AES_KEY`, `SESSION_SECRET`, `OTP_TTL_SECONDS` (`180`), `OTP_MAX_ATTEMPTS` (`3`), `OTP_COOLDOWN_SECONDS` (`10`), `NONCE_TTL_SECONDS` (`600`), `PIN_MAX_ATTEMPTS` (`5`), `PIN_LOCKOUT_SECONDS` (`300`), `SESSION_TTL_SECONDS` (`600`), `RATE_LIMIT_MAX_REQUESTS` (`30`), `RATE_LIMIT_WINDOW_SECONDS` (`60`), `UID_PIN_DB_PATH`, `STATE_DB_PATH`, `SMTP_*`, and `FRONTEND_ORIGIN`.

### 8.2 React Frontend (`frontend/`)

1. Install packages and create `.env` from [`frontend/.env.example`](frontend/.env.example):
   ```powershell
   cd frontend
   npm install
   Copy-Item .env.example .env
   ```
2. Configure `VITE_SUPABASE_PROJECT_ID`, `VITE_SUPABASE_PUBLISHABLE_KEY`, `VITE_SUPABASE_URL`, and `VITE_FLASK_BASE_URL="http://127.0.0.1:5000"`.
3. Run the development server (port `8080`):
   ```powershell
   npm run dev
   ```
   > **Dev Convenience Middleware:** [`frontend/vite.config.ts`](frontend/vite.config.ts) registers a local development middleware (`/local-api/flask-status`, `/local-api/start-flask`) behind the dashboard's **Activate Flask Server** button. In non-dev environments, run `backend/app.py` independently.

### 8.3 Supabase Configuration (`frontend/supabase/`)

1. Apply both SQL migrations in [`frontend/supabase/migrations/`](frontend/supabase/migrations/) to enable strict Row Level Security on `public.patients` and keep `patient-photos` private (`public = false`).
2. Deploy [`frontend/supabase/functions/patient/index.ts`](frontend/supabase/functions/patient/index.ts).
3. Configure Edge Function secrets in your Supabase project:
   - `SESSION_SECRET` — **must match** `SESSION_SECRET` configured on the Flask backend.
   - `ALLOWED_ORIGIN` — e.g., `http://localhost:8080`.
   - `SUPABASE_URL` and `SUPABASE_SERVICE_ROLE_KEY` (provided/managed in Supabase Edge Function runtime).

### 8.4 ESP32 Firmware (`esp32/`)

1. Open [`esp32/secure_passport_esp32/secure_passport_esp32.ino`](esp32/secure_passport_esp32/secure_passport_esp32.ino) in Arduino IDE (with the `esp32` board package installed).
2. Copy `arduino_secrets.example.h` → `arduino_secrets.h` (gitignored) inside that sketch folder.
3. Fill in `SECRET_WIFI_SSID`, `SECRET_WIFI_PASS`, and `SECRET_SERVER_HOST_PRIMARY` (your Flask PC's LAN IP) plus optional fallback IPs.
4. Flash to `ESP32 Dev Module` (`esp32:esp32:esp32`) and monitor at `115200` baud. *(Repeat similarly if flashing `step1_uid_pin_bridge` or `step2_otp_bridge` for isolated diagnostics.)*

### 8.5 STM32 Firmware (`firmware/stm32/`)

1. Copy [`firmware/stm32/Core/Inc/secrets.example.h`](firmware/stm32/Core/Inc/secrets.example.h) → `firmware/stm32/Core/Inc/secrets.h` (gitignored).
2. Set `SP_AES_KEY_LITERAL` to the exact same **16 ASCII characters** used for backend `AES_KEY`. *(If `secrets.h` is omitted, the build emits an intentional `#warning` and falls back to `secrets.example.h` placeholder bytes.)*
3. Import `firmware/stm32` in STM32CubeIDE, build the `Debug` configuration, flash to `STM32F429I-Discovery`, and attach PuTTY (`USART1` ST-LINK VCP, `115200` baud, 8N1).

---

## 9. Testing and Validation

### Automated Software Checks & Firmware Builds

All software test suites, linter/bundle checks, STM32 firmware compilation, and all three ESP32 sketch compilations were executed locally in this repository:

| Component | Command | Verified Result | Notes |
| :--- | :--- | :--- | :--- |
| **Backend (`pytest`)** | `backend\.venv\Scripts\python.exe -m pytest -v tests\test_backend.py` | **8 passed** (exit `0`) | Covers PBKDF2 hashing, full Mode 3 challenge-response flow, tampered ciphertext/hash rejection, OTP expiry & 3-attempt lockout, SQLite nonce replay persistence across app restarts, PIN lockouts, rate limiting, and CORS enforcement. |
| **Frontend (`vitest`)** | `npx vitest run` | **3 passed** across 2 files (exit `0`) | Covers `example.test.ts` and `security.test.ts` (session claim/verification token handling). |
| **Frontend (`eslint`)** | `npm run lint` | **0 errors**, 7 warnings (exit `0`) | All 7 warnings are pre-existing `react-refresh/only-export-components` notices in shadcn UI helper files (`badge.tsx`, `button.tsx`, `form.tsx`, `navigation-menu.tsx`, `sidebar.tsx`, `sonner.tsx`, `toggle.tsx`). |
| **Frontend Build (`vite`)** | `npm run build` | **Built cleanly** (exit `0`) | Outputs `dist/` production bundle. |
| **STM32 Firmware (`CubeIDE`)** | `headless-build.bat -import firmware\stm32 -cleanBuild putty/Debug` | **0 errors** (exit `0`) | Produces `putty.elf`; emits 1 intentional `#warning` when building with `secrets.example.h` placeholder key. |
| **ESP32 Sketches (`arduino-cli`)** | `arduino-cli compile --fqbn esp32:esp32:esp32` | **3/3 compiled cleanly** (exit `0`) | Compiled `secure_passport_esp32`, `step1_uid_pin_bridge`, and `step2_otp_bridge`. |

### Physical Hardware & Cloud Integration Status

- **Not yet executed in this workspace:**
  - Live RF card reads on `MFRC522` + `STM32F429I-Discovery` `SPI4`
  - Physical `UART5` ↔ `Serial2` transmission between STM32 and ESP32
  - Over-the-air Wi-Fi POST delivery from ESP32 to Flask and real SMTP OTP inbox delivery
  - Live deployed Supabase project end-to-end test (`patients` query + `patient-photos` signed URL download)

### Cryptographic Design Excerpts

The two non-sensitive slide excerpts below illustrate the STM32 AES-128-CBC framing and SHA-256 challenge-response verification logic *(captured from earlier architecture slides prior to adding CMSIS hardware RNG status checking and SQLite nonce persistence; see [`docs/images/README.md`](docs/images/README.md) for asset notes and recommended future hardware captures)*:

| AES-128-CBC Payload Encryption (`VERIFY:<IV>:<CIPHER>`) | SHA-256 Challenge-Response Verification |
| :---: | :---: |
| ![AES-128-CBC STM32 excerpt](docs/images/01_aes128.png) | ![SHA-256 challenge-response excerpt](docs/images/02_sha256.png) |

---

## 10. Security Considerations

### Implemented Safeguards

- **Salted PIN Storage:** `backend/app.py` requires `pbkdf2_sha256$<iterations>$<salt>$<hash>` entries (default `200,000` iterations) and rejects plaintext PIN files.
- **PIN-Before-OTP Enforcement:** Mode 3 (`SP_FLOW_FULL_SECURE`) validates `AUTH_UID_PIN` first so failed card lookups or brute-force attempts never trigger outbound OTP emails.
- **Brute-Force & Abuse Controls:** Per-UID PIN lockouts (`PIN_MAX_ATTEMPTS = 5`, `PIN_LOCKOUT_SECONDS = 300`), OTP attempt limits (`3`), OTP TTL (`180s`) and resend cooldown (`10s`), plus sliding-window rate limiting (`30` requests / `60s`).
- **Cryptographic Challenge-Response:** Hardware TRNG (`STM32F429` `RNG` peripheral, `PLLQ=3` / 48 MHz `PLL48CLK`) supplies 16-byte `IV` and 16-byte nonce `R` without falling back to predictable software PRNGs; payloads combine `SHA256(UID + PIN + OTP + R)` inside `AES-128-CBC` with PKCS7 padding.
- **Replay Protection & Stateful Sessions:** Used nonces (`used_nonces`, `600s` TTL), active OTP hashes, PIN lockouts, bridge events, and issued session records persist in SQLite WAL (`passport_state.db`). Sessions use HMAC-SHA256 tokens (`jti` tracked server-side), single-use claim semantics (`/api/session/claim`), and explicit revocation (`/api/session/logout`).
- **Database & Storage Access Control:** `FRONTEND_ORIGIN` restricts CORS; Supabase RLS blocks anonymous table reads; `patient-photos` is configured private (`public = false`); only the Edge Function queries records or mints signed photo URLs after verifying the Flask-signed Bearer token.

### Known Limitations & Honest Risk Disclosure

1. **Unencrypted ESP32 → Flask HTTP Transport:** Communication between the ESP32 and Flask runs over local HTTP (`Port 5000`), not HTTPS/TLS. Only `/verify` encrypts its payload with AES-128-CBC; `/scan_uid`, `/auth_uid_pin`, `/generate_otp`, `/pin_progress`, and `/otp_progress` send JSON over plaintext HTTP on the local network.
2. **Static Pre-Shared AES-128 Key:** STM32 (`secrets.h`) and Flask (`AES_KEY`) share a static 16-byte symmetric key without automated rotation or per-device key provisioning.
3. **Volatile Rate-Limiter Window:** While lockouts, OTPs, nonces, and sessions persist in SQLite, the per-IP sliding-window rate-limit counter is held in Python memory and resets on backend process restart.
4. **Host Serial Input Dependency:** Operator PIN and OTP entry relies on PuTTY over ST-LINK VCP (`USART1`), assuming local physical console trust during authentication.
5. **Unverified Hardware & Live Cloud Integration:** Full RF/UART/Wi-Fi/SMTP/Supabase execution requires physical bench hardware and live cloud credentials not verified in automated CI tests.

---

## 11. Future Improvements

- **Transport-Layer Security on Embedded Link:** Migrate ESP32 → Flask requests to `WiFiClientSecure` (HTTPS/TLS with pinned server CA) and authenticate the ESP32 bridge with a per-device credential.
- **Per-Device Key Management:** Replace the shared static `AES_KEY` with per-card or hardware-secure-element keys (e.g., ATECC608A or provisioned device secrets).
- **End-to-End Hardware & Cloud Bench Validation:** Capture hardware oscilloscope/serial traces, verify RC522 tag read reliability across cards, and validate live Supabase deployment end-to-end.
- **Standalone Embedded User Interface:** Replace PuTTY `USART1` entry with a physical matrix keypad and TFT/OLED prompt on the STM32F429I-Discovery display.
- **Hardened Persistence & Testing:** Move sliding-window rate limiting into SQLite and expand automated frontend/backend tests with recorded UART hardware frame fixtures.

---

## 12. Author & Project Context

- **Author:** Ghassen Essouilah ([GitHub Repository](https://github.com/GhassenEssouilah/Secure-Digital-Medical-Passport))
- **Context:** Academic biomedical engineering & embedded systems project demonstrating secure hardware-to-cloud patient record access across STM32 firmware, ESP32 networking, Python Flask cryptography, and React/Supabase web architecture.

---

## 13. License

This project's original source code and documentation are licensed under the **MIT License** — see the [LICENSE](LICENSE) file for details. Third-party dependencies, SDKs, HAL drivers, and external libraries included or referenced in the repository retain their own respective licenses.
