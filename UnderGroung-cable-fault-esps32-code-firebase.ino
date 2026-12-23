#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

// --- Wi-Fi Credentials ---
const char* WIFI_SSID     = "IOT";
const char* WIFI_PASSWORD = "12345678";

// --- Firebase Realtime Database Configuration ---
const char* FIREBASE_HOST = "https://undergroung-cable-fault-default-rtdb.asia-southeast1.firebasedatabase.app";

// --- UART2 Pins for Communication with Arduino Uno ---
#define RXD2 16  // Connect to Arduino TX (A0 via 1k/2k voltage divider)
#define TXD2 17  // Connect to Arduino RX (A1)

// NTP Time Configuration
const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 19800;    // +5:30 IST
const int   daylightOffset_sec = 0;

int historicalFaultCount = 0;
String lastLoggedFaultSignature = ""; // Tracks the specific combination of cuts

void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, RXD2, TXD2);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
    Serial.print(".");
  }
  Serial.println("\n[WIFI] Connected.");

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.reconnect();
    delay(500);
  }

  if (Serial2.available()) {
    String jsonString = Serial2.readStringUntil('\n');
    jsonString.trim();

    if (jsonString.startsWith("{") && jsonString.endsWith("}")) {
      StaticJsonDocument<512> doc;
      DeserializationError error = deserializeJson(doc, jsonString);

      if (!error) {
        processAndSyncTelemetry(doc);
      }
    }
  }
}

void processAndSyncTelemetry(StaticJsonDocument<512>& data) {
  float temp = data["T"] | 27.5;
  int ra = data["RA"] | 0, rb = data["RB"] | 0, rc = data["RC"] | 0;
  int ya = data["YA"] | 0, yb = data["YB"] | 0, yc = data["YC"] | 0;
  int ba = data["BA"] | 0, bb = data["BB"] | 0, bc = data["BC"] | 0;
  long respTime = data["RT"] | 12;

  // Enumerate all active cuts
  String activeCutsList = "";
  int totalCuts = 0;
  float nearestDist = 0.0;
  String primaryZone = "None";

  auto checkCut = [&](int state, const char* name, float dist, const char* zone) {
    if (state == 1) {
      if (activeCutsList.length() > 0) activeCutsList += ", ";
      activeCutsList += String(name) + " (" + String(dist, 1) + "km)";
      totalCuts++;
      if (nearestDist == 0.0 || dist < nearestDist) {
        nearestDist = dist;
        primaryZone = zone;
      }
    }
  };

  checkCut(ra, "Phase R-Zone A", 1.0, "Zone A");
  checkCut(rb, "Phase R-Zone B", 2.0, "Zone B");
  checkCut(rc, "Phase R-Zone C", 3.0, "Zone C");
  checkCut(ya, "Phase Y-Zone A", 1.0, "Zone A");
  checkCut(yb, "Phase Y-Zone B", 2.0, "Zone B");
  checkCut(yc, "Phase Y-Zone C", 3.0, "Zone C");
  checkCut(ba, "Phase B-Zone A", 1.0, "Zone A");
  checkCut(bb, "Phase B-Zone B", 2.0, "Zone B");
  checkCut(bc, "Phase B-Zone C", 3.0, "Zone C");

  // Determine Fault Classification
  String faultType = "Normal Balanced";
  if (totalCuts == 1)      faultType = "Single Phase Cut";
  else if (totalCuts == 2) faultType = "Multi-Core / Phase-to-Phase Cut";
  else if (totalCuts >= 3) faultType = "Severe Multi-Point / Tri-Phase Outage";

  // Thermal anomaly detection
  bool isOverheat = (temp >= 50.0);
  String tempAnomaly = isOverheat ? "Critical Overheat (>50°C)" : (temp >= 42.0 ? "Thermal Stress" : "Normal (<45°C)");

  // Strict 0-baseline Severity
  int severity = 0;
  if (totalCuts > 0 || isOverheat) {
    severity = 3;
    if (totalCuts >= 2) severity += 2;
    if (totalCuts >= 3) severity += 2;
    if (nearestDist == 1.0) severity += 1;
    if (isOverheat) severity += 2;
    if (severity > 10) severity = 10;
  }

  // Cable Health Index
  int chi = 100 - (totalCuts * 22) - (historicalFaultCount * 2);
  if (temp > 45.0) chi -= (int)((temp - 45.0) * 3);
  if (chi < 0) chi = 0;

  // Fault Probability
  int faultProb = (totalCuts > 0) ? 95 : (2 + (historicalFaultCount * 8));
  if (temp > 42.0) faultProb += 25;
  if (faultProb > 99) faultProb = 99;

  String predictedRisk = (severity >= 7) ? "CRITICAL" : ((severity >= 3) ? "ELEVATED" : "LOW");

  // Maintenance Actions
  String maintAction = "Routine Telemetry Monitoring. Feeder line nominal.";
  String recTool = "Continuous Optical Diagnostic";
  if (totalCuts > 0) {
    maintAction = "Isolate Feeder; Dispatch repair crew to: " + activeCutsList;
    recTool = "Time Domain Reflectometry (TDR Pulse)";
  } else if (isOverheat) {
    maintAction = "Ventilate trench duct; derate current transmission.";
    recTool = "Handheld Radiometric Infrared Camera";
  }

  bool isTripped = (totalCuts > 0 || isOverheat);

  // Time formatting
  struct tm timeinfo;
  char dateStr[20] = "2026-10-24";
  char timeStr[20] = "01:00:00";
  if (getLocalTime(&timeinfo)) {
    strftime(dateStr, sizeof(dateStr), "%Y-%m-%d", &timeinfo);
    strftime(timeStr, sizeof(timeStr), "%H:%M:%S", &timeinfo);
  }

  // --- Dynamic Multi-Cut Signature Change Trigger ---
  // Generates a unique signature representing the current state of cuts and thermal runaway
  String currentFaultSignature = activeCutsList;
  if (isOverheat) {
    currentFaultSignature += (currentFaultSignature.length() > 0 ? " + " : "") + String("OVERHEAT(") + String(temp, 1) + "C)";
  }

  // If a new cut happens (even while previous cuts remain active), signature changes and logs immediately
  if (isTripped && (currentFaultSignature != lastLoggedFaultSignature)) {
    historicalFaultCount++;
    lastLoggedFaultSignature = currentFaultSignature;
    logHistoricalEvent(dateStr, timeStr, primaryZone, nearestDist, faultType, currentFaultSignature, temp, severity, maintAction);
  } else if (!isTripped) {
    lastLoggedFaultSignature = ""; // Reset when line returns to healthy
  }

  // Sync to Firebase live node
  StaticJsonDocument<1024> fbDoc;
  fbDoc["temperature"]        = temp;
  fbDoc["temp_anomaly"]       = tempAnomaly;
  fbDoc["fault_distance"]     = nearestDist;
  fbDoc["fault_zone"]         = primaryZone;
  fbDoc["active_cuts_detail"] = activeCutsList.length() > 0 ? activeCutsList : "None (All Cores Intact)";
  fbDoc["total_cuts_count"]   = totalCuts;
  fbDoc["fault_type"]         = faultType;
  fbDoc["health_index"]       = chi;
  fbDoc["fault_prob"]         = faultProb;
  fbDoc["severity"]           = severity;
  fbDoc["response_time_ms"]   = respTime;
  fbDoc["relay_status"]       = isTripped ? "TRIPPED" : "ARMED_HEALTHY";
  fbDoc["maintenance_action"] = maintAction;
  fbDoc["predicted_risk"]     = predictedRisk;
  fbDoc["recommended_tool"]   = recTool;
  fbDoc["history_count"]      = historicalFaultCount;

  JsonObject grid = fbDoc.createNestedObject("grid");
  grid["RA"] = ra; grid["RB"] = rb; grid["RC"] = rc;
  grid["YA"] = ya; grid["YB"] = yb; grid["YC"] = yc;
  grid["BA"] = ba; grid["BB"] = bb; grid["BC"] = bc;

  String outputPayload;
  serializeJson(fbDoc, outputPayload);

  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(String(FIREBASE_HOST) + "/telemetry/live.json");
    http.addHeader("Content-Type", "application/json");
    http.PUT(outputPayload);
    http.end();
  }
}

void logHistoricalEvent(const char* d, const char* t, String zone, float dist, String type, String cuts, float temp, int sev, String act) {
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(String(FIREBASE_HOST) + "/telemetry/history.json");
    http.addHeader("Content-Type", "application/json");

    StaticJsonDocument<512> hist;
    hist["date"]        = d;
    hist["time"]        = t;
    hist["zone"]        = zone;
    hist["distance_km"] = dist;
    hist["type"]        = type;
    hist["cuts"]        = cuts;
    hist["temp"]        = temp;
    hist["severity"]    = sev;
    hist["action"]      = act;

    String payload;
    serializeJson(hist, payload);
    http.POST(payload);
    http.end();
  }
}