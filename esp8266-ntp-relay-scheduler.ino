/*
 * ESP8266 NTP Relay Scheduler
 * ---------------------------
 * Switches a relay ON/OFF on a daily schedule using internet time (NTP) —
 * no RTC module needed. Supports several on/off windows per day, a manual
 * override over MQTT that expires the next time the schedule itself
 * switches, and a fail-safe OFF state when WiFi/NTP is unavailable at boot.
 *
 * Required libraries (install via Library Manager):
 *   - "PubSubClient" by Nick O'Leary
 *   (ESP8266WiFi and time.h ship with the ESP8266 core)
 *
 * Board: any ESP8266 board (NodeMCU 1.0 / Wemos D1 mini)
 *
 * Wiring:
 *   Relay VCC -> 5V (VIN when on USB)
 *   Relay GND -> GND
 *   Relay IN  -> GPIO5 / D1
 *
 * Setup:
 *   1. Copy config.h.example to config.h
 *   2. Edit config.h with your WiFi creds, MQTT broker and schedule
 *   3. Flash. Open Serial Monitor at 115200.
 *
 * MQTT:
 *   publish "ON" / "OFF" to MQTT_CMD_TOPIC  -> manual override
 *   publish "AUTO"                          -> cancel override now
 *   MQTT_STATE_TOPIC (retained):
 *     {"relay":"ON","mode":"auto","time":"06:00","time_valid":true}
 *
 * (c) 2026 Fluidwire. Released under the MIT License.
 * https://github.com/fluidwire
 */

#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include <time.h>
#include "config.h"

#define RELAY_PIN         5      // GPIO5 == D1 on NodeMCU / Wemos D1 mini
#define RELAY_ACTIVE_HIGH 0      // most blue relay modules are active-LOW

struct Window { uint8_t onH, onM, offH, offM; };
const Window WINDOWS[] = SCHEDULE_WINDOWS;
const size_t WINDOW_COUNT = sizeof(WINDOWS) / sizeof(WINDOWS[0]);

const uint32_t WIFI_RETRY_MS  = 10000;
const uint32_t MQTT_RETRY_MS  = 5000;
const uint32_t TICK_MS        = 1000;
const time_t   VALID_EPOCH    = 1700000000;   // anything before Nov 2023 = "not synced"

WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);

enum Override { OV_NONE, OV_ON, OV_OFF };
Override overrideMode   = OV_NONE;
bool     overrideBaseline = false;   // scheduled state when override was set
bool     relayOn        = false;
bool     timeValid      = false;
bool     stateDirty     = true;
int      lastMinute     = -1;

uint32_t lastWifiTry = 0, lastMqttTry = 0, lastTick = 0;

// ---------------------------------------------------------------------------
void setRelay(bool on) {
  if (on == relayOn) return;
  relayOn = on;
  digitalWrite(RELAY_PIN, (on == (bool)RELAY_ACTIVE_HIGH) ? HIGH : LOW);
  stateDirty = true;
}

bool inWindow(const Window &w, int minuteOfDay) {
  int on  = w.onH * 60 + w.onM;
  int off = w.offH * 60 + w.offM;
  if (on == off) return false;                         // empty window
  if (on < off)  return minuteOfDay >= on && minuteOfDay < off;
  return minuteOfDay >= on || minuteOfDay < off;       // wraps midnight
}

bool scheduledState(int minuteOfDay) {
  for (size_t i = 0; i < WINDOW_COUNT; i++) {
    if (inWindow(WINDOWS[i], minuteOfDay)) return true;
  }
  return false;
}

int currentMinuteOfDay(struct tm &t) {
  time_t now = time(nullptr);
  localtime_r(&now, &t);
  return t.tm_hour * 60 + t.tm_min;
}

const char *modeName() {
  switch (overrideMode) {
    case OV_ON:  return "override_on";
    case OV_OFF: return "override_off";
    default:     return "auto";
  }
}

void publishState() {
  if (!mqtt.connected()) return;
  char hhmm[6] = "--:--";
  if (timeValid) {
    struct tm t;
    currentMinuteOfDay(t);
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", t.tm_hour, t.tm_min);
  }
  char payload[128];
  snprintf(payload, sizeof(payload),
           "{\"relay\":\"%s\",\"mode\":\"%s\",\"time\":\"%s\",\"time_valid\":%s}",
           relayOn ? "ON" : "OFF", modeName(), hhmm, timeValid ? "true" : "false");
  if (mqtt.publish(MQTT_STATE_TOPIC, payload, true)) {
    Serial.printf("MQTT pub %s -> %s\n", MQTT_STATE_TOPIC, payload);
    stateDirty = false;
  }
}

// ---------------------------------------------------------------------------
void onMqttMessage(char *topic, byte *payload, unsigned int len) {
  char msg[16];
  unsigned int n = len < sizeof(msg) - 1 ? len : sizeof(msg) - 1;
  for (unsigned int i = 0; i < n; i++) msg[i] = toupper((char)payload[i]);
  msg[n] = '\0';
  Serial.printf("MQTT cmd %s <- %s\n", topic, msg);

  struct tm t;
  bool sched = timeValid ? scheduledState(currentMinuteOfDay(t)) : false;

  if (strcmp(msg, "ON") == 0) {
    overrideMode = OV_ON;  overrideBaseline = sched;
  } else if (strcmp(msg, "OFF") == 0) {
    overrideMode = OV_OFF; overrideBaseline = sched;
  } else if (strcmp(msg, "AUTO") == 0) {
    overrideMode = OV_NONE;
  } else {
    Serial.println("  unknown command (use ON / OFF / AUTO)");
    return;
  }
  Serial.printf("  mode -> %s\n", modeName());
  stateDirty = true;
  lastMinute = -1;            // force an immediate re-evaluation
}

// ---------------------------------------------------------------------------
void maintainWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  uint32_t now = millis();
  if (lastWifiTry != 0 && now - lastWifiTry < WIFI_RETRY_MS) return;
  lastWifiTry = now;
  Serial.printf("WiFi: connecting to %s ...\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

void maintainMQTT() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) { mqtt.loop(); return; }
  uint32_t now = millis();
  if (lastMqttTry != 0 && now - lastMqttTry < MQTT_RETRY_MS) return;
  lastMqttTry = now;
  Serial.printf("MQTT: connecting to %s:%u ... ", MQTT_HOST, MQTT_PORT);
  bool ok = strlen(MQTT_USER) > 0
    ? mqtt.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASSWORD)
    : mqtt.connect(MQTT_CLIENT_ID);
  if (ok) {
    Serial.println("OK");
    mqtt.subscribe(MQTT_CMD_TOPIC);
    stateDirty = true;
  } else {
    Serial.printf("FAIL rc=%d\n", mqtt.state());
  }
}

void evaluateSchedule() {
  if (!timeValid) {
    if (time(nullptr) > VALID_EPOCH) {
      timeValid = true;
      Serial.println("NTP: time synced");
      stateDirty = true;
    }
  }

  if (!timeValid) {
    // No clock yet: fail-safe OFF unless someone forced it ON over MQTT.
    setRelay(overrideMode == OV_ON);
    return;
  }

  struct tm t;
  int mod = currentMinuteOfDay(t);
  if (mod == lastMinute) return;
  lastMinute = mod;

  bool sched = scheduledState(mod);

  // An override lasts until the schedule itself flips state.
  if (overrideMode != OV_NONE && sched != overrideBaseline) {
    Serial.println("Schedule boundary reached -> override expired, back to auto");
    overrideMode = OV_NONE;
    stateDirty = true;
  }

  bool want = sched;
  if (overrideMode == OV_ON)  want = true;
  if (overrideMode == OV_OFF) want = false;

  if (want != relayOn) {
    Serial.printf("%02d:%02d relay -> %s (%s)\n",
                  t.tm_hour, t.tm_min, want ? "ON" : "OFF", modeName());
  }
  setRelay(want);

  static const char *DAYS[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
  Serial.printf("%s %04d-%02d-%02d %02d:%02d  relay=%s  mode=%s\n",
                DAYS[t.tm_wday], t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                t.tm_hour, t.tm_min, relayOn ? "ON" : "OFF", modeName());
  stateDirty = true;
}

// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("Fluidwire ESP8266 NTP relay scheduler");

  pinMode(RELAY_PIN, OUTPUT);
  relayOn = true;            // force setRelay() to drive the pin
  setRelay(false);           // fail-safe: start OFF

  for (size_t i = 0; i < WINDOW_COUNT; i++) {
    Serial.printf("Window %u: ON %02u:%02u  OFF %02u:%02u\n", (unsigned)i + 1,
                  WINDOWS[i].onH, WINDOWS[i].onM, WINDOWS[i].offH, WINDOWS[i].offM);
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  configTime(TZ_INFO, NTP_SERVER_1, NTP_SERVER_2);   // SNTP runs in background

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  maintainWiFi();
}

void loop() {
  maintainWiFi();
  maintainMQTT();

  uint32_t now = millis();
  if (now - lastTick >= TICK_MS) {
    lastTick = now;
    evaluateSchedule();
  }
  if (stateDirty) publishState();
}
