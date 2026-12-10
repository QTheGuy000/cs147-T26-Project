#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <Wire.h>
#include <time.h>
#include "iot_common.h"
#include "iot_display.h"
#include "iot_provision.h"
#include "iot_pins.h"
#include "iot_ca_certs.h"


// ---------------- Team settings (not secret) ----------------
#define TEAM_ID "T26"   // your team number from Canvas, e.g. "T07"
uint32_t STATION_ID = 1;

constexpr uint16_t MQTT_PORT        = 8883;    // MQTT over TLS
constexpr uint16_t MQTT_KEEPALIVE_S = 15;      // broker declares us dead after ~1.5 x this
constexpr uint32_t WIFI_RETRY_MS    = 20000;   // call WiFi.begin() again if still down
constexpr uint32_t BACKOFF_START_MS = 1000;    // first MQTT retry after 1 s ...
constexpr uint32_t BACKOFF_MAX_MS   = 30000;   // ... doubling up to 30 s
constexpr uint32_t TIMEOUT_MS = 15000;
constexpr uint32_t DEBOUNCE_MS = 50;
constexpr uint32_t SCREEN_TIMEOUT_MS = 30000;

// ---------------- Globals ----------------
struct Credentials {
  String wifiSsid, wifiPass;   // network
  String mqttHost;             // e.g. abc123.s1.eu.hivemq.cloud (no "mqtts://", no port)
  String mqttUser, mqttPass;   // HiveMQ Cloud credential (Access Management tab)
};
Credentials creds;

Preferences prefs;
constexpr const char* NVS_NAMESPACE = "iot-project";   // max 15 characters

WiFiClientSecure net;          // TLS socket
PubSubClient mqtt(net);        // MQTT client running on top of the TLS socket

const String TOPIC_RESPONSE = String("iot/") + TEAM_ID + "/response";
const String TOPIC_STATUS    = String("iot/") + TEAM_ID + "/status";
String clientId;               // "iot-T00-<chip id>", unique per board

uint32_t backoffMs   = BACKOFF_START_MS;
uint32_t lastMqttTry = 0;
uint32_t seqNo       = 0;      // message counter: gaps in seq = lost messages
uint32_t pubOk = 0, pubFail = 0, reconnects = 0;

constexpr uint32_t HEARTBEAT_INTERVAL_MS = 300000;
uint32_t lastHeartbeat = 0;

bool surveyUp = false;
uint32_t surveyStartTime = 0;
bool previousPir = LOW;
bool yesReadPrev = HIGH;
bool noReadPrev = HIGH;
bool yesState = HIGH;
bool noState = HIGH;
uint32_t yesChange = 0;
uint32_t noChange = 0;
uint32_t lastScreenActivity = 0;
bool screenOn = true;
String lastMessageTimestamp = "";
String lastMessageResponse = "";

// ============================================================================================
// Part B: credentials in NVS (Preferences)
// ============================================================================================

// Load credentials from NVS into `creds`. Returns true if the required ones are present.
bool loadCredentials() {
  prefs.begin(NVS_NAMESPACE, true);

  creds.wifiSsid = prefs.getString("wifi_ssid", "");
  creds.wifiPass = prefs.getString("wifi_pass", "");
  creds.mqttHost = prefs.getString("mqtt_host", "");
  creds.mqttUser = prefs.getString("mqtt_user", "");
  creds.mqttPass = prefs.getString("mqtt_pass", "");

  prefs.end();

  return creds.wifiSsid.length() > 0 &&
         creds.mqttHost.length() > 0 &&
         creds.mqttUser.length() > 0;
}

// Write `creds` to NVS.
void saveCredentials() {
   prefs.begin(NVS_NAMESPACE, false);

  prefs.putString("wifi_ssid", creds.wifiSsid);
  prefs.putString("wifi_pass", creds.wifiPass);
  prefs.putString("mqtt_host", creds.mqttHost);
  prefs.putString("mqtt_user", creds.mqttUser);
  prefs.putString("mqtt_pass", creds.mqttPass);

  prefs.end();
}

// Erase every key in our namespace (FORGET command). Given.
void forgetCredentials() {
  prefs.begin(NVS_NAMESPACE, false);
  prefs.clear();
  prefs.end();
  creds = Credentials();
  Serial.println("Credentials erased from NVS.");
}

void printCredentials() {
  Serial.print("  Wi-Fi SSID    : "); Serial.println(creds.wifiSsid);
  Serial.print("  Wi-Fi password: "); Serial.println(iotMasked(creds.wifiPass));
  Serial.print("  MQTT host     : "); Serial.println(creds.mqttHost);
  Serial.print("  MQTT username : "); Serial.println(creds.mqttUser);
  Serial.print("  MQTT password : "); Serial.println(iotMasked(creds.mqttPass));
}

// Ask for every value over Serial and save it. Blocking on purpose (setup / on request). Given.
void runProvisioning() {
  Serial.println();
  Serial.println("=== Provisioning ===");
  Serial.println("Values are stored in this board's NVS flash, never in your source code.");
  Serial.println("Type each value and press Enter.");
  do {
    creds.wifiSsid = iotAsk("Wi-Fi SSID:");
  } while (creds.wifiSsid.length() == 0);
  creds.wifiPass = iotAsk("Wi-Fi password (leave empty for an open network):");
  do {
    creds.mqttHost = iotCleanHost(iotAsk("MQTT host (HiveMQ Cluster URL, e.g. abc123.s1.eu.hivemq.cloud):"));
  } while (creds.mqttHost.length() == 0);
  do {
    creds.mqttUser = iotAsk("MQTT username:");
  } while (creds.mqttUser.length() == 0);
  creds.mqttPass = iotAsk("MQTT password:");

  saveCredentials();
  Serial.println("Saved to NVS:");
  printCredentials();
  Serial.println("Tip: type FORGET at startup to erase them (do this before you return the kit).");
}

// ============================================================================================
// Part C: MQTT over TLS
// ============================================================================================

void configureMqtt() {
  net.setCACert(EMQX_ROOT_CA_PEM);

  mqtt.setServer(creds.mqttHost.c_str(), MQTT_PORT);
  mqtt.setKeepAlive(MQTT_KEEPALIVE_S);
  mqtt.setSocketTimeout(5);
  mqtt.setBufferSize(512);

}

const char* mqttStateText(int s) {
  switch (s) {
    case MQTT_CONNECTION_TIMEOUT:      return "-4 CONNECTION_TIMEOUT (no answer: host/port/firewall?)";
    case MQTT_CONNECTION_LOST:         return "-3 CONNECTION_LOST (network dropped)";
    case MQTT_CONNECT_FAILED:          return "-2 CONNECT_FAILED (TCP/TLS failed: host name? Wi-Fi blocks 8883?)";
    case MQTT_DISCONNECTED:            return "-1 DISCONNECTED";
    case MQTT_CONNECTED:               return "0 CONNECTED";
    case MQTT_CONNECT_BAD_PROTOCOL:    return "1 BAD_PROTOCOL";
    case MQTT_CONNECT_BAD_CLIENT_ID:   return "2 BAD_CLIENT_ID";
    case MQTT_CONNECT_UNAVAILABLE:     return "3 UNAVAILABLE (broker busy)";
    case MQTT_CONNECT_BAD_CREDENTIALS: return "4 BAD_CREDENTIALS (username/password)";
    case MQTT_CONNECT_UNAUTHORIZED:    return "5 UNAUTHORIZED (credential lacks permission)";
    default:                           return "unknown";
  }
}

// One connection attempt. Returns true when connected and "online" was published.
bool mqttConnect() {
  Serial.print("MQTT: connecting to ");
  Serial.print(creds.mqttHost);
  Serial.print(":");
  Serial.print(MQTT_PORT);
  Serial.print(" as ");
  Serial.println(clientId);
  
  bool connected = mqtt.connect(
    clientId.c_str(),
    creds.mqttUser.c_str(),
    creds.mqttPass.c_str(),
    TOPIC_STATUS.c_str(),
    1,
    true,
    "offline"
  );

  if (!connected) {
    return false;
  }

  mqtt.publish(TOPIC_STATUS.c_str(), "online", true);

  Serial.println("MQTT: connected, published \"online\" (retained)");

  return true;
}

// Called every pass of loop(). Never blocks for long, except inside one connect attempt.
void maintainWiFi() {
  static uint32_t lastBegin = 0;
  static bool started = false, wasUp = false;
  const bool up = (WiFi.status() == WL_CONNECTED);
  if (up && !wasUp) { Serial.print("Wi-Fi: connected, IP "); Serial.println(WiFi.localIP()); }
  if (!up && wasUp) Serial.println("Wi-Fi: connection lost");
  wasUp = up;
  if (!up && (!started || millis() - lastBegin >= WIFI_RETRY_MS)) {
    started = true;
    lastBegin = millis();
    Serial.print("Wi-Fi: connecting to ");
    Serial.println(creds.wifiSsid);
    WiFi.begin(creds.wifiSsid.c_str(), creds.wifiPass.c_str());
  }
}

void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;

  // TODO 5: reconnect with exponential backoff.
  //   If less than backoffMs has passed since lastMqttTry, return (do NOT block).
  //   Otherwise remember the time, call mqttConnect().
  //     success -> print "MQTT: connected", reset backoffMs to BACKOFF_START_MS, reconnects++
  //     failure -> print mqttStateText(mqtt.state()), double backoffMs (max BACKOFF_MAX_MS)
  //                and add a little jitter, e.g. + (millis() % 500), so 40 teams do not all
  //                retry at the same instant after the router reboots.
    if (millis() - lastMqttTry < backoffMs) {
    return;
  }

  lastMqttTry = millis();

  if (mqttConnect()) {
    Serial.println("MQTT: connected");

    backoffMs = BACKOFF_START_MS;
    reconnects++;
  }
  else {
    Serial.print("MQTT connection failed: ");
    Serial.println(mqttStateText(mqtt.state()));

    backoffMs = min(backoffMs * 2, BACKOFF_MAX_MS);

    backoffMs += millis() % 500;
  }

}


bool publishResponse(const char* input) {
  if (!mqtt.connected()) {
    Serial.println("Publish fail");
    pubFail++;
    return false;
  }

  struct tm timeinfo;
  char timestamp[30] = "time_not_synced";

  if(getLocalTime(&timeinfo, 100))
  {
    strftime(
      timestamp,
      sizeof(timestamp),
      "%Y-%m-%dT%H:%M:%SZ",
      &timeinfo
    );
  }

  if(lastMessageTimestamp == timestamp && lastMessageResponse == input)
  {
    Serial.println("Duplicate message");
    return false;
  }

  char buf[192];

  snprintf(
    buf,
    sizeof(buf),
    "{\"seq\":%lu,\"station_id\":%lu,\"response\":\"%s\",\"uptime_s\":%lu,\"timestamp\":\"%s\"}",
    (unsigned long)++seqNo,
    (unsigned long)STATION_ID,
    input,
    (unsigned long)(millis() / 1000),
    timestamp
  );

  bool success = mqtt.publish(
    TOPIC_RESPONSE.c_str(),
    buf,
    false
  );

  if (success) {
    Serial.print("Published ");
    Serial.println(buf);
    pubOk++;
    lastMessageResponse = input;
    lastMessageTimestamp = timestamp;
  } else {
    Serial.println("Failed publish");
    pubFail++;
  }

  return success;
}

void publishHeartbeat() {
  if (!mqtt.connected()) {
    return;
  }

  struct tm timeinfo;
  char timestamp[30] = "time_not_synced";

  if (getLocalTime(&timeinfo, 100)) {
    strftime(
      timestamp,
      sizeof(timestamp),
      "%Y-%m-%dT%H:%M:%SZ",
      &timeinfo
    );
  }

  char buf[192];

  snprintf(
    buf,
    sizeof(buf),
    "{\"station_id\":\"%lu\",\"type\":\"heartbeat\","
    "\"uptime_s\":%lu,\"timestamp\":\"%s\","
    "\"rssi\":%d,\"reconnects\":%lu}",
    (unsigned long)STATION_ID,
    (unsigned long)(millis() / 1000),
    timestamp,
    (int)WiFi.RSSI(),
    (unsigned long)reconnects
  );

  if (mqtt.publish(TOPIC_STATUS.c_str(), buf, false)) {
    Serial.print("Heartbeat sent: ");
    Serial.println(buf);
  } else {
    Serial.println("Heartbeat publish failed");
  }
}


inline void iotDisplayOff() {
  iotDisplay().ssd1306_command(SSD1306_DISPLAYOFF);
}

inline void iotDisplayOn() {
  iotDisplay().ssd1306_command(SSD1306_DISPLAYON);
}

void beginSurvey() {
  if(surveyUp) return;

  iotDisplayOn();
  screenOn = true;
  lastScreenActivity = millis();

  surveyUp = true;
  surveyStartTime = millis();
  Serial.println("Survey has begun.");

  iotDisplayLines(
    "Did you enjoy the lecture?",
    "Yes          No"
  );
}

void handleButtons()
{
  if(!surveyUp) return;

  uint32_t now = millis();
  bool yesRead = digitalRead(IoTPins::BUTTON_1);
  bool noRead = digitalRead(IoTPins::BUTTON_2);

  if(yesRead != yesReadPrev)
  {
    yesReadPrev = yesRead;
    yesChange = now;
  }
  if(now - yesChange >= DEBOUNCE_MS && yesRead != yesState)
  {
    yesState = yesRead;
    if(yesRead == LOW)
    {
      bool sent = publishResponse("YES");
      surveyUp = false;
      if(sent)
      {
        iotDisplayLines("Answer selected: \"Yes\"", "Thank you");
      }
      else
      {
        iotDisplayLines("Answer selected: \"Yes\"", "Publish failed");
      }
        return;
    }
  }
  if(noRead != noReadPrev)
  {
    noReadPrev = noRead;
    noChange = now;
  }
  if(now - noChange >= DEBOUNCE_MS && noRead != noState)
  {
    noState = noRead;
    if(noRead == LOW)
    {
      bool sent = publishResponse("NO");
      surveyUp = false;

      if(sent)
      {
        iotDisplayLines("Answer selected: \"No\"", "Thank you");
      }
      else
      {
        iotDisplayLines("Answer selected: \"No\"", "Publish failed");
      }
      return;
    }
  }
}

// ============================================================================================
// Serial console (given)
// ============================================================================================

void printHelp() {
  Serial.println("Commands: HELP | STATUS | SENDYES | SENDNO | PROVISION | FORGET");
}

void printStatus() {
  Serial.print("Team "); Serial.print(TEAM_ID); Serial.print("  client id "); Serial.println(clientId); Serial.print("  station id "); Serial.println(STATION_ID);
  printCredentials();
  Serial.print("  Wi-Fi: "); Serial.println(WiFi.status() == WL_CONNECTED ? "connected" : "down");
  Serial.print("  MQTT : "); Serial.println(mqttStateText(mqtt.state()));
  Serial.print("  published ok/failed: "); Serial.print(pubOk); Serial.print("/"); Serial.print(pubFail);
  Serial.print("  reconnects: "); Serial.println(reconnects);
  Serial.println("Uptime: "); Serial.print(millis() / 1000); Serial.println(" seconds");
}

// A clean DISCONNECT tells the broker "I left on purpose", so it does NOT send the Last Will.
// That is why we publish "offline" ourselves before a planned disconnect.
void goOfflineCleanly() {
  if (mqtt.connected()) {
    mqtt.publish(TOPIC_STATUS.c_str(), "offline", true);
    mqtt.disconnect();
  }
}

void handleCommand(String line) {
  line.trim();
  line.toUpperCase();
  if (line.length() == 0) return;
  if (line == "HELP")   { printHelp(); return; }
  if (line == "STATUS") { printStatus(); return; }
  if(line == "SENDYES") { publishResponse("YES"); return; }
  if(line == "SENDNO") { publishResponse("NO"); return; }
  
  if (line == "FORGET") { goOfflineCleanly(); forgetCredentials(); Serial.println("Rebooting..."); ESP.restart(); return; }
  if (line == "PROVISION") { goOfflineCleanly(); runProvisioning(); Serial.println("Rebooting..."); ESP.restart(); return; }
  Serial.println("ERR unknown command. Type HELP");
}

void pollConsole() {
  static String buf;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { handleCommand(buf); buf = ""; continue; }
    if (buf.length() < 60) buf += c;
  }
}

// ============================================================================================

void setup() {
  iotStartSerial("Lab 5: Cloud Communication");
  iotInitI2C();
  iotInitSPI();
  iotInitDisplay();

  pinMode(IoTPins::PIR, INPUT);
  pinMode(IoTPins::BUTTON_1, INPUT_PULLUP);
  pinMode(IoTPins::BUTTON_2, INPUT_PULLUP);

  uint64_t chip = ESP.getEfuseMac();
  char idbuf[32];
  snprintf(idbuf, sizeof idbuf, "iot-%s-%08lX", TEAM_ID, (unsigned long)(chip & 0xFFFFFFFF));
  clientId = idbuf;

  // Startup window: 3 s to type PROVISION or FORGET.
  Serial.println("Type PROVISION (new credentials) or FORGET (erase) within 3 s...");
  iotDisplayLines("Lab 5 cloud", "PROVISION/FORGET?", "(3 s, Serial)");
  String cmd = iotReadLine(3000);
  cmd.toUpperCase();
  if (cmd == "FORGET") forgetCredentials();

  bool haveCreds = loadCredentials();
  if (cmd == "PROVISION" || !haveCreds) {
    if (!haveCreds) Serial.println("No credentials in NVS yet.");
    iotDisplayLines("Lab 5 cloud", "Provisioning:", "use Serial Monitor");
    runProvisioning();
  } else {
    Serial.println("Credentials loaded from NVS:");
    printCredentials();
  }

  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);
  configureMqtt();
  printHelp();
}

void handleScreenTimeout() {
  if (screenOn && millis() - lastScreenActivity >= SCREEN_TIMEOUT_MS) {
    iotDisplayOff();
    screenOn = false;
  }
}

void loop() {
  pollConsole();
  maintainWiFi();
  maintainMqtt();
  mqtt.loop();   // EVERY pass: sends keepalive pings, reads incoming packets

  if (millis() - lastHeartbeat >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeat = millis();
    publishHeartbeat();
  }

  bool currentPir = digitalRead(IoTPins::PIR);
  if(currentPir == HIGH && previousPir == LOW)
  {
    beginSurvey();
  }
  previousPir = currentPir;

  handleButtons();

  if(surveyUp && millis() - surveyStartTime >= TIMEOUT_MS)
  {
    Serial.println("Survey timeout");
    surveyUp = false;
    iotDisplayLines(
      "No response"
    );
  }

  static uint32_t lastDraw = 0;
  if (!surveyUp && iotEvery(1000, lastDraw)) {
    const bool w = (WiFi.status() == WL_CONNECTED);
  }

  handleScreenTimeout();
}