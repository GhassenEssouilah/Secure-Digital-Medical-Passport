/*
 * secure_passport_esp32.ino
 *
 * STM32 -> ESP32 UART protocol
 * 1) REQ_OTP:<UID_HEX>
 *    -> POST /generate_otp {"uid":"..."}
 *    <- ACK:OTP_SENT or NACK:OTP_SEND_FAIL
 *
 * 2) VERIFY:<IV_HEX>:<CIPHER_HEX>
 *    -> POST /verify {"iv":"...","data":"..."}
 *    <- ACK:ACCESS_GRANTED or NACK:ACCESS_DENIED/<reason>
 */

#include <WiFi.h>
#include <HTTPClient.h>

#if __has_include("arduino_secrets.h")
#include "arduino_secrets.h"
#else
#include "arduino_secrets.example.h"
#endif

/* ---------- USER CONFIG ---------- */
const char* WIFI_SSID = SECRET_WIFI_SSID;
const char* WIFI_PASS = SECRET_WIFI_PASS;

const char* SERVER_HOST_PRIMARY = SECRET_SERVER_HOST_PRIMARY;
const char* SERVER_HOST_FALLBACK1 = SECRET_SERVER_HOST_FALLBACK1;
const char* SERVER_HOST_FALLBACK2 = SECRET_SERVER_HOST_FALLBACK2;
const uint16_t SERVER_PORT = 5000;

const char* PATH_GENERATE_OTP = "/generate_otp";
const char* PATH_AUTH_UID_PIN = "/auth_uid_pin";
const char* PATH_VERIFY_OTP_SIMPLE = "/verify_otp_simple";
const char* PATH_VERIFY = "/verify";
const char* PATH_SCAN_UID = "/scan_uid";
const char* PATH_PIN_PROGRESS = "/pin_progress";
const char* PATH_OTP_PROGRESS = "/otp_progress";

static const int UART2_RX_PIN = 16;  // STM32 TX -> ESP32 RX2
static const int UART2_TX_PIN = 17;  // STM32 RX <- ESP32 TX2
static const uint32_t UART_BAUD = 38400;
/* ------------------------------- */

static String rxLine;
static String activeServerHost;
static unsigned long lastHostResolveMs = 0;

static const uint32_t WIFI_ATTEMPT_MS = 25000;
static const uint32_t HOST_RECHECK_MS = 10000;

const char* wifiStatusToString(wl_status_t s) {
  switch (s) {
    case WL_IDLE_STATUS: return "WL_IDLE_STATUS";
    case WL_NO_SSID_AVAIL: return "WL_NO_SSID_AVAIL";
    case WL_SCAN_COMPLETED: return "WL_SCAN_COMPLETED";
    case WL_CONNECTED: return "WL_CONNECTED";
    case WL_CONNECT_FAILED: return "WL_CONNECT_FAILED";
    case WL_CONNECTION_LOST: return "WL_CONNECTION_LOST";
    case WL_DISCONNECTED: return "WL_DISCONNECTED";
    default: return "WL_UNKNOWN";
  }
}

void sendAckReliable(const char* msg) {
  Serial.print("[ESP32] ACK sent to STM32: ");
  Serial.println(msg);
  for (int i = 0; i < 3; i++) {
    Serial2.print(msg);
    Serial2.print("\r\n");
    delay(8);
  }
}

bool isHexChar(char c) {
  return (c >= '0' && c <= '9') ||
         (c >= 'A' && c <= 'F') ||
         (c >= 'a' && c <= 'f');
}

String keepPrintable(const String& in) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); i++) {
    char c = in.charAt(i);
    if (c >= 32 && c <= 126) out += c;
  }
  return out;
}

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.printf("[ESP32] Connecting to WiFi '%s'\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < WIFI_ATTEMPT_MS) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  Serial.printf("[ESP32] WiFi status=%d (%s)\n", (int)WiFi.status(), wifiStatusToString(WiFi.status()));
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[ESP32] IP: ");
    Serial.println(WiFi.localIP());
    Serial.print("[ESP32] Gateway: ");
    Serial.println(WiFi.gatewayIP());
  }
}

bool tcpProbe(const String& host, uint16_t port, uint32_t timeoutMs) {
  WiFiClient c;
  bool ok = c.connect(host.c_str(), port, timeoutMs);
  if (ok) c.stop();
  return ok;
}

bool resolveServerHost(bool force = false) {
  if (WiFi.status() != WL_CONNECTED) return false;

  unsigned long now = millis();
  if (!force && activeServerHost.length() > 0 && (now - lastHostResolveMs) < HOST_RECHECK_MS) {
    return true;
  }
  lastHostResolveMs = now;

  String candidates[5];
  int count = 0;
  candidates[count++] = String(SERVER_HOST_PRIMARY);
  String gw = WiFi.gatewayIP().toString();
  if (gw.length() > 0) candidates[count++] = gw;
  candidates[count++] = String(SERVER_HOST_FALLBACK1);
  candidates[count++] = String(SERVER_HOST_FALLBACK2);

  Serial.println("[ESP32] Resolving Flask server host...");
  for (int i = 0; i < count; i++) {
    String h = candidates[i];
    if (h.length() == 0) continue;
    bool duplicate = false;
    for (int k = 0; k < i; k++) {
      if (candidates[k].equalsIgnoreCase(h)) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) continue;

    Serial.printf("  probe %s:%u ... ", h.c_str(), SERVER_PORT);
    if (tcpProbe(h, SERVER_PORT, 1200)) {
      Serial.println("OK");
      activeServerHost = h;
      Serial.print("[ESP32] Active server host: ");
      Serial.println(activeServerHost);
      return true;
    }
    Serial.println("FAIL");
  }

  activeServerHost = "";
  return false;
}

int httpPostJson(const char* path, const String& body, String& response) {
  if (WiFi.status() != WL_CONNECTED) return -100;
  if (!resolveServerHost(false)) return -101;

  String url = "http://" + activeServerHost + ":" + String(SERVER_PORT) + String(path);
  WiFiClient client;
  HTTPClient http;

  if (!http.begin(client, url)) return -102;
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(10000);

  Serial.print("[ESP32] Sending HTTP POST -> ");
  Serial.println(url);

  int code = http.POST((uint8_t*)body.c_str(), body.length());
  response = (code > 0) ? http.getString() : "";
  if (code <= 0) {
    Serial.print("[ESP32] HTTP error: ");
    Serial.println(http.errorToString(code));
  }
  http.end();
  return code;
}

bool parseReqOtp(const String& line, String& uid) {
  int p = line.lastIndexOf("REQ_OTP:");
  int off = 8;
  if (p < 0) return false;
  uid = line.substring(p + off);
  uid.trim();
  if (uid.length() < 8) return false;
  for (size_t i = 0; i < uid.length(); i++) {
    if (!isHexChar(uid.charAt(i))) return false;
  }
  uid.toUpperCase();
  return true;
}

bool parseUidScan(const String& line, String& uid) {
  int p = line.lastIndexOf("UID:");
  if (p < 0) return false;
  uid = line.substring(p + 4);
  uid.trim();
  if (uid.length() < 8) return false;
  for (size_t i = 0; i < uid.length(); i++) {
    if (!isHexChar(uid.charAt(i))) return false;
  }
  uid.toUpperCase();
  return true;
}

bool parseAuthUidPin(const String& line, String& uid, String& pin) {
  int p = line.lastIndexOf("AUTH_UID_PIN:");
  int off = 13;
  if (p < 0) {
    p = line.lastIndexOf("UIDPIN:");
    off = 7;
  }
  if (p < 0) return false;

  String tail = line.substring(p + off);
  tail.trim();
  int sep = tail.indexOf(':');
  if (sep < 0) return false;

  uid = tail.substring(0, sep);
  pin = tail.substring(sep + 1);
  uid.trim();
  pin.trim();
  uid.toUpperCase();

  if (uid.length() < 8) return false;
  for (size_t i = 0; i < uid.length(); i++) {
    if (!isHexChar(uid.charAt(i))) return false;
  }
  if (pin.length() < 2 || pin.length() > 6) return false;
  for (size_t i = 0; i < pin.length(); i++) {
    char c = pin.charAt(i);
    if (c < '0' || c > '9') return false;
  }

  return true;
}

bool parseOtpFrame(const String& line, String& uid, String& otp) {
  if (!line.startsWith("OTP:")) return false;
  String tail = line.substring(4);
  tail.trim();
  int sep = tail.indexOf(':');
  if (sep < 0) return false;

  uid = tail.substring(0, sep);
  otp = tail.substring(sep + 1);
  uid.trim();
  otp.trim();
  uid.toUpperCase();

  if (uid.length() < 8) return false;
  for (size_t i = 0; i < uid.length(); i++) {
    if (!isHexChar(uid.charAt(i))) return false;
  }
  if (otp.length() != 6) return false;
  for (size_t i = 0; i < otp.length(); i++) {
    char c = otp.charAt(i);
    if (c < '0' || c > '9') return false;
  }
  return true;
}

bool parseVerify(const String& line, String& ivHex, String& cipherHex) {
  int p = line.lastIndexOf("VERIFY:");
  if (p < 0) return false;

  String tail = line.substring(p + 7);
  tail.trim();
  int sep = tail.indexOf(':');
  if (sep < 0) return false;

  ivHex = tail.substring(0, sep);
  cipherHex = tail.substring(sep + 1);
  ivHex.trim();
  cipherHex.trim();
  ivHex.toUpperCase();
  cipherHex.toUpperCase();

  if (ivHex.length() != 32) return false;
  if (cipherHex.length() < 32 || (cipherHex.length() % 32) != 0) return false;
  for (size_t i = 0; i < ivHex.length(); i++) if (!isHexChar(ivHex.charAt(i))) return false;
  for (size_t i = 0; i < cipherHex.length(); i++) if (!isHexChar(cipherHex.charAt(i))) return false;
  return true;
}

bool parsePinProgress(const String& line, String& uid, int& count, int& total) {
  int p = line.lastIndexOf("PIN_PROGRESS:");
  if (p < 0) return false;

  String tail = line.substring(p + 13);
  tail.trim();
  int sep = tail.indexOf(':');
  if (sep < 0) return false;

  uid = tail.substring(0, sep);
  String countStr = tail.substring(sep + 1);
  uid.trim();
  countStr.trim();
  uid.toUpperCase();

  if (uid.length() < 4) return false;
  for (size_t i = 0; i < uid.length(); i++) {
    if (!isHexChar(uid.charAt(i))) return false;
  }

  for (size_t i = 0; i < countStr.length(); i++) {
    char c = countStr.charAt(i);
    if (c < '0' || c > '9') return false;
  }

  count = countStr.toInt();
  if (count < 0) count = 0;
  if (count > 12) count = 12;
  total = 4;  // UI default
  return true;
}

bool parseOtpProgress(const String& line, String& uid, int& count, int& total) {
  int p = line.lastIndexOf("OTP_PROGRESS:");
  if (p < 0) return false;

  String tail = line.substring(p + 13);
  tail.trim();
  int sep = tail.indexOf(':');
  if (sep < 0) return false;

  uid = tail.substring(0, sep);
  String countStr = tail.substring(sep + 1);
  uid.trim();
  countStr.trim();
  uid.toUpperCase();

  if (uid.length() < 4) return false;
  for (size_t i = 0; i < uid.length(); i++) {
    if (!isHexChar(uid.charAt(i))) return false;
  }

  for (size_t i = 0; i < countStr.length(); i++) {
    char c = countStr.charAt(i);
    if (c < '0' || c > '9') return false;
  }

  count = countStr.toInt();
  if (count < 0) count = 0;
  if (count > 12) count = 12;
  total = 6;  // OTP digits
  return true;
}

void handleFrame(const String& raw) {
  String line = keepPrintable(raw);
  line.trim();
  if (line.length() == 0) return;

  Serial.print("[ESP32] Data received from STM32: ");
  Serial.println(line);

  connectWiFi();
  if (WiFi.status() != WL_CONNECTED) {
    sendAckReliable("NACK:WIFI_DOWN");
    return;
  }

  String uid, pin, ivHex, cipherHex, resp;
  int code = -1;
  int pinCount = 0;
  int pinTotal = 4;

  if (parsePinProgress(line, uid, pinCount, pinTotal)) {
    String body = "{\"uid\":\"" + uid + "\",\"count\":" + String(pinCount) + ",\"total\":" + String(pinTotal) + "}";
    code = httpPostJson(PATH_PIN_PROGRESS, body, resp);
    Serial.printf("[ESP32] /pin_progress code=%d\n", code);
    return;
  }

  if (parseOtpProgress(line, uid, pinCount, pinTotal)) {
    String body = "{\"uid\":\"" + uid + "\",\"count\":" + String(pinCount) + ",\"total\":" + String(pinTotal) + "}";
    code = httpPostJson(PATH_OTP_PROGRESS, body, resp);
    Serial.printf("[ESP32] /otp_progress code=%d\n", code);
    return;
  }

  if (parseAuthUidPin(line, uid, pin)) {
    String body = "{\"uid\":\"" + uid + "\",\"pin\":\"" + pin + "\"}";
    code = httpPostJson(PATH_AUTH_UID_PIN, body, resp);
    String respLc = resp;
    respLc.toLowerCase();
    Serial.printf("[ESP32] /auth_uid_pin code=%d\n", code);
    Serial.print("[ESP32] Server response: ");
    Serial.println(resp);

    if (code >= 200 && code < 300 && respLc.indexOf("access_granted") >= 0) {
      sendAckReliable("ACK:ACCESS_GRANTED");
    } else if (respLc.indexOf("pin_locked") >= 0 || respLc.indexOf("too_many_pin_attempts") >= 0) {
      sendAckReliable("NACK:TOO_MANY_ATTEMPTS");
    } else if (respLc.indexOf("rate_limited") >= 0) {
      sendAckReliable("NACK:RATE_LIMITED");
    } else if (respLc.indexOf("bad_pin") >= 0) {
      sendAckReliable("NACK:BAD_PIN");
    } else if (respLc.indexOf("unknown_uid") >= 0) {
      sendAckReliable("NACK:UNKNOWN_UID");
    } else {
      sendAckReliable("NACK:ACCESS_DENIED");
    }
    return;
  }

  if (parseUidScan(line, uid)) {
    String body = "{\"uid\":\"" + uid + "\"}";
    code = httpPostJson(PATH_SCAN_UID, body, resp);
    Serial.printf("[ESP32] /scan_uid code=%d\n", code);
    Serial.print("[ESP32] Server response: ");
    Serial.println(resp);
    return;
  }

  if (parseReqOtp(line, uid)) {
    String body = "{\"uid\":\"" + uid + "\"}";
    code = httpPostJson(PATH_GENERATE_OTP, body, resp);
    String respLc = resp;
    respLc.toLowerCase();
    Serial.printf("[ESP32] /generate_otp code=%d\n", code);
    Serial.print("[ESP32] Server response: ");
    Serial.println(resp);

    if (code >= 200 && code < 300 &&
        (respLc.indexOf("otp_sent") >= 0 || respLc.indexOf("\"status\":\"ok\"") >= 0)) {
      sendAckReliable("ACK:OTP_SENT");
    } else {
      sendAckReliable("NACK:OTP_SEND_FAIL");
    }
    return;
  }

  String otp;
  if (parseOtpFrame(line, uid, otp)) {
    String body = "{\"uid\":\"" + uid + "\",\"otp\":\"" + otp + "\"}";
    code = httpPostJson(PATH_VERIFY_OTP_SIMPLE, body, resp);
    String respLc = resp;
    respLc.toLowerCase();
    Serial.printf("[ESP32] /verify_otp_simple code=%d\n", code);
    Serial.print("[ESP32] Server response: ");
    Serial.println(resp);

    if (code >= 200 && code < 300 && respLc.indexOf("access_granted") >= 0) {
      sendAckReliable("ACK:ACCESS_GRANTED");
    } else if (respLc.indexOf("wrong_otp") >= 0) {
      sendAckReliable("NACK:WRONG_OTP");
    } else if (respLc.indexOf("otp_expired") >= 0) {
      sendAckReliable("NACK:OTP_EXPIRED");
    } else if (respLc.indexOf("no_active_otp") >= 0) {
      sendAckReliable("NACK:NO_ACTIVE_OTP");
    } else if (respLc.indexOf("too_many_otp_attempts") >= 0) {
      sendAckReliable("NACK:TOO_MANY_ATTEMPTS");
    } else if (respLc.indexOf("rate_limited") >= 0) {
      sendAckReliable("NACK:RATE_LIMITED");
    } else if (respLc.indexOf("unknown_uid") >= 0) {
      sendAckReliable("NACK:UNKNOWN_UID");
    } else {
      sendAckReliable("NACK:ACCESS_DENIED");
    }
    return;
  }

  if (parseVerify(line, ivHex, cipherHex)) {
    String body = "{\"iv\":\"" + ivHex + "\",\"data\":\"" + cipherHex + "\"}";
    code = httpPostJson(PATH_VERIFY, body, resp);
    String respLc = resp;
    respLc.toLowerCase();
    Serial.printf("[ESP32] /verify code=%d\n", code);
    Serial.print("[ESP32] Server response: ");
    Serial.println(resp);

    if (code >= 200 && code < 300 && respLc.indexOf("access_granted") >= 0) {
      sendAckReliable("ACK:ACCESS_GRANTED");
    } else if (respLc.indexOf("wrong_otp") >= 0) {
      sendAckReliable("NACK:WRONG_OTP");
    } else if (respLc.indexOf("otp_expired") >= 0) {
      sendAckReliable("NACK:OTP_EXPIRED");
    } else if (respLc.indexOf("too_many_otp_attempts") >= 0 || respLc.indexOf("pin_locked") >= 0) {
      sendAckReliable("NACK:TOO_MANY_ATTEMPTS");
    } else if (respLc.indexOf("rate_limited") >= 0) {
      sendAckReliable("NACK:RATE_LIMITED");
    } else if (respLc.indexOf("replay") >= 0) {
      sendAckReliable("NACK:REPLAY");
    } else if (respLc.indexOf("bad_hash") >= 0) {
      sendAckReliable("NACK:BAD_HASH");
    } else if (respLc.indexOf("bad_pin") >= 0) {
      sendAckReliable("NACK:BAD_PIN");
    } else {
      sendAckReliable("NACK:ACCESS_DENIED");
    }
    return;
  }

  sendAckReliable("NACK:BAD_FRAME");
}

void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.println("Secure Medical Passport ESP32 bridge ready");

  pinMode(UART2_RX_PIN, INPUT_PULLUP);
  Serial2.begin(UART_BAUD, SERIAL_8N1, UART2_RX_PIN, UART2_TX_PIN);

  WiFi.setSleep(false);
  connectWiFi();
  resolveServerHost(true);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();

  while (Serial2.available() > 0) {
    char c = (char)Serial2.read();
    if (c == '\n' || c == '\r') {
      if (rxLine.length() > 0) {
        handleFrame(rxLine);
        rxLine = "";
      }
    } else {
      if (c >= 32 && c <= 126) {
        if (rxLine.length() < 512) rxLine += c;
        else rxLine = "";
      }
    }
  }
  delay(2);
}
