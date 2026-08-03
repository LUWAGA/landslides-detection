#include <SoftwareSerial.h>
SoftwareSerial gsm(10, 11);

void sendCmd(String cmd) {
  while (gsm.available()) gsm.read();
  gsm.println(cmd);
  delay(2000);
  String reply = "";
  while (gsm.available()) reply += (char)gsm.read();
  reply.trim();
  Serial.print(cmd + " -> ");
  Serial.println(reply.length() ? reply : "(no reply)");
}

void setup() {
  Serial.begin(9600);
  gsm.begin(9600);
  Serial.println("Waiting for module to boot...");
  delay(8000);   // give extra time since it was overheating
  Serial.println("--- GSM Diagnostic ---");
  sendCmd("AT");
  sendCmd("AT+CPIN?");
  sendCmd("AT+CSQ");
  sendCmd("AT+CREG?");
  sendCmd("AT+COPS?");
  Serial.println("--- Done. Repeating in 15s ---");
}

void loop() {
  delay(15000);
  Serial.println("--- GSM Diagnostic ---");
  sendCmd("AT");
  sendCmd("AT+CPIN?");
  sendCmd("AT+CSQ");
  sendCmd("AT+CREG?");
  sendCmd("AT+COPS?");
  Serial.println("--- Done ---");
}
