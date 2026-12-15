/*
  PS3 controller TEST sketch - nothing but the controller.
  No motors, no CAN. Use this to confirm the manette connects.

  Board: ESP32 Dev Module (original ESP32-WROOM, has Bluetooth Classic)
  Open the Serial Monitor at 115200 baud.

  IMPORTANT: the PS3 controller connects over BLUETOOTH, not USB.
  UNPLUG the controller from any USB cable, then press the PS button.
*/

#include <Ps3Controller.h>
#include <esp_mac.h>

// ESP32 core 3.x frees Bluetooth memory at boot unless told it's in use.
extern "C" bool btClassicInUse() { return true; }
extern "C" bool bleInUse()       { return true; }

void onConnect()    { Serial.println(">>> PS3 CONNECTED <<<"); }
void onDisconnect() { Serial.println(">>> PS3 disconnected <<<"); }

unsigned long lastPrint = 0;

void setup() {
  Serial.begin(115200);
  delay(400);

  Ps3.attachOnConnect(onConnect);
  Ps3.attachOnDisconnect(onDisconnect);
  Ps3.begin("24:6f:28:1a:2b:3d");     // master MAC stored in your controller

  uint8_t bt[6];
  esp_read_mac(bt, ESP_MAC_BT);
  Serial.printf("ESP32 Bluetooth MAC set to: %02x:%02x:%02x:%02x:%02x:%02x\n",
                bt[0], bt[1], bt[2], bt[3], bt[4], bt[5]);
  Serial.println("Ready.");
  Serial.println(">>> UNPLUG the controller from USB, then press the PS button <<<");
}

void loop() {
  unsigned long now = millis();

  if (!Ps3.isConnected()) {
    if (now - lastPrint >= 1000) {
      lastPrint = now;
      Serial.println("Waiting... (controller must be UNPLUGGED from USB, press PS)");
    }
    return;
  }

  // Connected: report battery once, then any buttons pressed
  if (now - lastPrint >= 250) {
    lastPrint = now;

    String pressed = "";
    if (Ps3.data.button.triangle) pressed += "Triangle ";
    if (Ps3.data.button.cross)    pressed += "Cross ";
    if (Ps3.data.button.square)   pressed += "Square ";
    if (Ps3.data.button.circle)   pressed += "Circle ";
    if (Ps3.data.button.up)       pressed += "Up ";
    if (Ps3.data.button.down)     pressed += "Down ";
    if (Ps3.data.button.left)     pressed += "Left ";
    if (Ps3.data.button.right)    pressed += "Right ";
    if (Ps3.data.button.l1)       pressed += "L1 ";
    if (Ps3.data.button.l2)       pressed += "L2 ";
    if (Ps3.data.button.r1)       pressed += "R1 ";
    if (Ps3.data.analog.button.r2 > 20) pressed += "R2(" + String(Ps3.data.analog.button.r2) + ") ";

    if (pressed.length() > 0) {
      Serial.print("Buttons: ");
      Serial.println(pressed);
    } else {
      Serial.printf("Connected, idle. Battery level: %d\n", Ps3.data.status.battery);
    }
  }
}
