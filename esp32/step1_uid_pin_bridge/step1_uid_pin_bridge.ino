#include <WiFi.h>
#include <HTTPClient.h>

#if __has_include("arduino_secrets.h")
#include "arduino_secrets.h"
#else
#include "arduino_secrets.example.h"
#endif

const char* WIFI_SSID = SECRET_WIFI_SSID;
const char* WIFI_PASS = SECRET_WIFI_PASS;

const char* SERVER_HOST = SECRET_SERVER_HOST;
const uint16_t SERVER_PORT = 5000;
const char* PATH_AUTH_UID_PIN = "/auth_uid_pin";

static const int UART2_RX_PIN = 16;  // STM32 TX -> ESP32 RX2
static const int UART2_TX_PIN = 17;  // STM32 RX <- ESP32 TX2
static const uint32_t UART_BAUD = 38400;

String rxLine;

void sendAck(const char* msg) {
  Serial.print("TX->STM32: ");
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

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.printf("Connecting to WiFi '%s'", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 40) {
    delay(500);
    Serial.print(".");
    tries++;
  }
  Serial.println();

  Serial.printf("WiFi status=%d\n", (int)WiFi.status());
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("ESP32 IP: ");
    Serial.println(WiFi.localIP());
  }
}

int postAuthUidPin(const String& uid, const String& pin, String& response) {
  if (WiFi.status() != WL_CONNECTED) return -100;

  String url = String("http://") + SERVER_HOST + ":" + String(SERVER_PORT) + PATH_AUTH_UID_PIN;
  WiFiClient client;
  HTTPClient http;
  if (!http.begin(client, url)) return -101;

  String body = String("{\"uid\":\"") + uid + "\",\"pin\":\"" + pin + "\"}";
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(8000);

  int code = http.POST((uint8_t*)body.c_str(), body.length());
  response = (code > 0) ? http.getString() : "";
  http.end();
  return code;
}

bool parseAuthLine(const String& line, String& uid, String& pin) {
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

void handleLine(const String& raw) {
  String line = raw;
  line.trim();
  if (line.length() == 0) return;

  Serial.print("UART line: ");
  Serial.println(line);

  String uid, pin;
  if (!parseAuthLine(line, uid, pin)) {
    sendAck("NACK:BAD_FRAME");
    return;
  }

  connectWiFi();
  if (WiFi.status() != WL_CONNECTED) {
    sendAck("NACK:WIFI_DOWN");
    return;
  }

  String resp;
  int code = postAuthUidPin(uid, pin, resp);
  String respLc = resp;
  respLc.toLowerCase();

  Serial.printf("/auth_uid_pin code=%d\n", code);
  Serial.print("HTTP body: ");
  Serial.println(resp);

  if (code >= 200 && code < 300 && respLc.indexOf("access_granted") >= 0) {
    sendAck("ACK:ACCESS_GRANTED");
  } else if (respLc.indexOf("bad_pin") >= 0) {
    sendAck("NACK:BAD_PIN");
  } else if (respLc.indexOf("unknown_uid") >= 0) {
    sendAck("NACK:UNKNOWN_UID");
  } else {
    sendAck("NACK:ACCESS_DENIED");
  }
}

void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.println("ESP32 Step1 UID+PIN bridge ready");

  Serial2.begin(UART_BAUD, SERIAL_8N1, UART2_RX_PIN, UART2_TX_PIN);
  WiFi.setSleep(false);
  connectWiFi();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();

  while (Serial2.available() > 0) {
    char c = (char)Serial2.read();
    if (c == '\n' || c == '\r') {
      if (rxLine.length() > 0) {
        handleLine(rxLine);
        rxLine = "";
      }
    } else if (c >= 32 && c <= 126) {
      if (rxLine.length() < 192) rxLine += c;
      else rxLine = "";
    }
  }

  delay(2);
}
