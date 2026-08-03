/**********************************************************************
 *  MULTI-PARAMETER LANDSLIDE EARLY WARNING SYSTEM
 *  Arduino Uno + Soil Moisture + Rain + Vibration + Tilt (MPU6050)
 *  Outputs: Buzzer + SIM800A GSM (SMS) + Serial CSV for dashboard
 *
 *  DETECTION PHILOSOPHY
 *  --------------------
 *  A landslide requires a CHAIN of conditions, and they are NOT equal:
 *
 *    PRECURSORS (necessary but NOT sufficient alone):
 *      Rainfall   - the trigger. Leads in time. Heavy rain ALONE does
 *                   not cause a slide; a healthy slope absorbs it.
 *      Soil moist - the priming condition. LAGS behind rain because
 *                   water needs time to infiltrate. Stays high after
 *                   rain stops, carrying risk forward on dry days
 *                   (delayed/lagged failure - this is why it matters).
 *
 *    EVIDENCE OF ACTUAL FAILURE (strong - the slope is moving):
 *      Tilt       - ground creep; the surface begins to rotate.
 *      Vibration  - gross ground movement; material sliding.
 *
 *  Conditions are WEIGHTED not merely counted:
 *      Heavy rain alone           -> low score  -> WATCH
 *      Rain + saturated soil      -> WARNING    (primed, holding)
 *      Wet slope + ANY movement   -> DANGER     (actually failing)
 *
 *  WIRING
 *  ------
 *    Soil moisture AO -> A0        Rain sensor AO -> A1
 *    Vibration DO     -> D2        Buzzer (+)     -> D8
 *    MPU6050  SDA->A4, SCL->A5    (VCC->5V, GND->GND)
 *    GSM SIM800A:
 *      TXD -> D10  (Arduino RX)
 *      RXD -> D11  (Arduino TX)
 *      GND -> Arduino GND         (REQUIRED - shared reference)
 *      Power -> its own 5V/2A+ adaptor via barrel jack
 *      NEVER power GSM from Arduino 5V pin
 *    Arduino D0/D1 stay EMPTY (used by USB upload + Serial Monitor)
 *
 *  SERIAL OUTPUT (read by dashboard.py)
 *  -------------------------------------
 *  Every 500ms: Risk=WATCH (score 2)  Moisture=76%  Rain=0%  Tilt=0.2deg  Vib=NO
 *  Every 60s:   DATA,76,0,0.2,NO,2,WATCH
 **********************************************************************/

#include <Wire.h>
#include <SoftwareSerial.h>

// =====================================================================
//  1. PINS
// =====================================================================
const int SOIL_PIN = A0;
const int RAIN_PIN = A1;
const int VIB_PIN  = 2;
const int BUZZER   = 8;

// GSM: Arduino RX=10 <- GSM TXD,  Arduino TX=11 -> GSM RXD
SoftwareSerial gsm(10, 11);
const int MPU = 0x68;   // MPU6050 I2C address (try 0x69 if not found)

// =====================================================================
//  2. CALIBRATION  (measured from YOUR sensors)
// =====================================================================
const int   SOIL_DRY = 1023;   // probe dry air  -> 0%
const int   SOIL_WET = 380;    // probe in water -> 100%
const int   RAIN_DRY = 1023;   // plate dry      -> 0%
const int   RAIN_WET = 257;    // plate wet      -> 100%
float baselineTilt   = 0;      // set at startup, keep sensor still

// =====================================================================
//  3. THRESHOLDS
// =====================================================================
// Soil: at saturation, pore-water pressure peaks and shear strength
// collapses. Literature: 70-80% VWC for tropical soils near failure.
const int   MOISTURE_THRESHOLD  = 70;   // %

// Rain: intensity-duration concept. Rain-drop board gives wetness proxy
// (tipping-bucket gauge gives true mm/hr in real deployment).
const int   RAIN_THRESHOLD      = 60;   // %

// Tilt: threshold CHANGE from resting baseline, not absolute angle.
// Tune after testing: tilt the board the way you will in the demo
// and note the change value, set threshold just below that.
const float TILT_THRESHOLD      = 10.0; // degrees change from baseline

// Vibration: sustained hits in a 2-second window filters out single
// knocks (footsteps, animals) which are not ground movement.
const int   VIB_COUNT_THRESHOLD = 3;    // hits per 2-second window

// =====================================================================
//  4. FUSION WEIGHTS
//     Precursors score low. Movement evidence scores high.
//     Justified by evidential strength: rain is common and harmless
//     alone; ground movement is a direct sign of failure.
// =====================================================================
const int W_RAIN      = 1;   // weak precursor
const int W_MOISTURE  = 2;   // stronger precursor (saturation state)
const int W_TILT      = 3;   // ground is moving
const int W_VIBRATION = 3;   // material is sliding

// Score -> risk level bands
const int WARN_SCORE   = 3;  // >= 3 -> WARNING
const int DANGER_SCORE = 5;  // >= 5 -> DANGER

// =====================================================================
//  5. GSM RECIPIENTS  <-- EDIT THESE
// =====================================================================
const int NUM_RECIPIENTS = 3;
const char* recipients[NUM_RECIPIENTS] = {
  "+256700813639",
  "+256703205861",
  "+256708570071"
};

// Set false to test sensors without burning airtime
const bool SMS_ENABLED = true;

// =====================================================================
//  6. STATE VARIABLES
// =====================================================================
String        lastRisk        = "";
int           vibCounter      = 0;
bool          vibrationLatched= false;
unsigned long lastVibWindow   = 0;
unsigned long lastLogTime     = 0;
bool          gsmReady        = false;

// Buzzer state
enum BuzzState { BUZZ_OFF, BUZZ_WARNING, BUZZ_DANGER };
BuzzState     buzzState       = BUZZ_OFF;
int           buzzBeepsLeft   = 0;
bool          buzzToneOn      = false;
unsigned long lastBuzzToggle  = 0;
const unsigned long BUZZ_ON_MS  = 120;   // tone ON duration
const unsigned long BUZZ_OFF_MS = 120;   // gap between beeps
const unsigned long BUZZ_PAUSE  = 2000;  // pause between burst repeats

// =====================================================================
//  MPU6050: read tilt angle in degrees (no library required)
// =====================================================================
float readTilt() {
  Wire.beginTransmission(MPU);
  Wire.write(0x3B);
  Wire.endTransmission(false);
  Wire.requestFrom(MPU, 6, true);
  if (Wire.available() < 6) return baselineTilt; // fail safe

  int16_t ax = Wire.read() << 8 | Wire.read();
  int16_t ay = Wire.read() << 8 | Wire.read();
  int16_t az = Wire.read() << 8 | Wire.read();

  float axg = ax / 16384.0;
  float ayg = ay / 16384.0;
  float azg = az / 16384.0;
  return atan2(sqrt(axg * axg + ayg * ayg), azg) * 180.0 / PI;
}

// =====================================================================
//  BUZZER: non-blocking burst pattern
//    DANGER  -> 3 short beeps, pause, repeat
//    WARNING -> 1 slow beep, long pause, repeat
//    SAFE/WATCH -> silent
// =====================================================================
void triggerBuzz(String risk) {
  if (risk == "DANGER") {
    buzzState    = BUZZ_DANGER;
    buzzBeepsLeft= 3;
    buzzToneOn   = false;
    lastBuzzToggle = millis();
  } else if (risk == "WARNING") {
    buzzState    = BUZZ_WARNING;
    buzzBeepsLeft= 1;
    buzzToneOn   = false;
    lastBuzzToggle = millis();
  } else {
    buzzState = BUZZ_OFF;
    digitalWrite(BUZZER, LOW);
  }
}

void updateBuzzer() {
  if (buzzState == BUZZ_OFF) {
    digitalWrite(BUZZER, LOW);
    return;
  }

  unsigned long now = millis();
  int beepsTotal = (buzzState == BUZZ_DANGER) ? 3 : 1;

  if (buzzBeepsLeft > 0) {
    // Currently in a burst
    if (!buzzToneOn && now - lastBuzzToggle >= BUZZ_OFF_MS) {
      // Start a beep
      digitalWrite(BUZZER, HIGH);
      buzzToneOn = true;
      lastBuzzToggle = now;
    } else if (buzzToneOn && now - lastBuzzToggle >= BUZZ_ON_MS) {
      // End this beep
      digitalWrite(BUZZER, LOW);
      buzzToneOn = false;
      buzzBeepsLeft--;
      lastBuzzToggle = now;
    }
  } else {
    // Burst done, wait then repeat
    if (now - lastBuzzToggle >= BUZZ_PAUSE) {
      buzzBeepsLeft  = beepsTotal;
      lastBuzzToggle = now;
    }
  }
}

// =====================================================================
//  GSM HELPERS
// =====================================================================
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
  Serial.print(F("AT        -> ")); Serial.println(r);
  if (r.indexOf("OK") == -1) {
    Serial.println(F("!! No reply. Check TXD->D10, RXD->D11, GND shared, module powered."));
    return false;
  }

  r = gsmCommand("AT+CPIN?", 1500);
  Serial.print(F("AT+CPIN?  -> ")); Serial.println(r);
  if (r.indexOf("READY") == -1) {
    Serial.println(F("!! SIM not ready. Reseat SIM or disable PIN lock."));
    return false;
  }

  r = gsmCommand("AT+CSQ", 1500);
  Serial.print(F("AT+CSQ    -> ")); Serial.println(r);
  if (r.indexOf("99,99") != -1) {
    Serial.println(F("!! No signal. Check antenna is screwed on firmly."));
    return false;
  }

  r = gsmCommand("AT+CREG?", 1500);
  Serial.print(F("AT+CREG?  -> ")); Serial.println(r);
  if (r.indexOf(",1") == -1 && r.indexOf(",5") == -1) {
    Serial.println(F("!! Not registered. Move to better signal, check SIM has airtime."));
    return false;
  }

  r = gsmCommand("AT+CMGF=1", 1000);
  Serial.print(F("AT+CMGF=1 -> ")); Serial.println(r);
  if (r.indexOf("OK") == -1) return false;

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
  if (!prompt) {
    Serial.print(F("    FAILED (no prompt) -> ")); Serial.println(number);
    return false;
  }

  gsm.print(message);
  gsm.write(26);  // CTRL+Z sends the message

  String reply = "";
  start = millis();
  while (millis() - start < 15000) {
    while (gsm.available()) reply += (char)gsm.read();
    if (reply.indexOf("+CMGS") != -1 || reply.indexOf("ERROR") != -1) break;
  }

  bool ok = reply.indexOf("+CMGS") != -1;
  Serial.print(ok ? F("    SMS OK -> ") : F("    SMS FAILED -> "));
  Serial.println(number);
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
  if (!SMS_ENABLED) { Serial.println(F(">>> SMS disabled.")); return; }
  if (!gsmReady)    { Serial.println(F(">>> GSM not ready.")); return; }
  Serial.println(F(">>> Sending SMS..."));
  for (int i = 0; i < NUM_RECIPIENTS; i++) {
    sendSMS(recipients[i], message);
    delay(2000);
  }
}

// =====================================================================
//  SETUP
// =====================================================================
void setup() {
  Serial.begin(9600);
  gsm.begin(9600);

  pinMode(VIB_PIN, INPUT);
  pinMode(BUZZER, OUTPUT);
  digitalWrite(BUZZER, LOW);

  Serial.println(F("=== Landslide Early Warning System ==="));

  // Wake MPU6050
  Wire.begin();
  Wire.beginTransmission(MPU);
  Wire.write(0x6B);
  Wire.write(0);
  if (Wire.endTransmission(true) != 0) {
    Serial.println(F("!! MPU6050 not found. Check SDA->A4, SCL->A5. Try address 0x69."));
  }
  delay(500);

  // Measure resting/baseline tilt angle (keep sensor STILL at power-on)
  Serial.println(F("Setting tilt baseline - keep sensor STILL..."));
  float sum = 0;
  for (int i = 0; i < 50; i++) { sum += readTilt(); delay(20); }
  baselineTilt = sum / 50.0;
  Serial.print(F("Tilt baseline = "));
  Serial.print(baselineTilt, 1);
  Serial.println(F(" deg"));

  gsmReady = initGSM();

  Serial.println(F("System ready."));
  Serial.println(F("--------------------------------------"));

  lastVibWindow = millis();
  lastLogTime   = millis();
}

// =====================================================================
//  MAIN LOOP
// =====================================================================
void loop() {

  // ---- 1. READ + CALIBRATE ----
  int moisture = constrain(
    map(analogRead(SOIL_PIN), SOIL_DRY, SOIL_WET, 0, 100), 0, 100);
  int rain = constrain(
    map(analogRead(RAIN_PIN), RAIN_DRY, RAIN_WET, 0, 100), 0, 100);
  float tiltChange = fabs(readTilt() - baselineTilt);

  // Vibration: count hits, evaluate once per 2-second window
  if (digitalRead(VIB_PIN) == HIGH) vibCounter++;
  if (millis() - lastVibWindow >= 2000) {
    vibrationLatched = (vibCounter >= VIB_COUNT_THRESHOLD);
    vibCounter = 0;
    lastVibWindow = millis();
  }
  bool vibration = vibrationLatched;

  // ---- 2. WEIGHTED FUSION ----
  bool heavyRain = (rain       >= RAIN_THRESHOLD);
  bool wetSoil   = (moisture   >= MOISTURE_THRESHOLD);
  bool grndTilt  = (tiltChange >= TILT_THRESHOLD);

  int score = 0;
  if (heavyRain) score += W_RAIN;
  if (wetSoil)   score += W_MOISTURE;
  if (grndTilt)  score += W_TILT;
  if (vibration) score += W_VIBRATION;

  // ---- 3. SCORE -> RISK LEVEL ----
  String risk;
  if      (score == 0)               risk = "SAFE";
  else if (score < WARN_SCORE)       risk = "WATCH";
  else if (score < DANGER_SCORE)     risk = "WARNING";
  else                               risk = "DANGER";

  // ---- 4. BUZZER (non-blocking burst pattern) ----
  updateBuzzer();

  // ---- 5. ON STAGE CHANGE: update buzzer pattern + send SMS ----
  if (risk != lastRisk) {
    Serial.print(F("*** Stage change: "));
    Serial.print(lastRisk.length() ? lastRisk : String("START"));
    Serial.print(F(" -> ")); Serial.println(risk);
    triggerBuzz(risk);
    sendAlertToAll(buildMessage(risk, moisture, rain, (int)tiltChange, vibration));
    lastRisk = risk;
  }

  // ---- 6. DATABASE LOG every 60 seconds (read by dashboard.py) ----
  // Format: DATA,moisture%,rain%,tilt_deg,vibration,score,risk
  if (millis() - lastLogTime >= 60000) {
    Serial.print(F("DATA,"));
    Serial.print(moisture);         Serial.print(F(","));
    Serial.print(rain);             Serial.print(F(","));
    Serial.print(tiltChange, 1);    Serial.print(F(","));
    Serial.print(vibration ? "YES" : "NO"); Serial.print(F(","));
    Serial.print(score);            Serial.print(F(","));
    Serial.println(risk);
    lastLogTime = millis();
  }

  // ---- 7. LIVE STATUS every 500ms (read by dashboard.py for live cards) ----
  // Format must match dashboard.py parser exactly
  Serial.print(F("Risk=")); Serial.print(risk);
  Serial.print(F(" (score ")); Serial.print(score); Serial.print(F(")"));
  Serial.print(F("  Moisture=")); Serial.print(moisture); Serial.print(F("%"));
  Serial.print(F("  Rain="));     Serial.print(rain);     Serial.print(F("%"));
  Serial.print(F("  Tilt="));     Serial.print(tiltChange, 1); Serial.print(F("deg"));
  Serial.print(F("  Vib="));      Serial.println(vibration ? "YES" : "NO");

  delay(500);
}
