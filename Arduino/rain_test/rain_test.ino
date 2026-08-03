// ===== RAIN SENSOR - CALIBRATED TEST =====
// Uses YOUR measured values: DRY = 1023, WET = 257

const int RAIN_PIN = A1;

const int RAIN_DRY = 1023;   // dry plate  -> 0% intensity
const int RAIN_WET = 257;    // wet plate  -> 100% intensity

void setup() {
  Serial.begin(9600);
  Serial.println("Rain sensor - calibrated");
  Serial.println("------------------------");
}

void loop() {
  int raw = analogRead(RAIN_PIN);

  int rain = map(raw, RAIN_DRY, RAIN_WET, 0, 100);
  rain = constrain(rain, 0, 100);

  Serial.print("Raw: ");
  Serial.print(raw);
  Serial.print("   Rain intensity: ");
  Serial.print(rain);
  Serial.println("%");

  delay(500);
}
