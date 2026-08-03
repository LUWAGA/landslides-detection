// ===== VIBRATION SENSOR (SW-420) TEST =====
const int VIB_PIN = 2;

void setup() {
  Serial.begin(9600);
  pinMode(VIB_PIN, INPUT);
  Serial.println("Vibration test - tap or vibrate the sensor");
}

void loop() {
  int state = digitalRead(VIB_PIN);
  Serial.println(state);   // watch this: it flips when vibration is detected
  delay(100);
}
