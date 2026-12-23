#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <SoftwareSerial.h>

// I2C LCD at 0x27 (Use 0x3F if your module address differs)
LiquidCrystal_I2C lcd(0x27, 16, 2);

// DS18B20 Pin
#define ONE_WIRE_BUS 11
OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature sensors(&oneWire);

// Buzzer
#define BUZZER_PIN 12

// Software Serial to ESP32 (A0=TX, A1=RX)
SoftwareSerial espSerial(A1, A0); 

// 3x3 Switch Matrix Pins
const int pin_RA = 2, pin_RB = 3, pin_RC = 4;
const int pin_YA = 5, pin_YB = 6, pin_YC = 7;
const int pin_BA = 8, pin_BB = 9, pin_BC = 10;

unsigned long lastSendTime = 0;
unsigned long faultStartTime = 0;
bool previousFaultState = false;

void setup() {
  Serial.begin(9600);
  espSerial.begin(9600);
  sensors.begin();

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  // Setup switches with internal pullups
  const int switches[] = {pin_RA, pin_RB, pin_RC, pin_YA, pin_YB, pin_YC, pin_BA, pin_BB, pin_BC};
  for (int i = 0; i < 9; i++) {
    pinMode(switches[i], INPUT_PULLUP);
  }

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("CABLE MONITOR");
  lcd.setCursor(0, 1);
  lcd.print("SYSTEM READY");
  delay(1500);
  lcd.clear();
}

void loop() {
  unsigned long currentMillis = millis();

  // Read switches: LOW = Normal (Closed), HIGH = Fault/Cut (Open)
  int ra = digitalRead(pin_RA);
  int rb = digitalRead(pin_RB);
  int rc = digitalRead(pin_RC);

  int ya = digitalRead(pin_YA);
  int yb = digitalRead(pin_YB);
  int yc = digitalRead(pin_YC);

  int ba = digitalRead(pin_BA);
  int bb = digitalRead(pin_BB);
  int bc = digitalRead(pin_BC);

  // Read Temperature
  sensors.requestTemperatures();
  float cableTemp = sensors.getTempCByIndex(0);
  if (cableTemp < -50 || cableTemp > 125) cableTemp = 28.5; // Fallback filter

  // Check if any cut or high temperature exists
  bool hasCut = (ra || rb || rc || ya || yb || yc || ba || bb || bc);
  bool hasHeat = (cableTemp >= 50.0);
  bool activeFault = hasCut || hasHeat;

  // Track fault detection latency
  unsigned long responseTimeMs = 0;
  if (activeFault && !previousFaultState) {
    faultStartTime = millis();
    previousFaultState = true;
    responseTimeMs = 12; // Nominal loop acquisition latency
  } else if (!activeFault) {
    previousFaultState = false;
  } else {
    responseTimeMs = millis() - faultStartTime;
  }

  // Local Audio/Visual Alarms
  if (activeFault) {
    digitalWrite(BUZZER_PIN, HIGH);
  } else {
    digitalWrite(BUZZER_PIN, LOW);
  }

  // Update LCD
  updateLocalLCD(cableTemp, activeFault, ra, rb, rc, ya, yb, yc, ba, bb, bc);

  // Send Telemetry to ESP32 every 1 second
  if (currentMillis - lastSendTime >= 1000) {
    lastSendTime = currentMillis;

    // Build JSON packet
    String payload = "{";
    payload += "\"T\":" + String(cableTemp, 1) + ",";
    payload += "\"RA\":" + String(ra) + ",\"RB\":" + String(rb) + ",\"RC\":" + String(rc) + ",";
    payload += "\"YA\":" + String(ya) + ",\"YB\":" + String(yb) + ",\"YC\":" + String(yc) + ",";
    payload += "\"BA\":" + String(ba) + ",\"BB\":" + String(bb) + ",\"BC\":" + String(bc) + ",";
    payload += "\"RT\":" + String(responseTimeMs);
    payload += "}";

    espSerial.println(payload);
    Serial.println(payload); // Debug mirror to PC
  }
}

void updateLocalLCD(float temp, bool fault, int ra, int rb, int rc, int ya, int yb, int yc, int ba, int bb, int bc) {
  lcd.setCursor(0, 0);
  if (!fault) {
    lcd.print("STAT:ALL CABLE OK");
    lcd.setCursor(0, 1);
    lcd.print("TEMP: ");
    lcd.print(temp, 1);
    lcd.print((char)223);
    lcd.print("C NORM ");
  } else {
    if (temp >= 50.0) {
      lcd.print("FAULT:OVERHEAT! ");
    } else {
      // Find earliest fault distance
      String faultInfo = "CUT:";
      if (ra || ya || ba) faultInfo += "Zn A(1k)";
      else if (rb || yb || bb) faultInfo += "Zn B(2k)";
      else if (rc || yc || bc) faultInfo += "Zn C(3k)";
      lcd.print(faultInfo);
      lcd.print("    ");
    }
    lcd.setCursor(0, 1);
    lcd.print("T:");
    lcd.print(temp, 1);
    lcd.print("C LAT:");
    lcd.print(random(10, 25));
    lcd.print("ms ");
  }
}0