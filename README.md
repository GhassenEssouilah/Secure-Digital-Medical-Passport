# Secure Digital Medical Passport System

An academic multi-factor embedded authentication prototype combining an **STM32F429I-Discovery** board (RC522 RFID reader, LCD, LEDs, UART, hardware TRNG, SHA-256, AES-128-CBC), an **ESP32** Wi-Fi/HTTP bridge, a **Python/Flask** verification backend with SQLite state persistence, and a **React/Vite** monitoring frontend with session-authenticated Supabase patient lookup.

> **Disclaimer:** This repository is an academic/prototype system. It has **not** been independently audited or certified for HIPAA, ISO 27001, GDPR, or clinical production use, and local STM32 $\leftrightarrow$ ESP32 $\leftrightarrow$ Flask transport currently uses HTTP over LAN unless placed behind a TLS proxy.

---

## 1. Project Objective

Protect access to digital medical passport records by enforcing physical possession of an RFID card, a salted PBKDF2-verified PIN, and a single-use email OTP before issuing a short-lived HMAC-signed web session token for patient profile access.

---

## 2. System Architecture

```text
[RFID Card (RC522)]
       │ SPI4 (PB4/PE2/PE5/PE6/PB7)
       ▼
[STM32F429I-Discovery] ◄──► PuTTY Serial Console (USART1 @ 115200 baud)
  - LCD + LEDs (PG13/PG14)     (PIN & OTP user entry)
  - CMSIS Hardware TRNG (RNG)
  - SHA-256 + AES-128-CBC
       │ UART5 (PC12/PD2 @ 38400 baud)
       ▼
[ESP32 Bridge] (Serial2 GPIO16/17)
       │ Wi-Fi / HTTP POST (Port 5000)
       ▼
[Flask Backend (backend/app.py)] ──► SMTP STARTTLS (Email OTP delivery)
  - Salted PBKDF2-SHA256 PINs (uid_pin_db.json)
  - SQLite persistence (otps, nonces, lockouts, events, sessions)
       ▲
       │ HTTP Polling (/health/otp, /api/events) + Session Claim/Verify
[React + Vite Frontend (frontend/)] ──► Supabase Edge Function (/patient + Bearer token)
```

---

## 3. Component Responsibilities

- **STM32 Firmware (`firmware/stm32/`):**
  - Reads RFID UIDs from the RC522 (`SPI4`) and immediately notifies ESP32 (`UID:<UID>` over `UART5`) in addition to logging to PuTTY (`USART1`).
  - Collects PIN digits via PuTTY (`PIN_PROGRESS:<UID>:<n>`), verifies the PIN against the backend **before** requesting an OTP (`AUTH_UID_PIN:<UID>:<PIN>`), and halts immediately on wrong/locked PINs.
  - Requests OTP (`REQ_OTP:<UID>`), reads 6-digit OTP (`OTP_PROGRESS:<UID>:<n>`), generates hardware-TRNG `R` and 16-byte IV (`RNG->DR` on `STM32F429xx` — fails safely with `HAL_ERROR`/`SP_ERR` if RNG fails rather than using a software PRNG), computes `SHA256(UID + PIN + OTP + R)`, encrypts the JSON payload with **AES-128-CBC + PKCS#7**, and sends `VERIFY:<IV_HEX>:<CIPHER_HEX>`.
- **ESP32 Bridge (`esp32/`):**
  - Bridges `UART5` (`38400` baud) frames (`UID:`, `PIN_PROGRESS:`, `OTP_PROGRESS:`, `AUTH_UID_PIN:`/`UIDPIN:`, `REQ_OTP:`, `OTP:`, `VERIFY:`) to Flask HTTP endpoints and returns `ACK:*` / `NACK:*` tokens (including `NACK:TOO_MANY_ATTEMPTS` and `NACK:RATE_LIMITED`).
  - Includes standalone diagnostic sketches (`step1_uid_pin_bridge`, `step2_otp_bridge`).
- **Flask Backend (`backend/app.py`):**
  - Loads salted `pbkdf2_sha256` PIN hashes from `uid_pin_db.json` (rejects plaintext entries).
  - Enforces PIN attempt lockouts (`PIN_MAX_ATTEMPTS`, `PIN_LOCKOUT_SECONDS`), OTP attempt limits (`OTP_MAX_ATTEMPTS`), OTP cooldowns (`OTP_COOLDOWN_SECONDS`), and per-IP sliding-window rate limiting.
  - Persists OTP HMAC digests, anti-replay nonces (`USED_NONCES`), PIN lockouts, audit events, and HMAC-SHA256 signed sessions in SQLite (`STATE_DB_PATH`).
  - Issues single-claim short-lived session tokens via `POST /api/session/claim` upon `ACCESS_GRANTED`, verifiable at `GET /api/session/verify` and revocable via `POST /api/session/logout`.
- **Web Frontend (`frontend/`):**
  - Listens to `uid_scanned`, `pin_progress`, `auth_uid_pin`, `generate_otp`, `otp_progress`, and `verify_otp` events from Flask.
  - Claims a short-lived bearer session token upon `verify_otp` (`access_granted`), passes it to the Supabase `/patient` Edge Function (`Authorization: Bearer <token>`), and revokes it on **End Session & Lock**.
  - Blocks unauthenticated `/dashboard` access and disallows raw `?uid=` patient lookups.

---

## 4. Communication Protocols

### UART (`STM32 UART5` $\leftrightarrow$ `ESP32 Serial2`, `38400` baud, 8N1)

- `UID:<UID>` $\rightarrow$ `POST /scan_uid`
- `PIN_PROGRESS:<UID>:<COUNT>` $\rightarrow$ `POST /pin_progress`
- `AUTH_UID_PIN:<UID>:<PIN>` $\rightarrow$ `POST /auth_uid_pin`
- `REQ_OTP:<UID>` $\rightarrow$ `POST /generate_otp`
- `OTP_PROGRESS:<UID>:<COUNT>` $\rightarrow$ `POST /otp_progress`
- `OTP:<UID>:<OTP>` (Mode 2 diagnostic) $\rightarrow$ `POST /verify_otp_simple`
- `VERIFY:<32-HEX-IV>:<HEX-CIPHERTEXT>` (Mode 3 full flow) $\rightarrow$ `POST /verify`

### Cryptographic Implementation

| Layer | Implementation | Notes |
|---|---|---|
| **Confidentiality** | **AES-128-CBC** + PKCS#7 padding (`tiny-AES-c` on STM32, `pycryptodome` on Flask) | Requires explicit 16-byte pre-shared key (`Core/Inc/secrets.h` and `AES_KEY` env var). |
| **Integrity** | **SHA-256** (`tiny_sha256` on STM32, `hashlib` + `hmac.compare_digest` on Flask) | Computed over UTF-8 `UID + PIN + OTP + R`. |
| **Randomness (STM32)** | `STM32F429xx` hardware TRNG (`RNG` peripheral via CMSIS registers) | Fails safely if TRNG errors/times out; no predictable software PRNG fallback. |
| **PIN Storage** | Salted **PBKDF2-SHA256** (`200,000` iterations, 16-byte salt) | Generated via `py app.py --hash-pin`. |
| **OTP & Sessions** | `secrets.randbelow` OTPs + HMAC-SHA256 signed bearer tokens | OTPs stored as HMAC-SHA256 digests; sessions persisted in SQLite. |

---

## 5. Hardware Requirements & Verified Pinout

- **MCU Board:** STMicroelectronics **STM32F429I-Discovery** (`STM32F429ZITx`)
- **RFID Module:** **MFRC522 (RC522)** (3.3V only)
- **Wi-Fi Bridge:** **ESP32** DevKit

| Interface | Connections (verified in `firmware/stm32/Core/Src/main.c`) |
|---|---|
| **RC522 (`SPI4`)** | `SDA/SS -> PB4`, `SCK -> PE2`, `MISO -> PE5`, `MOSI -> PE6`, `RST -> PB7`, `3.3V -> 3.3V`, `GND -> GND` |
| **UART (`UART5` $\leftrightarrow$ `Serial2`)** | `STM32 PC12 (TX) -> ESP32 GPIO16 (RX2)`, `STM32 PD2 (RX) <- ESP32 GPIO17 (TX2)`, `GND <-> GND` |
| **Console (`USART1`)** | `PA9 (TX)`, `PA10 (RX)` via ST-LINK VCP @ `115200` baud |
| **Status LEDs** | `PG13` (Green — Access Granted), `PG14` (Red — Access Denied) |

---

## 6. Verification Status & Known Limitations

### Implemented and Software-Tested
- **Backend (`tests/test_backend.py`):** `8/8` `pytest` tests passing (AES-128-CBC + PKCS#7, SHA-256 integrity, PBKDF2 PIN check + plaintext rejection, PIN lockout, OTP expiry + attempt lockout, persistent SQLite anti-replay across restarts, rate limiting, CORS restriction, single-use session claim/verify/logout).
- **Frontend (`frontend/`):** `npm run lint` (`0` errors), `npx vitest run` (`3/3` tests passing), and `npm run build` (production bundle built cleanly).
- **STM32 (`firmware/stm32/`):** Built cleanly via STM32CubeIDE headless build (`putty.elf`, `0` errors).
- **ESP32 (`esp32/`):** All 3 sketches (`secure_passport_esp32`, `step1_uid_pin_bridge`, `step2_otp_bridge`) compiled cleanly via `arduino-cli` (`esp32:esp32:esp32`).

### Implemented but Not Hardware-Tested
- Live RC522 RFID card detection, physical `UART5` $\leftrightarrow$ `Serial2` serial link, STM32 `RNG` peripheral silicon execution, ESP32 Wi-Fi hotspot $\leftrightarrow$ Flask LAN requests, live Gmail SMTP OTP delivery, and live Supabase Edge Function execution.

### Incomplete Features & Known Limitations
- **LAN Transport Security:** ESP32 $\leftrightarrow$ Flask uses plaintext HTTP on port `5000`; use an isolated lab Wi-Fi network or place Flask behind a TLS reverse proxy (or migrate ESP32 to `WiFiClientSecure`) before wider deployment.
- **In-Memory Rate Limiter:** Per-IP sliding-window rate-limit buckets are stored in memory (reset on restart), whereas OTPs, nonces, lockouts, events, and sessions persist in SQLite.
- **Session Claim Race Surface:** `POST /api/session/claim` relies on `FRONTEND_ORIGIN` CORS restrictions and single-use claim semantics on localhost; a future production design should add an explicit operator challenge or TLS client auth.
- **Supabase Deployment Required for Profiles:** Patient profile retrieval requires deploying `frontend/supabase/migrations/` and `frontend/supabase/functions/patient/` with matching `SESSION_SECRET`. Without Supabase `.env`, the UI falls back to an unpopulated fallback notice after authentication.
- **CubeMX Legacy Pin Defines:** `firmware/stm32/RFID.ioc` and CubeMX-generated macros in `Core/Inc/main.h` still define legacy `RFID_CS_Pin` (`PB6`) / `RFID_RST_Pin` (`PC7`), whereas `Core/Inc/mfrc522.h` and `Core/Src/main.c` actively configure `SPI4` with `PB4`/`PB7`. Preserve `main.c` and `mfrc522.h` if regenerating code in STM32CubeMX.
- **Mode 2 Compatibility (`/generate_otp`):** To keep diagnostic `SP_FLOW_STEP_OTP_ONLY` functional, Flask `/generate_otp` checks `uid_pin_db`, PIN lockouts, and cooldowns without requiring prior `/auth_uid_pin` state on the server; PIN-before-OTP gating is enforced by STM32 Mode 3 (`SP_FLOW_FULL_SECURE`).

---

## 7. Setup Guide

See [`docs/RUN_ON_ANOTHER_PC.md`](docs/RUN_ON_ANOTHER_PC.md) for complete setup instructions.
