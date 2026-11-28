#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <esp_system.h>
#include <time.h>
#include "mbedtls/md.h"

// ---------------------------------------------------------------- CAU HINH
#define USE_TLS 0
const char* WIFI_SSID     = "Wokwi-GUEST";
const char* WIFI_PASS     = "";
const char* MQTT_HOST     = "broker.hivemq.com"; 
const uint16_t MQTT_PORT  = USE_TLS ? 8883 : 1883;
const char* MQTT_USER     = "";
const char* MQTT_PASSWD   = "";

const char* HMAC_KEY      = "N22_IoT_Secure_Key_2026_ChangeMe!";

// Topic
const char* T_SENSOR_BASE = "home/security/secure/sensor/";
const char* T_COMMAND     = "home/security/secure/command";
const char* T_HEARTBEAT   = "home/security/heartbeat";
const char* T_STATUS      = "home/security/status";
const char* T_EVENT       = "home/security/event";

// Chan GPIO
const int PIN_PIR     = 13;
const int PIN_DOOR    = 14;
const int PIN_BTN_ARM = 32;
const int PIN_SIREN   = 25;
const int PIN_LED_ALM = 26;
const int PIN_LED_ARM = 27;
const int PIN_LED_NET = 33;

// Thong so
const uint32_t WDT_TIMEOUT_S       = 10;
const uint32_t HEARTBEAT_MS        = 30000;
const uint32_t DEBOUNCE_MS         = 80;
const uint32_t ZONE_COOLDOWN_MS    = 4000;
const uint32_t BACKOFF_MIN_MS      = 1000;
const uint32_t BACKOFF_MAX_MS      = 20000;
const int32_t  REPLAY_WINDOW_S     = 180;
const int32_t  FUTURE_SKEW_S       = 60;
const uint32_t ALARM_DEFAULT_S     = 5;
const uint32_t ALARM_MAX_S         = 10;
const uint32_t EXIT_DELAY_MS       = 10000;

Adafruit_SSD1306 display(128, 64, &Wire, -1);
#if USE_TLS
WiFiClientSecure net;
#else
WiFiClient net;
#endif
PubSubClient mqtt(net);
Preferences prefs;

enum SysState { DISARMED, EXIT_DELAY, ARMED, ALARM };
SysState state = DISARMED;
SysState stateBeforeAlarm = ARMED;

bool     oledOk = false;
bool     ntpLogged = false;
char     deviceId[24];
char     statusLine[24] = "Khoi dong...";
uint32_t txSeq = 0;
uint32_t lastRxSeq = 0;
uint32_t lastRxTs = 0;
uint32_t lastSirenTone = 0;
uint32_t reconnectCount = 0;
uint32_t rejectedCount = 0;
uint32_t alarmUntil = 0;
uint32_t exitDelayUntil = 0;
uint32_t lastHeartbeat = 0;
uint32_t lastOnline = 0;
uint32_t wifiNextTry = 0, wifiBackoff = BACKOFF_MIN_MS;
uint32_t mqttNextTry = 0, mqttBackoff = BACKOFF_MIN_MS;
bool     oledDirty = true;
uint32_t lastOledDraw = 0;

struct Input { int pin; bool activeHigh; int stable; int lastRaw; uint32_t changedAt; };
Input inPir  = {PIN_PIR,     true,  LOW,  LOW,  0};
Input inDoor = {PIN_DOOR,    true,  LOW,  LOW,  0};
Input inBtn  = {PIN_BTN_ARM, false, HIGH, HIGH, 0};
uint32_t zoneLastSent[3] = {0, 0, 0};

const char* stateName(SysState s) {
  switch (s) {
    case DISARMED:   return "DISARMED";
    case EXIT_DELAY: return "EXIT DELAY";
    case ARMED:      return "ARMED";
    case ALARM:      return "ALARM!";
  }
  return "?";
}

bool timeValid() { return time(nullptr) > 1700000000; }
uint32_t nowEpoch() { return (uint32_t)time(nullptr); }

void hmacHex(const String& msg, char out[65]) {
  uint8_t mac[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, (const uint8_t*)HMAC_KEY, strlen(HMAC_KEY));
  mbedtls_md_hmac_update(&ctx, (const uint8_t*)msg.c_str(), msg.length());
  mbedtls_md_hmac_finish(&ctx, mac);
  mbedtls_md_free(&ctx);
  for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", mac[i]);
  out[64] = 0;
}

bool safeEquals(const char* a, const char* b) {
  size_t la = strlen(a), lb = strlen(b);
  uint8_t diff = (la != lb);
  for (size_t i = 0; i < la && i < lb; i++) diff |= a[i] ^ b[i];
  return diff == 0;
}

void saveState() {
  prefs.putUChar("armed", (state == ARMED || state == ALARM) ? 1 : 0);
}

void setStatus(const char* s) {
  strncpy(statusLine, s, sizeof(statusLine) - 1);
  statusLine[sizeof(statusLine) - 1] = 0;
  oledDirty = true;
  Serial.printf("[%s] %s\n", stateName(state), s);
}

void drawOled() {
  if (!oledOk) return;
  if (!oledDirty && millis() - lastOledDraw < 3000) return;
  oledDirty = false; lastOledDraw = millis();
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);  display.print("AN NINH DA VUNG  N22");
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(0, 13); display.print(stateName(state));
  display.setTextSize(1);
  display.setCursor(0, 33); display.print(statusLine);
  display.setCursor(0, 45);
  display.printf("WiFi:%s MQTT:%s", WiFi.status() == WL_CONNECTED ? "OK" : "--", mqtt.connected() ? "OK" : "--");
  display.setCursor(0, 56);
  display.printf("Up:%lus Rej:%lu", millis() / 1000, rejectedCount);
  display.display();
}

void outputsSafe() {
  noTone(PIN_SIREN);
  pinMode(PIN_SIREN, OUTPUT);
  digitalWrite(PIN_SIREN, LOW);
  digitalWrite(PIN_LED_ALM, LOW);
  lastSirenTone = 0;
}

void startAlarm(uint32_t seconds, const char* why) {
  if (state == ALARM) return; // Đang hú thì không cộng dồn thêm thời gian
  if (seconds < 1) seconds = 1;
  if (seconds > ALARM_MAX_S) seconds = ALARM_MAX_S;
  stateBeforeAlarm = (state == DISARMED) ? DISARMED : ARMED;
  state = ALARM;
  alarmUntil = millis() + seconds * 1000UL;
  lastSirenTone = 1400;
  tone(PIN_SIREN, lastSirenTone, 220); // Mỗi nhịp chỉ kêu 220ms rồi tự ngắt
  setStatus(why);
}

void stopAlarm() {
  outputsSafe();
  state = stateBeforeAlarm;
  setStatus("Het bao dong");
  publishEvent("alarm_stopped", "timeout");
}

void updateOutputs() {
  uint32_t now = millis();
  if (state == ALARM) {
    digitalWrite(PIN_LED_ALM, (now / 150) % 2);
    uint32_t slot = now / 250;
    if (slot != lastSirenTone) {
      lastSirenTone = slot;
      tone(PIN_SIREN, (slot % 2) ? 1400 : 950, 200);
    }
    if ((int32_t)(now - alarmUntil) >= 0) stopAlarm();
  }
  if (state == EXIT_DELAY) {
    digitalWrite(PIN_LED_ARM, (now / 250) % 2);
    if ((int32_t)(now - exitDelayUntil) >= 0) {
      state = ARMED; saveState(); setStatus("Da bat bao ve");
    }
  } else {
    digitalWrite(PIN_LED_ARM, (state == ARMED || state == ALARM) ? HIGH : LOW);
  }
  if (mqtt.connected()) digitalWrite(PIN_LED_NET, HIGH);
  else if (WiFi.status() == WL_CONNECTED) digitalWrite(PIN_LED_NET, (now / 1000) % 2);
  else digitalWrite(PIN_LED_NET, LOW);
}

bool publishSigned(const char* topic, JsonDocument& doc, const String& canonical, bool retained = false) {
  if (!mqtt.connected()) return false;
  char sig[65];
  hmacHex(canonical, sig);
  doc["sig"] = sig;
  char buf[512];
  size_t n = serializeJson(doc, buf, sizeof(buf));
  bool ok = mqtt.publish(topic, (const uint8_t*)buf, n, retained);
  Serial.printf("[MQTT TX %s] %s -> %s\n", ok ? "OK" : "FAIL", topic, buf);
  return ok;
}

bool publishSensor(int zone, const char* type) {
  uint32_t ts = nowEpoch();
  txSeq++;
  JsonDocument doc;
  doc["device"] = deviceId; doc["zone"] = zone; doc["type"] = type;
  doc["status"] = "triggered"; doc["seq"] = txSeq; doc["ts"] = ts;
  String canon = String(deviceId) + "|" + zone + "|" + type + "|triggered|" + txSeq + "|" + ts;
  String topic = String(T_SENSOR_BASE) + "zone" + zone;
  return publishSigned(topic.c_str(), doc, canon);
}

void publishEvent(const char* evt, const char* detail) {
  JsonDocument doc;
  uint32_t ts = nowEpoch();
  txSeq++;
  doc["device"] = deviceId; doc["event"] = evt; doc["detail"] = detail;
  doc["state"] = stateName(state); doc["seq"] = txSeq; doc["ts"] = ts;
  String canon = String(deviceId) + "|" + evt + "|" + txSeq + "|" + ts;
  publishSigned(T_EVENT, doc, canon);
}

void publishHeartbeat() {
  JsonDocument doc;
  uint32_t ts = nowEpoch();
  txSeq++;
  doc["device"] = deviceId; doc["status"] = "alive"; doc["state"] = stateName(state);
  doc["uptime_s"] = millis() / 1000; doc["rssi"] = WiFi.RSSI(); doc["heap"] = ESP.getFreeHeap();
  doc["reconnects"] = reconnectCount; doc["rejected"] = rejectedCount;
  doc["seq"] = txSeq; doc["ts"] = ts;
  String canon = String(deviceId) + "|alive|" + txSeq + "|" + ts;
  publishSigned(T_HEARTBEAT, doc, canon);
}

void reject(const char* why) {
  rejectedCount++;
  setStatus(why);
  publishEvent("command_rejected", why);
}

void onMessage(char* topic, byte* payload, unsigned int len) {
  Serial.printf("[MQTT RX] topic=%s len=%u\n", topic, len);
  if (strcmp(topic, T_COMMAND) != 0) return;
  if (len == 0 || len > 512) { reject("Goi sai kich thuoc"); return; }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload, len);
  if (err) { reject("JSON loi"); return; }

  const char* cmd = doc["command"] | "";
  const char* sig = doc["sig"] | "";
  uint32_t ts  = doc["ts"]  | 0;
  uint32_t seq = doc["seq"] | 0;
  int zone     = doc["zone"] | 0;
  uint32_t dur = doc["duration"] | ALARM_DEFAULT_S;

  if (!cmd[0] || !sig[0] || ts == 0 || seq == 0) { reject("Thieu truong"); return; }

  String canon = String(cmd) + "|" + zone + "|" + dur + "|" + seq + "|" + ts;
  char expect[65];
  hmacHex(canon, expect);
  if (!safeEquals(expect, sig)) { reject("Sai chu ky HMAC"); return; }

  if (!timeValid()) { reject("Chua dong bo NTP"); return; }
  int32_t delta = (int32_t)(nowEpoch() - ts);
  if (delta > REPLAY_WINDOW_S || delta < -FUTURE_SKEW_S) {
    Serial.printf("[REPLAY] now=%lu ts=%lu delta=%ld\n", (unsigned long)nowEpoch(), (unsigned long)ts, (long)delta);
    reject("Replay/het han");
    return;
  }

  // Cho phep reset seq neu goi tin moi hon > 5 giay (tranh khoa khi restart Node-RED)
  if (ts > lastRxTs + 5) {
    lastRxTs = ts;
    lastRxSeq = seq;
  } else {
    if (seq <= lastRxSeq) { reject("Seq cu - replay"); return; }
    if (ts > lastRxTs) lastRxTs = ts;
    lastRxSeq = seq;
  }

  if (!strcmp(cmd, "arm")) {
    if (state == ALARM) stateBeforeAlarm = ARMED; else state = ARMED;
    saveState(); setStatus("ARM tu xa");
    publishEvent("armed", "remote");
  } else if (!strcmp(cmd, "disarm")) {
    stateBeforeAlarm = DISARMED;
    if (state == ALARM) stopAlarm();
    state = DISARMED; saveState(); setStatus("DISARM tu xa");
    publishEvent("disarmed", "remote");
  } else if (!strcmp(cmd, "trigger_alarm_with_snapshot") || !strcmp(cmd, "trigger_siren")) {
    if (state == DISARMED) { reject("Bo qua: dang DISARMED"); return; }
    char why[24]; snprintf(why, sizeof(why), "BAO DONG Zone %d", zone);
    startAlarm(dur, why);
    publishEvent("alarm_started", why);
  } else if (!strcmp(cmd, "silence")) {
    if (state == ALARM) stopAlarm();
  } else {
    reject("Lenh khong hop le");
  }
}

void handleWifi() {
  if (WiFi.status() == WL_CONNECTED) { wifiBackoff = BACKOFF_MIN_MS; return; }
  if ((int32_t)(millis() - wifiNextTry) < 0) return;
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  wifiNextTry = millis() + wifiBackoff;
  wifiBackoff = min(wifiBackoff * 2, BACKOFF_MAX_MS);
}

void handleMqtt() {
  if (mqtt.connected()) { mqttBackoff = BACKOFF_MIN_MS; lastOnline = millis(); return; }
  if (WiFi.status() != WL_CONNECTED) return;
  if ((int32_t)(millis() - mqttNextTry) < 0) return;

  char clientId[40];
  snprintf(clientId, sizeof(clientId), "%s-%04X", deviceId, (unsigned)(esp_random() & 0xFFFF));
  Serial.printf("[MQTT] ket noi %s:%u (%s)...\n", MQTT_HOST, MQTT_PORT, clientId);

  char will[96];
  snprintf(will, sizeof(will), "{\"device\":\"%s\",\"online\":false}", deviceId);
  bool ok = (MQTT_USER[0])
    ? mqtt.connect(clientId, MQTT_USER, MQTT_PASSWD, T_STATUS, 1, true, will)
    : mqtt.connect(clientId, nullptr, nullptr, T_STATUS, 1, true, will);

  if (ok) {
    reconnectCount++;
    mqtt.subscribe(T_COMMAND, 1);
    char online[96];
    snprintf(online, sizeof(online), "{\"device\":\"%s\",\"online\":true}", deviceId);
    mqtt.publish(T_STATUS, online, true);
    setStatus("MQTT da ket noi");
    publishEvent("online", "boot");
  } else {
    Serial.printf("[MQTT] loi rc=%d, thu lai sau %lums\n", mqtt.state(), mqttBackoff);
    mqttNextTry = millis() + mqttBackoff;
    mqttBackoff = min(mqttBackoff * 2, BACKOFF_MAX_MS);
  }
}

bool readEdge(Input& in) {
  int raw = digitalRead(in.pin);
  uint32_t now = millis();
  if (raw != in.lastRaw) { in.lastRaw = raw; in.changedAt = now; }
  if (now - in.changedAt >= DEBOUNCE_MS && raw != in.stable) {
    in.stable = raw;
    return in.activeHigh ? (raw == HIGH) : (raw == LOW);
  }
  return false;
}

void onZoneTriggered(int zone, const char* type) {
  uint32_t now = millis();
  if (now - zoneLastSent[zone] < ZONE_COOLDOWN_MS) return;
  zoneLastSent[zone] = now;

  char msg[24]; snprintf(msg, sizeof(msg), "Phat hien Zone %d", zone);
  setStatus(msg);
  if (state == DISARMED || state == EXIT_DELAY) return;

  publishSensor(zone, type);
  char why[24]; snprintf(why, sizeof(why), "BAO DONG Zone %d", zone);
  startAlarm(ALARM_DEFAULT_S, why);
}

void handleInputs() {
  if (readEdge(inPir))  onZoneTriggered(1, "PIR");
  if (readEdge(inDoor)) onZoneTriggered(2, "ReedSwitch");

  if (readEdge(inBtn)) {
    if (state == DISARMED) {
      state = EXIT_DELAY; exitDelayUntil = millis() + EXIT_DELAY_MS;
      setStatus("Ra khoi nha 10s...");
      publishEvent("arming", "local");
    } else {
      if (state == ALARM) { stateBeforeAlarm = DISARMED; stopAlarm(); }
      state = DISARMED; saveState(); setStatus("DISARM tai cho");
      publishEvent("disarmed", "local");
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_SIREN, OUTPUT);   pinMode(PIN_LED_ALM, OUTPUT);
  pinMode(PIN_LED_ARM, OUTPUT); pinMode(PIN_LED_NET, OUTPUT);
  outputsSafe();
  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_DOOR, INPUT_PULLUP);
  pinMode(PIN_BTN_ARM, INPUT_PULLUP);
  inPir.stable = inPir.lastRaw = digitalRead(PIN_PIR);
  inDoor.stable = inDoor.lastRaw = digitalRead(PIN_DOOR);

#if ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t wdtCfg = { .timeout_ms = WDT_TIMEOUT_S * 1000, .idle_core_mask = 0, .trigger_panic = true };
  esp_task_wdt_reconfigure(&wdtCfg);
#else
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif
  esp_task_wdt_add(NULL);

  uint8_t mac[6]; WiFi.macAddress(mac);
  snprintf(deviceId, sizeof(deviceId), "esp32-%02X%02X%02X", mac[3], mac[4], mac[5]);

  oledOk = display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  prefs.begin("security", false);
  txSeq = prefs.getUInt("txseq", 0) + 100;
  state = prefs.getUChar("armed", 0) ? ARMED : DISARMED;
  setStatus(state == ARMED ? "Khoi phuc: ARMED" : "San sang");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  wifiNextTry = millis() + 10000;
  configTime(0, 0, "pool.ntp.org", "time.google.com");

#if USE_TLS
  net.setInsecure();
#endif
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(120);
  mqtt.setSocketTimeout(5);
  lastOnline = millis();
}

void loop() {
  esp_task_wdt_reset();
  if (!ntpLogged && timeValid()) {
    ntpLogged = true;
    Serial.printf("[NTP] Dong bo OK epoch=%lu\n", (unsigned long)nowEpoch());
  }
  handleWifi();
  handleMqtt();
  mqtt.loop();
  handleInputs();
  updateOutputs();

  if (millis() - lastHeartbeat >= HEARTBEAT_MS) {
    lastHeartbeat = millis();
    publishHeartbeat();
  }
  drawOled();
}