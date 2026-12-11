"""
Secure Digital Medical Passport System - Hardened Flask Backend

Endpoints:
- GET  /health, /health/otp
- GET  /api/events
- POST /scan_uid
- POST /pin_progress
- POST /otp_progress
- POST /auth_uid_pin
- POST /generate_otp
- POST /verify_otp_simple, /verify_otp
- POST /verify
- POST /api/session/claim
- GET  /api/session/verify
- POST /api/session/logout

Security controls:
- Salted PBKDF2-SHA256 PIN verification (never stores plaintext PINs)
- AES-128-CBC decryption + PKCS#7 validation (for /verify frames from STM32)
- SHA-256 integrity verification (UID + PIN + OTP + R)
- Persistent SQLite state for OTPs, anti-replay nonces, PIN lockouts, audit events, and sessions
- Per-UID failed attempt lockouts + per-IP sliding-window rate limiting
- CSPRNG OTPs and HMAC-SHA256 signed session tokens
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import hmac
import json
import os
import secrets
import smtplib
import sqlite3
import threading
import time
from collections import defaultdict, deque
from email.mime.text import MIMEText
from pathlib import Path
from typing import Any, Callable, Dict, Optional, Tuple

from Crypto.Cipher import AES
from flask import Flask, jsonify, request


# ---------------------------------------------------------------------------
# Password / PIN Hashing (Salted PBKDF2-SHA256)
# ---------------------------------------------------------------------------
PBKDF2_SCHEME = "pbkdf2_sha256"
PBKDF2_DEFAULT_ITERATIONS = 200_000


def hash_pin(pin: str, iterations: int = PBKDF2_DEFAULT_ITERATIONS) -> str:
    """Hash a numeric PIN with a random 16-byte salt using PBKDF2-SHA256."""
    pin_clean = pin.strip()
    if not pin_clean:
        raise ValueError("PIN must not be empty")
    salt = secrets.token_bytes(16)
    digest = hashlib.pbkdf2_hmac("sha256", pin_clean.encode("utf-8"), salt, iterations)
    return f"{PBKDF2_SCHEME}${iterations}${salt.hex()}${digest.hex()}"


def verify_pin(pin: str, stored_hash: str) -> bool:
    """Verify a candidate PIN against a salted PBKDF2-SHA256 hash string."""
    parts = stored_hash.split("$")
    if len(parts) != 4 or parts[0] != PBKDF2_SCHEME:
        return False
    try:
        iterations = int(parts[1])
        salt = bytes.fromhex(parts[2])
        expected = bytes.fromhex(parts[3])
    except ValueError:
        return False
    if iterations < 10_000 or not salt or not expected:
        return False
    candidate = hashlib.pbkdf2_hmac("sha256", pin.strip().encode("utf-8"), salt, iterations)
    return hmac.compare_digest(candidate, expected)


def load_uid_pin_db(path: Path) -> Dict[str, str]:
    """Load UID -> PBKDF2 hash mapping from a local JSON file."""
    if not path.exists():
        print(f"WARNING: UID/PIN mapping file not found at {path}. No UIDs registered.", flush=True)
        return {}
    with path.open("r", encoding="utf-8") as fh:
        raw = json.load(fh)
    if not isinstance(raw, dict):
        raise RuntimeError("UID_PIN_DB file must contain a JSON object mapping UID -> PBKDF2 hash")
    out: Dict[str, str] = {}
    for k, v in raw.items():
        uid = str(k).strip().upper()
        val = str(v).strip()
        if not val.startswith(f"{PBKDF2_SCHEME}$"):
            raise RuntimeError(
                f"Plaintext or unsupported PIN format for UID {uid}. "
                "Generate hashes with: py app.py --hash-pin"
            )
        out[uid] = val
    return out


# ---------------------------------------------------------------------------
# Crypto & Encoding Helpers
# ---------------------------------------------------------------------------
def pkcs7_unpad(data: bytes) -> bytes:
    if not data:
        raise ValueError("empty plaintext")
    pad_len = data[-1]
    if pad_len < 1 or pad_len > 16:
        raise ValueError("invalid PKCS7 pad length")
    if data[-pad_len:] != bytes([pad_len]) * pad_len:
        raise ValueError("invalid PKCS7 padding bytes")
    return data[:-pad_len]


def decrypt_payload(aes_key: bytes, iv_hex: str, cipher_hex: str) -> Dict[str, str]:
    iv = bytes.fromhex(iv_hex)
    ct = bytes.fromhex(cipher_hex)
    if len(iv) != 16:
        raise ValueError("IV must be 16 bytes")
    if len(ct) == 0 or (len(ct) % 16) != 0:
        raise ValueError("Ciphertext must be multiple of 16 bytes")

    cipher = AES.new(aes_key, AES.MODE_CBC, iv=iv)
    pt_padded = cipher.decrypt(ct)
    pt = pkcs7_unpad(pt_padded)

    obj = json.loads(pt.decode("utf-8"))
    if not isinstance(obj, dict):
        raise ValueError("payload JSON must be object")
    return obj


def _b64u_encode(raw: bytes) -> str:
    return base64.urlsafe_b64encode(raw).rstrip(b"=").decode("ascii")


def _b64u_decode(text: str) -> bytes:
    pad = "=" * ((4 - (len(text) % 4)) % 4)
    return base64.urlsafe_b64decode(text + pad)


def sign_session_token(secret: bytes, payload: Dict[str, Any]) -> str:
    body = json.dumps(payload, separators=(",", ":"), sort_keys=True).encode("utf-8")
    body_b64 = _b64u_encode(body)
    sig = hmac.new(secret, body_b64.encode("ascii"), hashlib.sha256).digest()
    return f"{body_b64}.{_b64u_encode(sig)}"


def verify_session_token_sig(secret: bytes, token: str, now_ts: float) -> Optional[Dict[str, Any]]:
    parts = token.strip().split(".")
    if len(parts) != 2:
        return None
    body_b64, sig_b64 = parts
    expected_sig = _b64u_encode(hmac.new(secret, body_b64.encode("ascii"), hashlib.sha256).digest())
    if not hmac.compare_digest(sig_b64, expected_sig):
        return None
    try:
        payload = json.loads(_b64u_decode(body_b64).decode("utf-8"))
    except Exception:  # noqa: BLE001
        return None
    if not isinstance(payload, dict):
        return None
    if float(payload.get("exp", 0)) <= now_ts:
        return None
    if not payload.get("uid") or not payload.get("jti"):
        return None
    return payload


# ---------------------------------------------------------------------------
# Persistent SQLite State Store
# ---------------------------------------------------------------------------
class StateStore:
    """Thread-safe SQLite store for OTPs, nonces, lockouts, audit events, and sessions."""

    def __init__(self, db_path: str, max_events: int = 1000) -> None:
        self._lock = threading.Lock()
        self._max_events = max_events
        self._conn = sqlite3.connect(db_path, check_same_thread=False)
        self._conn.row_factory = sqlite3.Row
        with self._lock:
            self._conn.execute("PRAGMA journal_mode=WAL;")
            self._conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS otps (
                    uid TEXT PRIMARY KEY,
                    otp_hash TEXT NOT NULL,
                    created_at REAL NOT NULL,
                    attempts INTEGER NOT NULL DEFAULT 0
                );
                CREATE TABLE IF NOT EXISTS used_nonces (
                    nonce TEXT PRIMARY KEY,
                    used_at REAL NOT NULL
                );
                CREATE TABLE IF NOT EXISTS pin_lockouts (
                    uid TEXT PRIMARY KEY,
                    failed_attempts INTEGER NOT NULL DEFAULT 0,
                    locked_until REAL NOT NULL DEFAULT 0
                );
                CREATE TABLE IF NOT EXISTS events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    time TEXT NOT NULL,
                    event TEXT NOT NULL,
                    uid TEXT NOT NULL DEFAULT '',
                    status TEXT NOT NULL DEFAULT '',
                    reason TEXT NOT NULL DEFAULT '',
                    detail TEXT NOT NULL DEFAULT ''
                );
                CREATE TABLE IF NOT EXISTS sessions (
                    jti TEXT PRIMARY KEY,
                    uid TEXT NOT NULL,
                    token TEXT NOT NULL,
                    created_at REAL NOT NULL,
                    expires_at REAL NOT NULL,
                    claimed INTEGER NOT NULL DEFAULT 0,
                    revoked INTEGER NOT NULL DEFAULT 0
                );
                """
            )
            self._conn.commit()

    def close(self) -> None:
        with self._lock:
            self._conn.close()

    def push_event(
        self,
        time_iso: str,
        event: str,
        uid: str = "",
        status: str = "",
        reason: str = "",
        detail: str = "",
    ) -> None:
        with self._lock:
            self._conn.execute(
                "INSERT INTO events (time, event, uid, status, reason, detail) VALUES (?, ?, ?, ?, ?, ?)",
                (time_iso, event, uid, status, reason, detail),
            )
            self._conn.execute(
                "DELETE FROM events WHERE id <= (SELECT COALESCE(MAX(id), 0) - ? FROM events)",
                (self._max_events,),
            )
            self._conn.commit()

    def list_events(self, limit: int) -> list[Dict[str, Any]]:
        with self._lock:
            rows = self._conn.execute(
                "SELECT id, time, event, uid, status, reason, detail FROM events ORDER BY id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        return [dict(r) for r in reversed(rows)]

    # --- PIN lockouts ---
    def get_pin_lockout(self, uid: str, now_ts: float) -> Tuple[int, float]:
        with self._lock:
            row = self._conn.execute(
                "SELECT failed_attempts, locked_until FROM pin_lockouts WHERE uid = ?",
                (uid,),
            ).fetchone()
            if not row:
                return 0, 0.0
            locked_until = float(row["locked_until"])
            failed = int(row["failed_attempts"])
            if locked_until > 0 and now_ts >= locked_until:
                self._conn.execute("DELETE FROM pin_lockouts WHERE uid = ?", (uid,))
                self._conn.commit()
                return 0, 0.0
            return failed, locked_until

    def record_pin_failure(self, uid: str, now_ts: float, max_attempts: int, lockout_seconds: int) -> Tuple[int, float]:
        with self._lock:
            row = self._conn.execute(
                "SELECT failed_attempts, locked_until FROM pin_lockouts WHERE uid = ?",
                (uid,),
            ).fetchone()
            failed = int(row["failed_attempts"]) if row else 0
            locked_until = float(row["locked_until"]) if row else 0.0
            if locked_until > 0 and now_ts >= locked_until:
                failed = 0
                locked_until = 0.0
            failed += 1
            if failed >= max_attempts:
                locked_until = now_ts + lockout_seconds
            self._conn.execute(
                """
                INSERT INTO pin_lockouts (uid, failed_attempts, locked_until)
                VALUES (?, ?, ?)
                ON CONFLICT(uid) DO UPDATE SET
                    failed_attempts = excluded.failed_attempts,
                    locked_until = excluded.locked_until
                """,
                (uid, failed, locked_until),
            )
            self._conn.commit()
            return failed, locked_until

    def clear_pin_failures(self, uid: str) -> None:
        with self._lock:
            self._conn.execute("DELETE FROM pin_lockouts WHERE uid = ?", (uid,))
            self._conn.commit()

    # --- OTP state ---
    def get_otp(self, uid: str) -> Optional[Dict[str, Any]]:
        with self._lock:
            row = self._conn.execute(
                "SELECT uid, otp_hash, created_at, attempts FROM otps WHERE uid = ?",
                (uid,),
            ).fetchone()
            return dict(row) if row else None

    def set_otp(self, uid: str, otp_hash: str, created_at: float) -> None:
        with self._lock:
            self._conn.execute(
                """
                INSERT INTO otps (uid, otp_hash, created_at, attempts)
                VALUES (?, ?, ?, 0)
                ON CONFLICT(uid) DO UPDATE SET
                    otp_hash = excluded.otp_hash,
                    created_at = excluded.created_at,
                    attempts = 0
                """,
                (uid, otp_hash, created_at),
            )
            self._conn.commit()

    def increment_otp_attempts(self, uid: str) -> int:
        with self._lock:
            self._conn.execute("UPDATE otps SET attempts = attempts + 1 WHERE uid = ?", (uid,))
            self._conn.commit()
            row = self._conn.execute("SELECT attempts FROM otps WHERE uid = ?", (uid,)).fetchone()
            return int(row["attempts"]) if row else 0

    def delete_otp(self, uid: str) -> None:
        with self._lock:
            self._conn.execute("DELETE FROM otps WHERE uid = ?", (uid,))
            self._conn.commit()

    # --- Anti-replay nonces ---
    def check_and_store_nonce(self, nonce: str, now_ts: float, ttl_seconds: int) -> bool:
        """Return True if nonce was already used (replay); otherwise store it and return False."""
        cutoff = now_ts - ttl_seconds
        with self._lock:
            self._conn.execute("DELETE FROM used_nonces WHERE used_at < ?", (cutoff,))
            existing = self._conn.execute(
                "SELECT 1 FROM used_nonces WHERE nonce = ?",
                (nonce,),
            ).fetchone()
            if existing:
                self._conn.commit()
                return True
            self._conn.execute(
                "INSERT INTO used_nonces (nonce, used_at) VALUES (?, ?)",
                (nonce, now_ts),
            )
            self._conn.commit()
            return False

    # --- Sessions ---
    def create_session(self, jti: str, uid: str, token: str, now_ts: float, expires_at: float) -> None:
        with self._lock:
            self._conn.execute("DELETE FROM sessions WHERE expires_at <= ?", (now_ts,))
            self._conn.execute(
                """
                INSERT INTO sessions (jti, uid, token, created_at, expires_at, claimed, revoked)
                VALUES (?, ?, ?, ?, ?, 0, 0)
                """,
                (jti, uid, token, now_ts, expires_at),
            )
            self._conn.commit()

    def claim_latest_session(self, uid: str, now_ts: float, max_claim_age_seconds: int = 120) -> Optional[Dict[str, Any]]:
        min_created = now_ts - max_claim_age_seconds
        with self._lock:
            row = self._conn.execute(
                """
                SELECT jti, uid, token, expires_at
                FROM sessions
                WHERE uid = ? AND claimed = 0 AND revoked = 0 AND expires_at > ? AND created_at >= ?
                ORDER BY created_at DESC LIMIT 1
                """,
                (uid, now_ts, min_created),
            ).fetchone()
            if not row:
                return None
            self._conn.execute("UPDATE sessions SET claimed = 1 WHERE jti = ?", (row["jti"],))
            self._conn.commit()
            return dict(row)

    def is_session_active(self, jti: str, now_ts: float) -> bool:
        with self._lock:
            row = self._conn.execute(
                "SELECT expires_at, revoked FROM sessions WHERE jti = ?",
                (jti,),
            ).fetchone()
            if not row:
                return False
            return int(row["revoked"]) == 0 and float(row["expires_at"]) > now_ts

    def revoke_session(self, jti: str) -> None:
        with self._lock:
            self._conn.execute("UPDATE sessions SET revoked = 1 WHERE jti = ?", (jti,))
            self._conn.commit()


# ---------------------------------------------------------------------------
# Application Factory
# ---------------------------------------------------------------------------
def create_app(overrides: Optional[Dict[str, Any]] = None) -> Flask:
    cfg = overrides or {}
    app = Flask(__name__)

    aes_key_raw = str(cfg.get("AES_KEY", os.getenv("AES_KEY", "")))
    if not aes_key_raw:
        raise RuntimeError("AES_KEY environment variable must be set (16 bytes for AES-128)")
    aes_key = aes_key_raw.encode("utf-8")
    if len(aes_key) != 16:
        raise RuntimeError("AES_KEY must be exactly 16 bytes for AES-128")

    session_secret_raw = str(cfg.get("SESSION_SECRET", os.getenv("SESSION_SECRET", "")))
    if session_secret_raw:
        session_secret = session_secret_raw.encode("utf-8")
    else:
        session_secret = hmac.new(aes_key, b"medpass-session-key-v1", hashlib.sha256).digest()

    otp_ttl_seconds = int(cfg.get("OTP_TTL_SECONDS", os.getenv("OTP_TTL_SECONDS", "180")))
    otp_max_attempts = int(cfg.get("OTP_MAX_ATTEMPTS", os.getenv("OTP_MAX_ATTEMPTS", "3")))
    otp_cooldown_seconds = int(cfg.get("OTP_COOLDOWN_SECONDS", os.getenv("OTP_COOLDOWN_SECONDS", "10")))
    nonce_ttl_seconds = int(cfg.get("NONCE_TTL_SECONDS", os.getenv("NONCE_TTL_SECONDS", "600")))
    pin_max_attempts = int(cfg.get("PIN_MAX_ATTEMPTS", os.getenv("PIN_MAX_ATTEMPTS", "5")))
    pin_lockout_seconds = int(cfg.get("PIN_LOCKOUT_SECONDS", os.getenv("PIN_LOCKOUT_SECONDS", "300")))
    session_ttl_seconds = int(cfg.get("SESSION_TTL_SECONDS", os.getenv("SESSION_TTL_SECONDS", "600")))
    rate_limit_max = int(cfg.get("RATE_LIMIT_MAX_REQUESTS", os.getenv("RATE_LIMIT_MAX_REQUESTS", "30")))
    rate_limit_window = int(cfg.get("RATE_LIMIT_WINDOW_SECONDS", os.getenv("RATE_LIMIT_WINDOW_SECONDS", "60")))

    smtp_host = str(cfg.get("SMTP_HOST", os.getenv("SMTP_HOST", "smtp.gmail.com")))
    smtp_port = int(cfg.get("SMTP_PORT", os.getenv("SMTP_PORT", "587")))
    smtp_user = str(cfg.get("SMTP_USER", os.getenv("SMTP_USER", "")))
    smtp_app_password = str(cfg.get("SMTP_APP_PASSWORD", os.getenv("SMTP_APP_PASSWORD", "")))
    smtp_from = str(cfg.get("SMTP_FROM", os.getenv("SMTP_FROM", smtp_user)))
    otp_receiver = str(cfg.get("OTP_RECEIVER", os.getenv("OTP_RECEIVER", smtp_user)))
    frontend_origin = str(cfg.get("FRONTEND_ORIGIN", os.getenv("FRONTEND_ORIGIN", "http://localhost:8080")))

    if "UID_PIN_DB" in cfg:
        uid_pin_db: Dict[str, str] = {
            str(k).strip().upper(): str(v).strip() for k, v in dict(cfg["UID_PIN_DB"]).items()
        }
    else:
        uid_db_path = Path(str(cfg.get("UID_PIN_DB_PATH", os.getenv("UID_PIN_DB_PATH", str(Path(__file__).with_name("uid_pin_db.json"))))))
        uid_pin_db = load_uid_pin_db(uid_db_path)

    state_db_path = str(cfg.get("STATE_DB_PATH", os.getenv("STATE_DB_PATH", str(Path(__file__).with_name("passport_state.db")))))
    store = StateStore(state_db_path)

    now_fn: Callable[[], float] = cfg.get("NOW_FN", time.time)
    rate_lock = threading.Lock()
    ip_hits: Dict[str, deque[float]] = defaultdict(deque)

    def _now() -> float:
        return float(now_fn())

    def _now_iso() -> str:
        return time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(_now()))

    def push_event(event: str, uid: str = "", status: str = "", reason: str = "", detail: str = "") -> None:
        store.push_event(_now_iso(), event, uid=uid, status=status, reason=reason, detail=detail)

    def is_rate_limited(bucket_key: str) -> bool:
        if rate_limit_max <= 0:
            return False
        now = _now()
        cutoff = now - rate_limit_window
        with rate_lock:
            q = ip_hits[bucket_key]
            while q and q[0] < cutoff:
                q.popleft()
            if len(q) >= rate_limit_max:
                return True
            q.append(now)
            return False

    def hash_otp(uid: str, otp: str) -> str:
        return hmac.new(session_secret, f"{uid}:{otp}".encode("utf-8"), hashlib.sha256).hexdigest()

    def default_send_email_otp(uid: str, otp: str) -> Tuple[bool, str]:
        if not smtp_user or not smtp_app_password:
            return False, "SMTP_USER or SMTP_APP_PASSWORD not configured"

        subject = "Secure Digital Medical Passport - OTP Code"
        body = (
            f"UID: {uid}\n"
            f"OTP: {otp}\n"
            f"This code expires in {otp_ttl_seconds} seconds.\n"
        )

        msg = MIMEText(body)
        msg["Subject"] = subject
        msg["From"] = smtp_from
        msg["To"] = otp_receiver

        try:
            with smtplib.SMTP(smtp_host, smtp_port, timeout=10) as server:
                server.starttls()
                server.login(smtp_user, smtp_app_password)
                server.sendmail(smtp_from, [otp_receiver], msg.as_string())
            return True, "sent"
        except Exception as exc:  # noqa: BLE001
            return False, str(exc)

    send_email_otp_fn: Callable[[str, str], Tuple[bool, str]] = cfg.get("EMAIL_SENDER", default_send_email_otp)

    def issue_session(uid: str) -> Tuple[str, float]:
        now = _now()
        expires_at = now + session_ttl_seconds
        jti = secrets.token_hex(16)
        token = sign_session_token(
            session_secret,
            {"jti": jti, "uid": uid, "iat": int(now), "exp": int(expires_at)},
        )
        store.create_session(jti, uid, token, now, expires_at)
        return token, expires_at

    def extract_bearer_token() -> str:
        auth = request.headers.get("Authorization", "").strip()
        if auth.lower().startswith("bearer "):
            return auth[7:].strip()
        return ""

    @app.after_request
    def add_cors_headers(response):
        response.headers["Access-Control-Allow-Origin"] = frontend_origin
        response.headers["Access-Control-Allow-Headers"] = "Content-Type, Authorization"
        response.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS"
        return response

    @app.get("/health")
    def health():
        return jsonify(
            {
                "status": "ok",
                "ok": True,
                "otp_ttl_seconds": otp_ttl_seconds,
                "otp_max_attempts": otp_max_attempts,
                "pin_max_attempts": pin_max_attempts,
                "nonce_ttl_seconds": nonce_ttl_seconds,
                "registered_uid_count": len(uid_pin_db),
            }
        ), 200

    @app.get("/health/otp")
    def health_otp():
        return health()

    @app.get("/api/events")
    def api_events():
        try:
            limit = int(request.args.get("limit", "50"))
        except ValueError:
            limit = 50
        limit = max(1, min(200, limit))
        return jsonify({"events": store.list_events(limit)}), 200

    @app.post("/scan_uid")
    def scan_uid():
        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()

        if not uid:
            push_event("uid_scanned", uid=uid, status="invalid", reason="missing_uid")
            return jsonify({"status": "INVALID", "reason": "missing_uid"}), 400

        if uid not in uid_pin_db:
            push_event("uid_scanned", uid=uid, status="unknown_uid")
            return jsonify({"status": "UNKNOWN_UID", "uid": uid}), 200

        push_event("uid_scanned", uid=uid, status="scanned")
        return jsonify({"status": "UID_SCANNED", "uid": uid}), 200

    @app.post("/pin_progress")
    def pin_progress():
        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()
        try:
            count = int(body.get("count", 0))
        except (TypeError, ValueError):
            count = 0
        try:
            total = int(body.get("total", 4))
        except (TypeError, ValueError):
            total = 4

        count = max(0, min(12, count))
        total = max(1, min(12, total))
        if uid:
            push_event("pin_progress", uid=uid, status="receiving", detail=f"{count}/{total}")
        return jsonify({"status": "ok", "uid": uid, "count": count, "total": total}), 200

    @app.post("/otp_progress")
    def otp_progress():
        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()
        try:
            count = int(body.get("count", 0))
        except (TypeError, ValueError):
            count = 0
        try:
            total = int(body.get("total", 6))
        except (TypeError, ValueError):
            total = 6

        count = max(0, min(12, count))
        total = max(1, min(12, total))
        if uid:
            push_event("otp_progress", uid=uid, status="receiving", detail=f"{count}/{total}")
        return jsonify({"status": "ok", "uid": uid, "count": count, "total": total}), 200

    @app.post("/auth_uid_pin")
    def auth_uid_pin():
        client_ip = request.remote_addr or "unknown"
        if is_rate_limited(f"pin:{client_ip}"):
            return jsonify({"status": "ACCESS_DENIED", "reason": "rate_limited"}), 429

        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()
        pin = str(body.get("pin", "")).strip()

        if not uid or not pin:
            push_event("auth_uid_pin", uid=uid, status="access_denied", reason="missing_fields")
            return jsonify({"status": "ACCESS_DENIED", "reason": "missing_fields"}), 400

        if uid not in uid_pin_db:
            push_event("auth_uid_pin", uid=uid, status="access_denied", reason="unknown_uid")
            return jsonify({"status": "ACCESS_DENIED", "reason": "unknown_uid"}), 403

        now = _now()
        _, locked_until = store.get_pin_lockout(uid, now)
        if locked_until > now:
            retry_after = max(1, int(locked_until - now))
            push_event("auth_uid_pin", uid=uid, status="access_denied", reason="pin_locked")
            return jsonify({"status": "ACCESS_DENIED", "reason": "pin_locked", "retry_after": retry_after}), 429

        if not verify_pin(pin, uid_pin_db[uid]):
            failed, new_locked_until = store.record_pin_failure(uid, now, pin_max_attempts, pin_lockout_seconds)
            if new_locked_until > now:
                push_event("auth_uid_pin", uid=uid, status="access_denied", reason="pin_locked")
                return jsonify(
                    {
                        "status": "ACCESS_DENIED",
                        "reason": "pin_locked",
                        "retry_after": max(1, int(new_locked_until - now)),
                    }
                ), 429
            push_event("auth_uid_pin", uid=uid, status="access_denied", reason="bad_pin")
            return jsonify(
                {
                    "status": "ACCESS_DENIED",
                    "reason": "bad_pin",
                    "attempts_remaining": max(0, pin_max_attempts - failed),
                }
            ), 403

        store.clear_pin_failures(uid)
        print(f"UID_PIN ACCESS_GRANTED uid={uid}", flush=True)
        push_event("auth_uid_pin", uid=uid, status="access_granted")
        return jsonify({"status": "ACCESS_GRANTED", "uid": uid}), 200

    @app.post("/generate_otp")
    def generate_otp():
        client_ip = request.remote_addr or "unknown"
        if is_rate_limited(f"gen_otp:{client_ip}"):
            return jsonify({"status": "ACCESS_DENIED", "reason": "rate_limited"}), 429

        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()

        if not uid:
            push_event("generate_otp", uid=uid, status="access_denied", reason="missing_uid")
            return jsonify({"status": "ACCESS_DENIED", "reason": "missing_uid"}), 400

        if uid not in uid_pin_db:
            push_event("generate_otp", uid=uid, status="access_denied", reason="unknown_uid")
            return jsonify({"status": "ACCESS_DENIED", "reason": "unknown_uid"}), 403

        now = _now()
        _, locked_until = store.get_pin_lockout(uid, now)
        if locked_until > now:
            push_event("generate_otp", uid=uid, status="access_denied", reason="pin_locked")
            return jsonify({"status": "ACCESS_DENIED", "reason": "pin_locked"}), 429

        existing = store.get_otp(uid)
        if existing and otp_cooldown_seconds > 0:
            elapsed = now - float(existing["created_at"])
            if elapsed < otp_cooldown_seconds:
                retry_after = max(1, int(otp_cooldown_seconds - elapsed))
                return jsonify({"status": "ACCESS_DENIED", "reason": "rate_limited", "retry_after": retry_after}), 429

        otp = f"{secrets.randbelow(1_000_000):06d}"
        store.set_otp(uid, hash_otp(uid, otp), now)

        ok, msg = send_email_otp_fn(uid, otp)
        if not ok:
            store.delete_otp(uid)
            push_event("generate_otp", uid=uid, status="access_denied", reason="email_send_failed")
            return jsonify({"status": "ACCESS_DENIED", "reason": f"email_send_failed:{msg}"}), 500

        print(f"OTP generated uid={uid}", flush=True)
        push_event("generate_otp", uid=uid, status="otp_sent")
        return jsonify({"status": "OTP_SENT", "uid": uid, "expires_in": otp_ttl_seconds}), 200

    def _check_otp_entry(uid: str, otp: str) -> Tuple[bool, Optional[Tuple[Dict[str, Any], int]]]:
        otp_entry = store.get_otp(uid)
        if not otp_entry:
            return False, ({"status": "ACCESS_DENIED", "reason": "no_active_otp"}, 403)

        now = _now()
        age = now - float(otp_entry["created_at"])
        if age > otp_ttl_seconds:
            store.delete_otp(uid)
            return False, ({"status": "ACCESS_DENIED", "reason": "otp_expired"}, 403)

        candidate_hash = hash_otp(uid, otp)
        if not hmac.compare_digest(candidate_hash, str(otp_entry["otp_hash"])):
            attempts = store.increment_otp_attempts(uid)
            if attempts >= otp_max_attempts:
                store.delete_otp(uid)
                return False, ({"status": "ACCESS_DENIED", "reason": "too_many_otp_attempts"}, 429)
            remaining = max(0, otp_ttl_seconds - int(age))
            return False, (
                {
                    "status": "ACCESS_DENIED",
                    "reason": "wrong_otp",
                    "attempts": attempts,
                    "attempts_remaining": max(0, otp_max_attempts - attempts),
                    "remaining_seconds": remaining,
                },
                403,
            )

        return True, None

    @app.post("/verify_otp_simple")
    def verify_otp_simple():
        client_ip = request.remote_addr or "unknown"
        if is_rate_limited(f"otp_simple:{client_ip}"):
            return jsonify({"status": "ACCESS_DENIED", "reason": "rate_limited"}), 429

        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()
        otp = str(body.get("otp", "")).strip()

        if not uid or not otp:
            push_event("verify_otp", uid=uid, status="access_denied", reason="missing_fields")
            return jsonify({"status": "ACCESS_DENIED", "reason": "missing_fields"}), 400

        if uid not in uid_pin_db:
            push_event("verify_otp", uid=uid, status="access_denied", reason="unknown_uid")
            return jsonify({"status": "ACCESS_DENIED", "reason": "unknown_uid"}), 403

        ok, err = _check_otp_entry(uid, otp)
        if not ok and err is not None:
            payload, code = err
            push_event("verify_otp", uid=uid, status="access_denied", reason=str(payload["reason"]))
            return jsonify(payload), code

        store.delete_otp(uid)
        issue_session(uid)
        print(f"OTP_SIMPLE ACCESS_GRANTED uid={uid}", flush=True)
        push_event("verify_otp", uid=uid, status="access_granted")
        return jsonify({"status": "ACCESS_GRANTED", "uid": uid}), 200

    @app.post("/verify_otp")
    def verify_otp():
        resp, code = verify_otp_simple()
        payload = resp.get_json(silent=True) or {}
        status = str(payload.get("status", "")).strip().lower()
        out: Dict[str, Any] = {"status": status}
        for key in ("uid", "reason", "remaining_seconds", "attempts_remaining"):
            if key in payload:
                out[key] = payload[key]
        return jsonify(out), code

    @app.post("/verify")
    def verify():
        client_ip = request.remote_addr or "unknown"
        if is_rate_limited(f"verify:{client_ip}"):
            return jsonify({"status": "ACCESS_DENIED", "reason": "rate_limited"}), 429

        body = request.get_json(silent=True) or {}
        iv_hex = str(body.get("iv", "")).strip()
        cipher_hex = str(body.get("data", "")).strip()

        if not iv_hex or not cipher_hex:
            push_event("verify_otp", status="access_denied", reason="missing_fields")
            return jsonify({"status": "ACCESS_DENIED", "reason": "missing_fields"}), 400

        try:
            payload = decrypt_payload(aes_key, iv_hex, cipher_hex)
        except Exception as exc:  # noqa: BLE001
            push_event("verify_otp", status="access_denied", reason="decrypt_failed")
            return jsonify({"status": "ACCESS_DENIED", "reason": f"decrypt_failed:{exc}"}), 403

        uid = str(payload.get("uid", "")).strip().upper()
        pin = str(payload.get("pin", "")).strip()
        otp = str(payload.get("otp", "")).strip()
        nonce_r = str(payload.get("R", "")).strip()
        rx_hash = str(payload.get("hash", "")).strip().upper()

        if not uid or not pin or not otp or not nonce_r or not rx_hash:
            push_event("verify_otp", uid=uid, status="access_denied", reason="payload_missing_fields")
            return jsonify({"status": "ACCESS_DENIED", "reason": "payload_missing_fields"}), 400

        # 1) UID exists
        if uid not in uid_pin_db:
            push_event("verify_otp", uid=uid, status="access_denied", reason="unknown_uid")
            return jsonify({"status": "ACCESS_DENIED", "reason": "unknown_uid"}), 403

        # 2) PIN lockout & salted PBKDF2 check
        now = _now()
        _, locked_until = store.get_pin_lockout(uid, now)
        if locked_until > now:
            push_event("verify_otp", uid=uid, status="access_denied", reason="pin_locked")
            return jsonify({"status": "ACCESS_DENIED", "reason": "pin_locked"}), 429

        if not verify_pin(pin, uid_pin_db[uid]):
            _, new_locked_until = store.record_pin_failure(uid, now, pin_max_attempts, pin_lockout_seconds)
            reason = "pin_locked" if new_locked_until > now else "bad_pin"
            code = 429 if new_locked_until > now else 403
            push_event("verify_otp", uid=uid, status="access_denied", reason=reason)
            return jsonify({"status": "ACCESS_DENIED", "reason": reason}), code

        store.clear_pin_failures(uid)

        # 3) OTP valid + not expired + attempt limit
        ok, err = _check_otp_entry(uid, otp)
        if not ok and err is not None:
            err_payload, code = err
            push_event("verify_otp", uid=uid, status="access_denied", reason=str(err_payload["reason"]))
            return jsonify(err_payload), code

        # 4) SHA-256 integrity check
        calc_hash = hashlib.sha256((uid + pin + otp + nonce_r).encode("utf-8")).hexdigest().upper()
        if not hmac.compare_digest(calc_hash, rx_hash):
            push_event("verify_otp", uid=uid, status="access_denied", reason="bad_hash")
            return jsonify({"status": "ACCESS_DENIED", "reason": "bad_hash"}), 403

        # 5) Persistent anti-replay check with nonce R
        if store.check_and_store_nonce(nonce_r, now, nonce_ttl_seconds):
            push_event("verify_otp", uid=uid, status="access_denied", reason="replay_detected")
            return jsonify({"status": "ACCESS_DENIED", "reason": "replay_detected"}), 403

        # One-time OTP consumption + session issuance
        store.delete_otp(uid)
        issue_session(uid)

        print(f"ACCESS_GRANTED uid={uid} nonce={nonce_r}", flush=True)
        push_event("verify_otp", uid=uid, status="access_granted")
        return jsonify({"status": "ACCESS_GRANTED", "uid": uid}), 200

    @app.post("/api/session/claim")
    def claim_session():
        client_ip = request.remote_addr or "unknown"
        if is_rate_limited(f"claim:{client_ip}"):
            return jsonify({"status": "error", "reason": "rate_limited"}), 429

        body = request.get_json(silent=True) or {}
        uid = str(body.get("uid", "")).strip().upper()
        if not uid:
            return jsonify({"status": "error", "reason": "missing_uid"}), 400

        session_row = store.claim_latest_session(uid, _now())
        if not session_row:
            return jsonify({"status": "error", "reason": "no_claimable_session"}), 403

        return jsonify(
            {
                "status": "ok",
                "uid": session_row["uid"],
                "token": session_row["token"],
                "expires_at": session_row["expires_at"],
            }
        ), 200

    @app.get("/api/session/verify")
    def verify_session():
        token = extract_bearer_token()
        if not token:
            return jsonify({"valid": False, "reason": "missing_token"}), 401
        parsed = verify_session_token_sig(session_secret, token, _now())
        if not parsed or not store.is_session_active(str(parsed["jti"]), _now()):
            return jsonify({"valid": False, "reason": "invalid_or_expired_session"}), 401
        return jsonify({"valid": True, "uid": parsed["uid"], "expires_at": parsed["exp"]}), 200

    @app.post("/api/session/logout")
    def logout_session():
        token = extract_bearer_token()
        if token:
            parsed = verify_session_token_sig(session_secret, token, _now())
            if parsed:
                store.revoke_session(str(parsed["jti"]))
        return jsonify({"status": "ok"}), 200

    app.config["STATE_STORE"] = store
    return app


def _cli() -> None:
    parser = argparse.ArgumentParser(description="Secure Digital Medical Passport Backend")
    parser.add_argument("--hash-pin", action="store_true", help="Interactively generate a salted PBKDF2 PIN hash")
    args = parser.parse_args()

    if args.hash_pin:
        import getpass

        uid = input("Card UID (hex): ").strip().upper()
        pin = getpass.getpass("PIN: ").strip()
        print(f'"{uid}": "{hash_pin(pin)}"')
        return

    app = create_app()
    print("Secure Medical Passport server boot", flush=True)
    app.run(host="0.0.0.0", port=5000, debug=False)


if __name__ == "__main__":
    _cli()
