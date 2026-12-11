"""Automated unit & integration tests for the Secure Digital Medical Passport backend."""

from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

import pytest
from Crypto.Cipher import AES

BACKEND_DIR = Path(__file__).resolve().parents[1] / "backend"
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

import app as backend_app  # noqa: E402


AES_TEST_KEY = "0123456789abcdef"
TEST_UID = "A1B2C3D4"
TEST_PIN = "4821"


def pkcs7_pad(data: bytes) -> bytes:
    pad_len = 16 - (len(data) % 16)
    return data + bytes([pad_len]) * pad_len


def build_encrypted_verify_body(
    uid: str,
    pin: str,
    otp: str,
    nonce: str,
    aes_key: str = AES_TEST_KEY,
    override_hash: str | None = None,
) -> dict[str, str]:
    digest = override_hash or hashlib.sha256(f"{uid}{pin}{otp}{nonce}".encode("utf-8")).hexdigest().upper()
    plain = json.dumps(
        {"uid": uid, "pin": pin, "otp": otp, "R": nonce, "hash": digest},
        separators=(",", ":"),
    ).encode("utf-8")
    iv = b"\x11" * 16
    cipher = AES.new(aes_key.encode("utf-8"), AES.MODE_CBC, iv=iv)
    ct = cipher.encrypt(pkcs7_pad(plain))
    return {"iv": iv.hex().upper(), "data": ct.hex().upper()}


@pytest.fixture()
def env_ctx(tmp_path: Path):
    clock = [1_700_000_000.0]
    sent_otps: list[tuple[str, str]] = []
    db_file = tmp_path / "state.db"
    uid_db = {TEST_UID: backend_app.hash_pin(TEST_PIN, iterations=10_000)}

    def fake_send_email(uid: str, otp: str) -> tuple[bool, str]:
        sent_otps.append((uid, otp))
        return True, "sent"

    def make_app(**extra_cfg):
        cfg = {
            "AES_KEY": AES_TEST_KEY,
            "SESSION_SECRET": "test-session-secret-32-bytes-min",
            "UID_PIN_DB": uid_db,
            "STATE_DB_PATH": str(db_file),
            "EMAIL_SENDER": fake_send_email,
            "NOW_FN": lambda: clock[0],
            "OTP_TTL_SECONDS": 180,
            "OTP_MAX_ATTEMPTS": 3,
            "OTP_COOLDOWN_SECONDS": 0,
            "PIN_MAX_ATTEMPTS": 3,
            "PIN_LOCKOUT_SECONDS": 300,
            "NONCE_TTL_SECONDS": 600,
            "RATE_LIMIT_MAX_REQUESTS": 100,
            "RATE_LIMIT_WINDOW_SECONDS": 60,
            "FRONTEND_ORIGIN": "http://localhost:8080",
        }
        cfg.update(extra_cfg)
        flask_app = backend_app.create_app(cfg)
        flask_app.config["TESTING"] = True
        return flask_app

    return {"clock": clock, "sent": sent_otps, "make_app": make_app, "db_file": db_file}


def test_aes_key_required_and_exact_length(tmp_path: Path, monkeypatch):
    monkeypatch.delenv("AES_KEY", raising=False)
    with pytest.raises(RuntimeError, match="AES_KEY"):
        backend_app.create_app({"STATE_DB_PATH": str(tmp_path / "s1.db"), "UID_PIN_DB": {}})

    with pytest.raises(RuntimeError, match="16 bytes"):
        backend_app.create_app({"AES_KEY": "short", "STATE_DB_PATH": str(tmp_path / "s2.db"), "UID_PIN_DB": {}})


def test_load_uid_pin_db_rejects_plaintext(tmp_path: Path):
    p = tmp_path / "pins.json"
    p.write_text(json.dumps({TEST_UID: "1234"}), encoding="utf-8")
    with pytest.raises(RuntimeError, match="Plaintext"):
        backend_app.load_uid_pin_db(p)


def test_full_rfid_pin_otp_aes_sha_session_flow(env_ctx, capsys):
    flask_app = env_ctx["make_app"]()
    client = flask_app.test_client()

    # 1. Scan UID
    r = client.post("/scan_uid", json={"uid": TEST_UID})
    assert r.status_code == 200
    assert r.get_json()["status"] == "UID_SCANNED"

    # 2. PIN check
    r = client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": TEST_PIN})
    assert r.status_code == 200
    assert r.get_json()["status"] == "ACCESS_GRANTED"

    # 3. Generate OTP
    r = client.post("/generate_otp", json={"uid": TEST_UID})
    assert r.status_code == 200
    assert r.get_json()["status"] == "OTP_SENT"
    assert len(env_ctx["sent"]) == 1
    otp = env_ctx["sent"][0][1]

    # Ensure plaintext OTP is NOT printed to stdout
    captured = capsys.readouterr()
    assert otp not in captured.out

    # 4. Verify encrypted AES-128-CBC + SHA-256 + nonce R payload
    body = build_encrypted_verify_body(TEST_UID, TEST_PIN, otp, "987654321")
    r = client.post("/verify", json=body)
    assert r.status_code == 200
    assert r.get_json()["status"] == "ACCESS_GRANTED"

    # 5. Claim single-use session token, verify it, and log out
    r = client.post("/api/session/claim", json={"uid": TEST_UID})
    assert r.status_code == 200
    token = r.get_json()["token"]

    # Second claim must fail (one-time)
    r2 = client.post("/api/session/claim", json={"uid": TEST_UID})
    assert r2.status_code == 403

    r = client.get("/api/session/verify", headers={"Authorization": f"Bearer {token}"})
    assert r.status_code == 200
    assert r.get_json()["valid"] is True
    assert r.get_json()["uid"] == TEST_UID

    r = client.post("/api/session/logout", headers={"Authorization": f"Bearer {token}"})
    assert r.status_code == 200

    r = client.get("/api/session/verify", headers={"Authorization": f"Bearer {token}"})
    assert r.status_code == 401
    flask_app.config["STATE_STORE"].close()


def test_tampered_ciphertext_and_bad_hash_rejected(env_ctx):
    flask_app = env_ctx["make_app"]()
    client = flask_app.test_client()

    client.post("/generate_otp", json={"uid": TEST_UID})
    otp = env_ctx["sent"][0][1]

    # Tampered ciphertext
    body = build_encrypted_verify_body(TEST_UID, TEST_PIN, otp, "111222333")
    tampered_ct = ("00" if body["data"][:2] != "00" else "FF") + body["data"][2:]
    r = client.post("/verify", json={"iv": body["iv"], "data": tampered_ct})
    assert r.status_code == 403
    assert "decrypt_failed" in r.get_json()["reason"]

    # Tampered SHA-256 hash
    bad_hash_body = build_encrypted_verify_body(TEST_UID, TEST_PIN, otp, "111222333", override_hash="A" * 64)
    r = client.post("/verify", json=bad_hash_body)
    assert r.status_code == 403
    assert r.get_json()["reason"] == "bad_hash"
    flask_app.config["STATE_STORE"].close()


def test_otp_expiration_and_attempt_lockout(env_ctx):
    flask_app = env_ctx["make_app"]()
    client = flask_app.test_client()

    # Expiry check
    client.post("/generate_otp", json={"uid": TEST_UID})
    otp = env_ctx["sent"][0][1]
    env_ctx["clock"][0] += 181.0
    body = build_encrypted_verify_body(TEST_UID, TEST_PIN, otp, "444555666")
    r = client.post("/verify", json=body)
    assert r.status_code == 403
    assert r.get_json()["reason"] == "otp_expired"

    # Attempt limit check (3 wrong OTPs invalidate active OTP)
    client.post("/generate_otp", json={"uid": TEST_UID})
    for idx in range(2):
        r = client.post("/verify_otp_simple", json={"uid": TEST_UID, "otp": "999999"})
        assert r.status_code == 403
        assert r.get_json()["reason"] == "wrong_otp"
        assert r.get_json()["attempts"] == idx + 1

    r = client.post("/verify_otp_simple", json={"uid": TEST_UID, "otp": "999999"})
    assert r.status_code == 429
    assert r.get_json()["reason"] == "too_many_otp_attempts"

    # Active OTP was invalidated
    r = client.post("/verify_otp_simple", json={"uid": TEST_UID, "otp": env_ctx["sent"][1][1]})
    assert r.status_code == 403
    assert r.get_json()["reason"] == "no_active_otp"
    flask_app.config["STATE_STORE"].close()


def test_nonce_replay_persists_across_restart(env_ctx):
    app1 = env_ctx["make_app"]()
    c1 = app1.test_client()
    c1.post("/generate_otp", json={"uid": TEST_UID})
    otp1 = env_ctx["sent"][0][1]

    nonce = "777888999"
    r1 = c1.post("/verify", json=build_encrypted_verify_body(TEST_UID, TEST_PIN, otp1, nonce))
    assert r1.status_code == 200
    app1.config["STATE_STORE"].close()

    # Simulated server restart opening the same SQLite DB
    app2 = env_ctx["make_app"]()
    c2 = app2.test_client()
    c2.post("/generate_otp", json={"uid": TEST_UID})
    otp2 = env_ctx["sent"][1][1]

    r2 = c2.post("/verify", json=build_encrypted_verify_body(TEST_UID, TEST_PIN, otp2, nonce))
    assert r2.status_code == 403
    assert r2.get_json()["reason"] == "replay_detected"
    app2.config["STATE_STORE"].close()


def test_pin_lockout_and_rate_limiting(env_ctx):
    flask_app = env_ctx["make_app"](RATE_LIMIT_MAX_REQUESTS=6, RATE_LIMIT_WINDOW_SECONDS=60)
    client = flask_app.test_client()

    # 3 bad PINs trigger lockout (PIN_MAX_ATTEMPTS=3)
    for _ in range(2):
        r = client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": "0000"})
        assert r.status_code == 403
        assert r.get_json()["reason"] == "bad_pin"

    r = client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": "0000"})
    assert r.status_code == 429
    assert r.get_json()["reason"] == "pin_locked"

    # Even the correct PIN is rejected while locked
    r = client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": TEST_PIN})
    assert r.status_code == 429
    assert r.get_json()["reason"] == "pin_locked"

    # Hitting rate limit (limit=6, already 4 requests made)
    client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": TEST_PIN})
    client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": TEST_PIN})
    r = client.post("/auth_uid_pin", json={"uid": TEST_UID, "pin": TEST_PIN})
    assert r.status_code == 429
    assert r.get_json()["reason"] == "rate_limited"
    flask_app.config["STATE_STORE"].close()


def test_cors_restricted_to_configured_origin(env_ctx):
    flask_app = env_ctx["make_app"]()
    r = flask_app.test_client().get("/health")
    assert r.headers["Access-Control-Allow-Origin"] == "http://localhost:8080"
    flask_app.config["STATE_STORE"].close()
