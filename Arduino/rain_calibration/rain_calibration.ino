// ===== RAIN SENSOR CALIBRATION SKETCH =====
const int RAIN_PIN = A1;   // rain board AO connected to A1

void setup() {
  Serial.begin(9600);
  Serial.println("Rain sensor calibration");
  Serial.println("-----------------------");
}

void loop() {
  int raw = analogRead(RAIN_PIN);
  Serial.print("Rain raw value: ");
  Serial.println(raw);
  delay(500);
}
