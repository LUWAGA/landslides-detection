// ===== SOIL MOISTURE - CALIBRATED TEST =====
// Uses YOUR measured values: DRY = 1023, WET = 380
// Reads the sensor and converts to a sensible 0-100% moisture.

const int SOIL_PIN = A0;

// Your calibration points (from testing your own sensor):
const int SOIL_DRY = 1023;   // reading in dry air  -> 0%
const int SOIL_WET = 380;    // reading in water    -> 100%

void setup() {
  Serial.begin(9600);
  Serial.println("Soil moisture - calibrated");
  Serial.println("---------------------------");
}

void loop() {
  int raw = analogRead(SOIL_PIN);

  // Convert raw reading to 0-100%.
  // Note: DRY (1023) maps to 0, WET (380) maps to 100 - the sensor is inverted.
  int moisture = map(raw, SOIL_DRY, SOIL_WET, 0, 100);

  // Safety clamp: keep it within 0-100 even if a reading goes slightly
  // outside your calibration range.
  moisture = constrain(moisture, 0, 100);

  Serial.print("Raw: ");
  Serial.print(raw);
  Serial.print("   Moisture: ");
  Serial.print(moisture);
  Serial.println("%");

  delay(500);
}
