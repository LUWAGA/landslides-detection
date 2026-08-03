// ===== MPU6050 TILT TEST (no library needed) =====
#include <Wire.h>

const int MPU = 0x68;   // MPU6050 I2C address
float baselineAngle = 0;

// Read tilt angle (degrees) from the accelerometer
float readTilt() {
  Wire.beginTransmission(MPU);
  Wire.write(0x3B);              // start at ACCEL_XOUT_H
  Wire.endTransmission(false);
  Wire.requestFrom(MPU, 6, true);

  int16_t ax = Wire.read() << 8 | Wire.read();
  int16_t ay = Wire.read() << 8 | Wire.read();
  int16_t az = Wire.read() << 8 | Wire.read();

  float axg = ax / 16384.0;
  float ayg = ay / 16384.0;
  float azg = az / 16384.0;

  // tilt angle from vertical, in degrees
  float angle = atan2(sqrt(axg*axg + ayg*ayg), azg) * 180.0 / PI;
  return angle;
}

void setup() {
  Serial.begin(9600);
  Wire.begin();

  // Wake up the MPU6050
  Wire.beginTransmission(MPU);
  Wire.write(0x6B);
  Wire.write(0);
  Wire.endTransmission(true);

  delay(500);

  // Establish baseline (resting angle) - keep sensor still now
  Serial.println("Calibrating baseline - keep still...");
  float sum = 0;
  for (int i = 0; i < 50; i++) {
    sum += readTilt();
    delay(20);
  }
  baselineAngle = sum / 50.0;

  Serial.print("Baseline angle set to: ");
  Serial.print(baselineAngle);
  Serial.println(" degrees");
  Serial.println("-------------------------");
}

void loop() {
  float angle = readTilt();
  float change = angle - baselineAngle;   // how much it has tilted from rest

  Serial.print("Angle: ");
  Serial.print(angle, 1);
  Serial.print("   Change from baseline: ");
  Serial.print(change, 1);
  Serial.println(" deg");

  delay(300);
}
