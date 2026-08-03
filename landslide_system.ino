/**********************************************************************
 *  LANDSLIDE EWS - with CSV output for dashboard/database logging
 *  Every 60 seconds, prints a CSV line to Serial:
 *  DATA,moisture%,rain%,tilt_deg,vibration,score,risk
 *  Example: DATA,45,72,2.3,NO,3,WARNING
 *  The Python script reads this and stores it in the database.
 **********************************************************************/

#include <Wire.h>
#include <SoftwareSerial.h>

const int SOIL_PIN = A0;
const int RAIN_PIN = A1;
const int VIB_PIN  = 2;
const int BUZZER   = 8;

SoftwareSerial gsm(10, 11);
const int MPU = 0x68;

// Calibration
const int   SOIL_DRY = 1023; const int SOIL_WET = 380;
const int   RAIN_DRY = 1023; const int RAIN_WET = 257;
float baselineTilt = 0;

// Thresholds
const int   MOISTURE_THRESHOLD  = 70;
const int   RAIN_THRESHOLD      = 60;
const float TILT_THRESHOLD      = 10.0;
const int   VIB_COUNT_THRESHOLD = 3;

// Weights
const int W_RAIN = 1, W_MOISTURE = 2, W_TILT = 3, W_VIBRATION = 3;
const int WARN_SCORE = 3, DANGER_SCORE = 5;

// Recipients
const int NUM_RECIPIENTS = 3;
const char* recipients[NUM_RECIPIENTS] = {
  "+256756275550", "+256703205861", "+256708570071"
};
const bool SMS_ENABLED = true;

// State
String lastRisk = "";
int  vibCounter = 0;
bool vibrationLatched = false;
unsigned long lastVibWindow = 0;
unsigned long lastBuzzToggle = 0;
unsigned long lastLogTime = 0;
bool buzzerOn = false;
bool gsmReady = false;

float readTilt() {
  Wire.beginTransmission(MPU);
  Wire.write(0x3B);
  Wire.endTransmission(false);
  Wire.requestFrom(MPU, 6, true);
  if (Wire.available() < 6) return baselineTilt;
  int16_t ax = Wire.read() << 8 | Wire.read();
  int16_t ay = Wire.read() << 8 | Wire.read();
  int16_t az = Wire.read() << 8 | Wire.read();
  float axg = ax/16384.0, ayg = ay/16384.0, azg = az/16384.0;
  return atan2(sqrt(axg*axg + ayg*ayg), azg) * 180.0 / PI;
}

String gsmCommand(const char* cmd, unsigned long waitMs) {
  while (gsm.available()) gsm.read();
  gsm.println(cmd);
  String reply = "";
  unsigned long start = millis();
  while (millis() - start < waitMs) {
    while (gsm.available()) reply += (char)gsm.read();
  }
  reply.trim();
  return reply;
}

bool initGSM() {
  Serial.println(F("--- GSM check ---"));
  delay(3000);
  String r = gsmCommand("AT", 1000);
  Serial.print(F("AT -> ")); Serial.println(r);
  if (r.indexOf("OK") == -1) return false;
  r = gsmCommand("AT+CPIN?", 1500);
  if (r.indexOf("READY") == -1) return false;
  r = gsmCommand("AT+CSQ", 1500);
  Serial.print(F("Signal -> ")); Serial.println(r);
  if (r.indexOf("99,99") != -1) return false;
  r = gsmCommand("AT+CREG?", 1500);
  Serial.print(F("Network -> ")); Serial.println(r);
  if (r.indexOf(",1") == -1 && r.indexOf(",5") == -1) return false;
  gsmCommand("AT+CMGF=1", 1000);
  Serial.println(F("GSM ready."));
  return true;
}

bool sendSMS(const char* number, String message) {
  while (gsm.available()) gsm.read();
  gsm.print(F("AT+CMGS=\"")); gsm.print(number); gsm.println(F("\""));
  unsigned long start = millis();
  bool prompt = false;
  while (millis() - start < 5000) {
    if (gsm.available() && gsm.read() == '>') { prompt = true; break; }
  }
  if (!prompt) return false;
  gsm.print(message);
  gsm.write(26);
  String reply = "";
  start = millis();
  while (millis() - start < 15000) {
    while (gsm.available()) reply += (char)gsm.read();
    if (reply.indexOf("+CMGS") != -1 || reply.indexOf("ERROR") != -1) break;
  }
  bool ok = reply.indexOf("+CMGS") != -1;
  Serial.println(ok ? F("    SMS OK") : F("    SMS FAILED"));
  return ok;
}

String buildMessage(String risk, int m, int r, int t, bool v) {
  String msg = "LANDSLIDE EWS - " + risk + "\n";
  msg += "Soil moisture: " + String(m) + "%\n";
  msg += "Rainfall: "      + String(r) + "%\n";
  msg += "Ground tilt: "   + String(t) + " deg\n";
  msg += "Vibration: "     + String(v ? "YES" : "NO") + "\n";
  if      (risk == "DANGER")  msg += "EVACUATE IMMEDIATELY.";
  else if (risk == "WARNING") msg += "Danger rising. Prepare to evacuate.";
  else if (risk == "WATCH")   msg += "Conditions developing. Stay alert.";
  else                        msg += "Conditions normal.";
  return msg;
}

void sendAlertToAll(String message) {
  if (!SMS_ENABLED || !gsmReady) return;
  for (int i = 0; i < NUM_RECIPIENTS; i++) {
    sendSMS(recipients[i], message);
    delay(2000);
  }
}

void setup() {
  Serial.begin(9600);
  gsm.begin(9600);
  pinMode(VIB_PIN, INPUT);
  pinMode(BUZZER, OUTPUT);
  digitalWrite(BUZZER, LOW);

  Serial.println(F("=== Landslide Early Warning System ==="));

  Wire.begin();
  Wire.beginTransmission(MPU);
  Wire.write(0x6B); Wire.write(0);
  Wire.endTransmission(true);
  delay(500);

  Serial.println(F("Setting tilt baseline - keep sensor STILL..."));
  float sum = 0;
  for (int i = 0; i < 50; i++) { sum += readTilt(); delay(20); }
  baselineTilt = sum / 50.0;
  Serial.print(F("Tilt baseline = ")); Serial.print(baselineTilt,1); Serial.println(F(" deg"));

  gsmReady = initGSM();
  Serial.println(F("System ready."));
  Serial.println(F("--------------------------------------"));

  lastVibWindow = millis();
  lastLogTime   = millis();
}

void loop() {
  int moisture = constrain(map(analogRead(SOIL_PIN), SOIL_DRY, SOIL_WET, 0, 100), 0, 100);
  int rain     = constrain(map(analogRead(RAIN_PIN), RAIN_DRY, RAIN_WET, 0, 100), 0, 100);
  float tiltChange = fabs(readTilt() - baselineTilt);

  if (digitalRead(VIB_PIN) == HIGH) vibCounter++;
  if (millis() - lastVibWindow >= 2000) {
    vibrationLatched = (vibCounter >= VIB_COUNT_THRESHOLD);
    vibCounter = 0;
    lastVibWindow = millis();
  }
  bool vibration = vibrationLatched;

  bool heavyRain = (rain       >= RAIN_THRESHOLD);
  bool wetSoil   = (moisture   >= MOISTURE_THRESHOLD);
  bool grndTilt  = (tiltChange >= TILT_THRESHOLD);

  int score = 0;
  if (heavyRain) score += W_RAIN;
  if (wetSoil)   score += W_MOISTURE;
  if (grndTilt)  score += W_TILT;
  if (vibration) score += W_VIBRATION;

  String risk;
  if      (score == 0)               risk = "SAFE";
  else if (score < WARN_SCORE)       risk = "WATCH";
  else if (score < DANGER_SCORE)     risk = "WARNING";
  else                               risk = "DANGER";

  // Buzzer
  unsigned long interval = 0;
  if      (risk == "DANGER")  interval = 150;
  else if (risk == "WARNING") interval = 600;
  if (interval > 0) {
    if (millis() - lastBuzzToggle >= interval) {
      buzzerOn = !buzzerOn;
      digitalWrite(BUZZER, buzzerOn ? HIGH : LOW);
      lastBuzzToggle = millis();
    }
  } else if (buzzerOn) {
    buzzerOn = false;
    digitalWrite(BUZZER, LOW);
  }

  // SMS on stage change
  if (risk != lastRisk) {
    Serial.print(F("*** Stage change -> ")); Serial.println(risk);
    sendAlertToAll(buildMessage(risk, moisture, rain, (int)tiltChange, vibration));
    lastRisk = risk;
  }

  // CSV log every 60 seconds for the dashboard/database
  // Format: DATA,moisture,rain,tilt,vibration,score,risk
  if (millis() - lastLogTime >= 60000) {
    Serial.print(F("DATA,"));
    Serial.print(moisture);    Serial.print(F(","));
    Serial.print(rain);        Serial.print(F(","));
    Serial.print(tiltChange,1);Serial.print(F(","));
    Serial.print(vibration ? "YES" : "NO"); Serial.print(F(","));
    Serial.print(score);       Serial.print(F(","));
    Serial.println(risk);
    lastLogTime = millis();
  }

  // Live status (every second)
  Serial.print(F("Risk=")); Serial.print(risk);
  Serial.print(F(" (score ")); Serial.print(score); Serial.print(F(")"));
  Serial.print(F("  M=")); Serial.print(moisture); Serial.print(F("%"));
  Serial.print(F("  R=")); Serial.print(rain);     Serial.print(F("%"));
  Serial.print(F("  T=")); Serial.print(tiltChange,1); Serial.print(F("deg"));
  Serial.print(F("  V=")); Serial.println(vibration ? "YES" : "NO");

  delay(500);
}
