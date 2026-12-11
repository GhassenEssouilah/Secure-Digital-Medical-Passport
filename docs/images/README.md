# Documentation Images

## Included Cryptographic Code Illustrations

These non-sensitive slide excerpts illustrate the core cryptographic primitives implemented on the STM32 firmware and Flask backend:

1. `01_aes128.png` — Illustrative excerpt showing `tiny-AES-c` (`AES128`) configuration, initialization vector setup, CBC encryption, and `VERIFY:<IV_HEX>:<CIPHER_HEX>` UART frame construction.
2. `02_sha256.png` — Illustrative excerpt showing STM32 `SHA256(UID + PIN + OTP + Nonce)` digest computation and Flask server-side verification.

> **Note:** Both images originate from earlier design presentation slides. The current codebase additionally enforces CMSIS hardware `RNG` error checking (`sp_fill_random` return status), PBKDF2-HMAC-SHA256 PIN hashing, and SQLite-backed nonce replay persistence.

## Screenshots Excluded from Version Control

Earlier presentation screenshots showing pre-hardening prototype code (`USED_NONCES` in-memory sets, plaintext `UID_PIN_DB` lookups, pre-PIN-gate OTP triggering, and local LAN/hotspot IP addresses) were intentionally excluded during repository sanitization.

## Recommended Future Captures

Once physical STM32 + RC522 + ESP32 hardware and a live Supabase dataset are connected, the following non-sensitive captures would make strong additions here:

- Breadboard / bench wiring photo showing STM32F429I-DISC1, RC522 SPI4 module, and ESP32-WROOM UART5 link.
- PuTTY serial console capture of USART1 (`115200` baud) prompting for PIN and OTP entry.
- React Live Bridge view progressing through UID scan, PIN verification, OTP entry, and authenticated session claim.
- Non-sensitive synthetic/demo patient passport dashboard view.
