/*
  ECU TEST - PS3 controller -> CAN -> Viewe dashboard.  NO MOTORS.

  Board : ESP32 Dev Module (original ESP32, Bluetooth Classic)
  CAN   : SN65HVD230, TX = GPIO21 (D), RX = GPIO22 (R), 500 kbit/s
  LEDs  : green GPIO32 (bus OK), red GPIO33 (frame received = other node / attacker)

  Controls:
    X (cross) held  -> accelerate (throttle ramps up, ~2 s to the cap)
    X released      -> coast down slowly to 0
    R2              -> brake (throttle 0, brake = ON on the bus)
    L2 / L1 / R1    -> cap top speed at 50 % / 70 % / 100 %

  Frames (same format the dashboard decodes):
    0x100 every 20 ms : d0 throttle %, d1..d2 rpm (big-endian), d3 speed km/h, d7 counter
    0x200 every 50 ms : d0 brake 0/1, d7 counter

  Serial Monitor: 115200 baud.
*/

#include <Ps3Controller.h>
#include <esp_mac.h>
#include "driver/twai.h"

// ESP32 core 3.x frees Bluetooth memory at boot unless told it's in use.
extern "C" bool btClassicInUse() { return true; }
extern "C" bool bleInUse()       { return true; }

// ---- Master MAC stored in the PS3 controller ----
const char *PS3_MAC = "d4:8a:fc:c6:b5:4a";

// ---- Pins ----
const gpio_num_t CAN_TX_GPIO = GPIO_NUM_21;
const gpio_num_t CAN_RX_GPIO = GPIO_NUM_22;
const uint8_t LED_GREEN = 32;
const uint8_t LED_RED   = 33;
const uint8_t LED_BUILTIN_PIN = 2;   // blue on-board LED of the ESP32 DevKit
bool prevTriangle = false;

// ---- Pedal feel (throttle in %, per 20 ms cycle) ----
const float ACCEL_STEP = 1.0f;    // +1 % per 20 ms  -> 0..100 % in ~2 s
const float COAST_STEP = 0.5f;    // -0.5 % per 20 ms when X is released (~4 s)
const float BRAKE_STEP = 4.0f;    // -4 % per 20 ms while R2 is pressed

float throttleCap = 100.0f;       // set by L2 / L1 / R1
float throttle    = 0.0f;         // 0..100 %
bool  brake       = false;
bool  prevL1 = false, prevL2 = false, prevR1 = false;

// ---- CAN state ----
bool canUp = false, canHealthy = false;
uint8_t cnt100 = 0, cnt200 = 0;
uint32_t txOk = 0, txFail = 0, rxCount = 0;
unsigned long lastLoop = 0, lastBrakeFrame = 0, lastBusChk = 0, lastPrint = 0;
unsigned long attackHoldUntil = 0, lastAck = 0, lastProbe = 0;
twai_status_info_t busSt = {};

void setupCan() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_GPIO, CAN_RX_GPIO, TWAI_MODE_NORMAL);
  g.rx_queue_len = 32;
  g.alerts_enabled = TWAI_ALERT_TX_SUCCESS;   // tells us when a frame was really ACKed
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) == ESP_OK && twai_start() == ESP_OK) {
    canUp = true;
    Serial.println("CAN up: 500 kbit/s, TX=GPIO21 RX=GPIO22");
  } else {
    Serial.println("CAN init FAILED (check the SN65HVD230 wiring)");
  }
}

// Software "power cycle" of the CAN controller: stop, uninstall, reinstall.
// Same effect as switching the board off and on, but only for CAN (PS3 stays connected).
unsigned long lastReinit = 0;
void resetCan() {
  twai_status_info_t st;
  if (twai_get_status_info(&st) == ESP_OK) {
    if (st.state == TWAI_STATE_RECOVERING) return;          // let the recovery finish first
    if (st.state == TWAI_STATE_RUNNING) twai_stop();
  }
  twai_driver_uninstall();
  canUp = false;
  setupCan();
  Serial.println("CAN controller reset (no ACK for 3 s)");
}

void canSend(uint32_t id, const uint8_t *d) {
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;
  memcpy(m.data, d, 8);
  if (twai_transmit(&m, 0) == ESP_OK) txOk++; else txFail++;
}

void sendThrottleFrame(uint8_t thr) {
  uint16_t rpm   = (uint16_t)thr * 60;          // 0..6000
  uint8_t  speed = (uint8_t)(thr * 12 / 10);    // 0..120 km/h
  uint8_t d[8] = {0};
  d[0] = thr;
  d[1] = rpm >> 8;
  d[2] = rpm & 0xFF;
  d[3] = speed;
  d[7] = cnt100++;
  canSend(0x100, d);
}

void sendBrakeFrame(bool b) {
  uint8_t d[8] = {0};
  d[0] = b ? 1 : 0;
  d[7] = cnt200++;
  canSend(0x200, d);
}

void onConnect()    { Serial.println(">>> PS3 CONNECTED <<<"); Ps3.setPlayer(1); }
void onDisconnect() { Serial.println(">>> PS3 disconnected <<<"); }

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== ECU TEST: PS3 -> CAN -> dashboard (no motors) ===");

  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_RED, OUTPUT);
  digitalWrite(LED_GREEN, LOW);
  digitalWrite(LED_RED, LOW);
  pinMode(LED_BUILTIN_PIN, OUTPUT);
  digitalWrite(LED_BUILTIN_PIN, LOW);

  setupCan();

  Ps3.attachOnConnect(onConnect);
  Ps3.attachOnDisconnect(onDisconnect);
  Ps3.begin(PS3_MAC);
  uint8_t bt[6];
  esp_read_mac(bt, ESP_MAC_BT);
  Serial.printf("ESP32 Bluetooth MAC: %02x:%02x:%02x:%02x:%02x:%02x\n",
                bt[0], bt[1], bt[2], bt[3], bt[4], bt[5]);
  Serial.println("Press the PS button on the controller (unplugged from USB).");
}

void loop() {
  unsigned long now = millis();
  if (now - lastLoop < 20) return;      // 50 Hz
  lastLoop = now;

  // ---- 1. Read the controller ----
  bool connected = Ps3.isConnected();
  bool x = false;
  if (connected) {
    bool l2 = Ps3.data.button.l2, l1 = Ps3.data.button.l1, r1 = Ps3.data.button.r1;
    if (l2 && !prevL2) { throttleCap = 50;  Serial.println("Cap: 50 %");  }
    if (l1 && !prevL1) { throttleCap = 70;  Serial.println("Cap: 70 %");  }
    if (r1 && !prevR1) { throttleCap = 100; Serial.println("Cap: 100 %"); }
    prevL2 = l2; prevL1 = l1; prevR1 = r1;

    x     = Ps3.data.button.cross;
    brake = Ps3.data.analog.button.r2 > 20;

    // Controller check: while TRIANGLE is held, the on-board LED blinks (5 Hz).
    bool tri = Ps3.data.button.triangle;
    if (tri && !prevTriangle) Serial.println("TRIANGLE pressed -> on-board LED blinking");
    prevTriangle = tri;
    digitalWrite(LED_BUILTIN_PIN, tri ? ((now / 100) % 2) : LOW);
  } else {
    brake = false;
    digitalWrite(LED_BUILTIN_PIN, LOW);
  }

  // ---- 2. Pedal logic ----
  if (!connected)      throttle = 0;                                        // safe state
  else if (brake)      throttle = max(0.0f, throttle - BRAKE_STEP);         // brake wins
  else if (x)          throttle = min(throttleCap, throttle + ACCEL_STEP);  // accelerate
  else                 throttle = max(0.0f, throttle - COAST_STEP);         // coast
  if (throttle > throttleCap) throttle = max(throttleCap, throttle - COAST_STEP);
  uint8_t thr = (uint8_t)(throttle + 0.5f);

  // ---- 3. Bus health ----
  // Healthy = a frame was ACKed by another node (the dashboard) in the last 500 ms.
  // If nobody ACKs, we only send one probe every 500 ms (no error storm, Bluetooth stays fine),
  // and as soon as the dashboard answers we go back to full rate automatically.
  if (canUp) {
    uint32_t alerts;
    if (twai_read_alerts(&alerts, 0) == ESP_OK && (alerts & TWAI_ALERT_TX_SUCCESS)) lastAck = now;
    canHealthy = (lastAck != 0) && (now - lastAck < 500);

    // Watchdog: no ACK for 3 s -> fully reset the CAN controller (every 3 s at most).
    // Harmless when the ECU is really alone; it unsticks it after pins were reconnected.
    if (!canHealthy && now - lastAck > 3000 && now - lastReinit > 3000) {
      lastReinit = now;
      resetCan();
      lastProbe = 0;
    }

    if (now - lastBusChk >= 200) {
      lastBusChk = now;
      if (twai_get_status_info(&busSt) == ESP_OK) {
        if (busSt.state == TWAI_STATE_BUS_OFF)      twai_initiate_recovery();
        else if (busSt.state == TWAI_STATE_STOPPED) twai_start();
      }
    }
  }

  // ---- 4. Send frames ----
  if (canUp && canHealthy) {
    sendThrottleFrame(thr);
    if (now - lastBrakeFrame >= 50) { lastBrakeFrame = now; sendBrakeFrame(brake); }
  } else if (canUp && busSt.state == TWAI_STATE_RUNNING && busSt.msgs_to_tx == 0 && now - lastProbe >= 500) {
    lastProbe = now;
    sendThrottleFrame(thr);                       // probe: is anyone listening?
  }

  // ---- 5. Listen: any received frame = another node (attacker) ----
  if (canUp) {
    twai_message_t m;
    bool got = false;
    while (twai_receive(&m, 0) == ESP_OK) { got = true; rxCount++; }
    if (got) attackHoldUntil = now + 1500;
  }
  bool attack = now < attackHoldUntil;
  digitalWrite(LED_RED,   attack ? HIGH : LOW);
  digitalWrite(LED_GREEN, (canHealthy && !attack) ? HIGH : LOW);

  // ---- 6. Status line (every 200 ms) ----
  if (now - lastPrint >= 200) {
    lastPrint = now;
    const char *sn[] = {"STOPPED", "RUNNING", "BUS_OFF", "RECOVERING"};
    Serial.printf("PS3=%s X=%d R2brake=%d throttle=%u%% rpm=%u speed=%u cap=%.0f | CAN=%s %s txOk=%lu txFail=%lu txErrCnt=%d rx=%lu%s\n",
                  connected ? "ON" : "--", x, brake, thr, thr * 60, thr * 12 / 10, throttleCap,
                  canUp ? sn[busSt.state] : "DOWN", canHealthy ? "OK" : "NO-ACK",
                  (unsigned long)txOk, (unsigned long)txFail, busSt.tx_error_counter,
                  (unsigned long)rxCount, attack ? "  <<< frames from another node" : "");
  }
}
