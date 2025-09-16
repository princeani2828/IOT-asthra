#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include "secret.h"           // WIFI_SSID, WIFI_PASSWORD, GITHUB_BIN_URL
#include <HTTPUpdate.h>
#include <esp_ota_ops.h>
#include <WiFiClientSecure.h>

// ===== Firmware Version & Boot Switch Pin =====
#define FIRMWARE_VERSION "1.0.1"
#define BOOT_SWITCH_PIN 0  // GPIO0

// ===== Relay Pins =====
#define RELAY1 5
#define RELAY2 2
#define RELAY3 4
#define RELAY4 13

WebServer server(80);

// ===== Current Relay Level =====
int currentLevel = 0;

// ===== OTA error tracking =====
int lastOTAErrorCode = 0;
String lastOTAErrorMsg = "";

// ===== Flag to detect reboot after OTA =====
RTC_DATA_ATTR bool rebootedAfterOTA = false;

// ===== Relay Control =====
void setRelays(int level) {
  digitalWrite(RELAY1, LOW);
  digitalWrite(RELAY2, LOW);
  digitalWrite(RELAY3, LOW);
  digitalWrite(RELAY4, LOW);
  currentLevel = 0;

  if (level >= 1 && level <= 4) {
    switch (level) {
      case 1: digitalWrite(RELAY1, HIGH); break;
      case 2: digitalWrite(RELAY2, HIGH); break;
      case 3: digitalWrite(RELAY3, HIGH); break;
      case 4: digitalWrite(RELAY4, HIGH); break;
    }
    currentLevel = level;
    Serial.println("Relay level set to: " + String(level));
    Serial.println("🔓 Level " + String(level) + " unlocked");
  } else {
    Serial.println("Relay level set to: 0 (all off)");
    Serial.println("🔒 All levels locked");
  }
}

// ===== Handle JSON POST =====
void handleSetJSON() {
  if (server.hasArg("plain")) {
    String body = server.arg("plain");
    Serial.println("📩 Received JSON: " + body);

    StaticJsonDocument<200> doc;
    DeserializationError error = deserializeJson(doc, body);
    if (error) {
      server.sendHeader("Access-Control-Allow-Origin", "*");
      server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
      return;
    }

    int level = doc["level"] | 0;
    setRelays(level);

    StaticJsonDocument<200> res;
    res["status"] = "ok";
    res["level"] = currentLevel;
    res["version"] = FIRMWARE_VERSION;

    String response;
    serializeJson(res, response);
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(200, "application/json", response);
  } else {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(400, "application/json", "{\"error\":\"No JSON received\"}");
  }
}

// ===== Status Endpoint =====
void handleStatus() {
  StaticJsonDocument<200> res;
  res["status"] = "ok";
  res["level"] = currentLevel;
  res["version"] = FIRMWARE_VERSION;
  res["ip"] = WiFi.localIP().toString();
  res["rebooted_after_OTA"] = rebootedAfterOTA;

  String response;
  serializeJson(res, response);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

// ===== OTA Update over HTTP/HTTPS =====
void performOTA() {
  Serial.println("🚀 Checking GitHub for OTA update...");

  // Reconnect WiFi if lost
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("⚠️ WiFi lost, reconnecting...");
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 60) {
      delay(500);
      Serial.print(".");
      attempts++;
    }
    Serial.println();
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("❌ WiFi reconnect failed. OTA canceled.");
      lastOTAErrorCode = -10;
      lastOTAErrorMsg = "WiFi reconnect failed";
      return;
    }
    Serial.println("✅ WiFi reconnected successfully!");
  }

  // Detect if URL is HTTPS
  bool isHTTPS = String(GITHUB_BIN_URL).startsWith("https://");

  // Retry OTA up to 3 times
  for (int attempt = 1; attempt <= 3; attempt++) {
    Serial.println("🔁 OTA attempt " + String(attempt));

    t_httpUpdate_return ret;

    if (isHTTPS) {
      WiFiClientSecure client;
      client.setInsecure(); // disable SSL cert check
      httpUpdate.rebootOnUpdate(false);
      ret = httpUpdate.update(client, GITHUB_BIN_URL);
    } else {
      WiFiClient client;
      httpUpdate.rebootOnUpdate(false);
      ret = httpUpdate.update(client, GITHUB_BIN_URL);
    }

    if (ret == HTTP_UPDATE_OK) {
      Serial.println("✅ OTA update written to inactive partition.");
      esp_ota_mark_app_valid_cancel_rollback();
      rebootedAfterOTA = true;
      Serial.println("🔄 Firmware update complete. Restarting...");
      delay(1000);
      ESP.restart();
      return;
    }
    else if (ret == HTTP_UPDATE_NO_UPDATES) {
      Serial.println("ℹ️ No updates found.");
      lastOTAErrorCode = 0;
      lastOTAErrorMsg = "No updates";
      return;
    }
    else if (ret == HTTP_UPDATE_FAILED) {
      lastOTAErrorCode = httpUpdate.getLastError();
      lastOTAErrorMsg  = httpUpdate.getLastErrorString();
      Serial.printf("❌ OTA Failed [%d]: %s\n", lastOTAErrorCode, lastOTAErrorMsg.c_str());
      if (attempt < 3) {
        Serial.println("🔁 Retrying OTA in 2 seconds...");
        delay(2000);
      }
    }
  }

  Serial.println("❌ All OTA attempts failed.");
}

// ===== OTA Status Endpoint =====
void handleOTAStatus() {
  StaticJsonDocument<200> res;
  res["last_ota_error_code"] = lastOTAErrorCode;
  res["last_ota_error_msg"]  = lastOTAErrorMsg;

  String response;
  serializeJson(res, response);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

// ===== Check Rollback Status =====
void checkRollback() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state;

  if (esp_ota_get_state_partition(running, &ota_state) == ESP_OK) {
    if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
      Serial.println("⚠️ Firmware pending verification... confirming OK.");
      esp_ota_mark_app_valid_cancel_rollback();
    }
  } else {
    Serial.println("❌ Failed to get OTA state!");
  }
}

void setup() {
  Serial.begin(115200);

  // Setup relays
  pinMode(RELAY1, OUTPUT);
  pinMode(RELAY2, OUTPUT);
  pinMode(RELAY3, OUTPUT);
  pinMode(RELAY4, OUTPUT);
  setRelays(0);

  // Boot switch pin
  pinMode(BOOT_SWITCH_PIN, INPUT_PULLUP);

  // Connect to WiFi
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  int wifi_attempt = 0;
  while (WiFi.status() != WL_CONNECTED && wifi_attempt < 60) {
    delay(500);
    Serial.print(".");
    wifi_attempt++;
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED)
    Serial.println("✅ WiFi Connected! IP: " + WiFi.localIP().toString());
  else
    Serial.println("❌ WiFi failed to connect");

  // Handle pending OTA verification
  checkRollback();

  // Check if rebooted after OTA
  if (rebootedAfterOTA) {
    Serial.println("🔄 Device rebooted after OTA successfully!");
    rebootedAfterOTA = false;
  }

  // OTA triggered by boot switch at startup
  if (digitalRead(BOOT_SWITCH_PIN) == LOW) {
    delay(50); // debounce
    if (digitalRead(BOOT_SWITCH_PIN) == LOW) {
      Serial.println("🔘 Boot switch pressed at startup! Performing OTA...");
      performOTA();
    }
  }

  // Web server routes
  server.on("/set", HTTP_POST, handleSetJSON);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/update", HTTP_GET, performOTA);
  server.on("/ota_status", HTTP_GET, handleOTAStatus);

  server.begin();
  Serial.println("🌐 Web server started...");
  Serial.println("🆕 Firmware version: " FIRMWARE_VERSION);
}

void loop() {
  server.handleClient();

  // ===== Runtime GPIO0 detection =====
  static bool lastState = HIGH;
  bool currState = digitalRead(BOOT_SWITCH_PIN);

  if (currState == LOW && lastState == HIGH) {
    Serial.println("🔘 GPIO0 pressed! Performing OTA update...");
    delay(50); // debounce
    performOTA();  // Trigger OTA at runtime
  }
  lastState = currState;
}
