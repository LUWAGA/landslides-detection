// ===== SOIL MOISTURE CALIBRATION SKETCH =====
// Reads the raw analog value so you can find your DRY and WET numbers.

const int SOIL_PIN = A0;   // soil sensor AO connected to A0

void setup() {
  Serial.begin(9600);
  Serial.println("Soil moisture calibration");
  Serial.println("Watch the values below.");
  Serial.println("-----------------------------");
}

void loop() {
  int raw = analogRead(SOIL_PIN);   // read the sensor (0 - 1023)

  Serial.print("Raw value: ");
  Serial.println(raw);

  delay(500);   // print twice per second
}
