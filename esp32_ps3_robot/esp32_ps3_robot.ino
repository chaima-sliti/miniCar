#include <Ps3Controller.h>
#include <esp_mac.h>
#include "driver/twai.h"   // ESP32 built-in CAN controller (needs SN65HVD230 transceiver)

// ESP32 core 3.x frees Bluetooth memory at boot unless told it's in use.
// Without these, the PS3 controller can never connect.
extern "C" bool btClassicInUse() { return true; }
extern "C" bool bleInUse()       { return true; }

// ─── CAN on/off ───────────────────────────────────────────────────────
// 1 = full demo (broadcasts on the CAN bus; wire the bus with 120 ohm ends).
// 0 = driving-only test: NO CAN, so transmitting on a half-wired bus can't
//     disturb the PS3 Bluetooth. Use 0 to test the manette + motors alone.
#define USE_CAN 1

// ─── Built-in BTS7960 driver (no external library needed) ───────────
class MotorBTS {
  uint8_t _en, _lpwm, _rpwm;
public:
  MotorBTS(uint8_t en, uint8_t lpwm, uint8_t rpwm) : _en(en), _lpwm(lpwm), _rpwm(rpwm) {}
  void begin() {
    pinMode(_en, OUTPUT);
    pinMode(_lpwm, OUTPUT);
    pinMode(_rpwm, OUTPUT);
    analogWrite(_lpwm, 0);
    analogWrite(_rpwm, 0);
    digitalWrite(_en, HIGH);          // enable the driver
  }
  void TurnLeft(uint8_t pwm)  { analogWrite(_lpwm, 0); delayMicroseconds(100); analogWrite(_rpwm, pwm); }
  void TurnRight(uint8_t pwm) { analogWrite(_rpwm, 0); delayMicroseconds(100); analogWrite(_lpwm, pwm); }
  void Stop() { analogWrite(_lpwm, 0); analogWrite(_rpwm, 0); }
  // Active brake: both half-bridges driven together shorts the motor so it
  // resists turning and stops fast, instead of coasting like Stop(). force 0..255.
  void Brake(uint8_t force) { analogWrite(_lpwm, force); analogWrite(_rpwm, force); }
};

// ─── Pins (change EN1 to 25 if you moved the wire off GPIO 12) ──────
const uint8_t EN1 = 12, L_PWM1 = 27, R_PWM1 = 26;
const uint8_t EN2 = 14, L_PWM2 = 16, R_PWM2 = 17;

MotorBTS motor1(EN1, L_PWM1, R_PWM1);
MotorBTS motor2(EN2, L_PWM2, R_PWM2);

// ─── Speeds (real-car feel: lower top speed + gradual accel/decel) ────
const float MAX_DUTY   = 255.0f;   // full PWM range of the BTS7960
float TOP_SPEED  = 150.0f;         // <-- max PWM actually used. Lower = slower car (255 = full power).
float ACCEL_STEP = 6.0f;           // <-- PWM added per 20 ms when speeding up. Lower = softer launch.
float DECEL_STEP = 10.0f;          // <-- PWM removed per 20 ms when slowing. Lower = more coasting (inertia).

float currentSpeed = TOP_SPEED;    // target magnitude, set by L2/L1/R1
float appliedSpeed = 0.0f;         // ramped magnitude actually sent to the motors
bool prevL1 = false, prevL2 = false, prevR1 = false;
bool speedChanged = false;
String lastCommand = "";

unsigned long lastLoopTime = 0;
const unsigned long LOOP_INTERVAL_MS = 20;      // 50 Hz
unsigned long lastPrintTime = 0;
const unsigned long PRINT_INTERVAL_MS = 200;

inline float diagonalSpeed(float spd) { return (spd >= TOP_SPEED) ? spd * 0.7f : spd; }

// ─── Movements ───────────────────────────────────────────────────────
void stopMotors()       { motor1.Stop();        motor2.Stop();        }
void brakeMotors(uint8_t f) { motor1.Brake(f);  motor2.Brake(f);      }
void forward(float v)   { motor1.TurnLeft(v);   motor2.TurnRight(v);  }
void backward(float v)  { motor1.TurnRight(v);  motor2.TurnLeft(v);   }
void turnLeft(float v)  { motor1.TurnRight(v);  motor2.TurnRight(v);  }
void turnRight(float v) { motor1.TurnLeft(v);   motor2.TurnLeft(v);   }
void upRight(float v)   { motor1.TurnLeft(v);   motor2.Stop();        }
void upLeft(float v)    { motor2.TurnRight(v);  motor1.Stop();        }
void downRight(float v) { motor2.TurnLeft(v);   motor1.Stop();        }
void downLeft(float v)  { motor1.TurnRight(v);  motor2.Stop();        }

void throttledPrint(const String& msg) {
  unsigned long now = millis();
  if (now - lastPrintTime >= PRINT_INTERVAL_MS) {
    Serial.println(msg);
    lastPrintTime = now;
  }
}

void onConnect() {
  Serial.println("PS3 controller CONNECTED");
  Ps3.setPlayer(1);                   // light LED 1 on the controller
}

// ─── CAN / ECU broadcast (SN65HVD230 transceiver) ─────────────────────
// This ESP32 is now the ECU: it puts the REAL motor state on the CAN bus so
// the dashboard shows live throttle/rpm/speed/brake. Exact frame format the
// dashboard decodes: 0x100 (throttle, rpm big-endian, speed, counter in byte 7)
// every 20 ms, and 0x200 (brake, counter) every 50 ms, at 500 kbit/s.
const gpio_num_t CAN_TX_GPIO = GPIO_NUM_21;   // -> SN65HVD230 "D" (TXD)
const gpio_num_t CAN_RX_GPIO = GPIO_NUM_22;   // -> SN65HVD230 "R" (RXD)

uint8_t  ecuThrottle = 0;      // 0..100 %, broadcast as throttle
bool     ecuBrake    = false;  // broadcast brake state
uint8_t  cnt100 = 0, cnt200 = 0;   // rolling counters (byte 7); dashboard checks +1 each frame
bool     canUp = false;
unsigned long lastBrakeFrameMs = 0;
const unsigned long BRAKE_FRAME_MS = 50;      // 0x200 cadence

// ─── Attack-indicator LEDs (on THIS ECU board) ───────────────────────
// In NORMAL CAN mode the ESP32 never receives its own frames, so ANY frame
// it RECEIVES comes from another node = the attacker (DoS flood, fuzzing, or
// spoofed 0x100/0x200). Red lights on a received frame and holds briefly so a
// short burst is still visible; green = bus up and nothing hostile heard.
const uint8_t LED_GREEN = 32;   // -> 220-330 ohm -> LED -> GND
const uint8_t LED_RED   = 33;   // -> 220-330 ohm -> LED -> GND
unsigned long attackHoldUntil = 0;
const unsigned long ATTACK_HOLD_MS = 1500;

void setupCan() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_GPIO, CAN_RX_GPIO, TWAI_MODE_NORMAL);
  g.rx_queue_len = 32;   // bigger RX queue so a flood doesn't get missed
  twai_timing_config_t  t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t  f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) == ESP_OK && twai_start() == ESP_OK) {
    canUp = true;
    Serial.println("CAN (ECU) up: 500 kbit/s, TX=GPIO21 RX=GPIO22");
  } else {
    Serial.println("CAN init FAILED (check the SN65HVD230 wiring)");
  }
}

void canSend(uint32_t id, const uint8_t *d) {
  if (!canUp) return;
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;
  for (int i = 0; i < 8; i++) m.data[i] = d[i];
  twai_transmit(&m, 0);     // timeout 0: never block the control loop
}

void sendThrottleFrame() {
  uint16_t rpm   = (uint16_t)ecuThrottle * 60;        // 0..6000
  uint8_t  speed = (uint8_t)(ecuThrottle * 12 / 10);  // 0..120 km/h
  uint8_t d[8] = {0};
  d[0] = ecuThrottle;
  d[1] = rpm >> 8;
  d[2] = rpm & 0xFF;
  d[3] = speed;
  d[7] = cnt100++;
  canSend(0x100, d);
}

void sendBrakeFrame() {
  uint8_t d[8] = {0};
  d[0] = ecuBrake ? 1 : 0;
  d[7] = cnt200++;
  canSend(0x200, d);
}

// Drain the RX queue and drive the LEDs. Any received frame = a hostile node
// on the bus (we never hear our own), so it turns the red LED on.
void pollBusAndDetect() {
  twai_message_t m;
  bool got = false;
  while (twai_receive(&m, 0) == ESP_OK) got = true;   // empty the whole queue
  unsigned long now = millis();
  if (got) attackHoldUntil = now + ATTACK_HOLD_MS;
  bool attack = (now < attackHoldUntil);
  digitalWrite(LED_RED,   attack ? HIGH : LOW);
  digitalWrite(LED_GREEN, (canUp && !attack) ? HIGH : LOW);
}

// ─── Setup ───────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  motor1.begin();
  motor2.begin();

  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_RED, OUTPUT);
  digitalWrite(LED_GREEN, HIGH);      // healthy until the bus says otherwise
  digitalWrite(LED_RED, LOW);

#if USE_CAN
  setupCan();                         // start broadcasting ECU frames on the CAN bus
#endif

  Ps3.attachOnConnect(onConnect);
  Ps3.begin("d4:8a:fc:c6:b5:4a");     // = master MAC stored in your controller
  uint8_t bt[6];
  esp_read_mac(bt, ESP_MAC_BT);
  Serial.printf("ESP32 Bluetooth MAC now: %02x:%02x:%02x:%02x:%02x:%02x\n",
                bt[0], bt[1], bt[2], bt[3], bt[4], bt[5]);
  Serial.printf("Ps3.getAddress(): %s\n", Ps3.getAddress().c_str());
  Serial.println("Waiting for PS3 controller... press the PS button");
}

// ─── Loop ────────────────────────────────────────────────────────────
void loop() {
  unsigned long now = millis();
  if (now - lastLoopTime < LOOP_INTERVAL_MS) return;
  lastLoopTime = now;

  // ── Broadcast the ECU frames every cycle, using the state from the last
  //    cycle. This keeps the dashboard live even while braking or if the
  //    controller drops. 0x100 @ 20 ms (this loop), 0x200 @ 50 ms. ──────
#if USE_CAN
  // Only transmit when the bus is HEALTHY. On an incomplete/unterminated bus
  // (no ACK) the error counter climbs; we then stop sending so there's no error
  // storm -> no crash, and the PS3 Bluetooth keeps working. When a real 2nd node
  // (the dashboard) answers, the counter stays low and frames flow normally.
  static unsigned long lastBusChk = 0;
  static bool canHealthy = false;
  if (now - lastBusChk >= 200) {
    lastBusChk = now;
    twai_status_info_t st;
    if (twai_get_status_info(&st) == ESP_OK) {
      if (st.state == TWAI_STATE_BUS_OFF)      { twai_initiate_recovery(); canHealthy = false; }
      else if (st.state == TWAI_STATE_STOPPED) { twai_start();            canHealthy = false; }
      else canHealthy = (st.tx_error_counter < 96);   // RUNNING and not error-passive
    }
  }
  if (canHealthy) {
    sendThrottleFrame();
    if (now - lastBrakeFrameMs >= BRAKE_FRAME_MS) { lastBrakeFrameMs = now; sendBrakeFrame(); }
  }
  pollBusAndDetect();                 // listen for hostile frames -> green/red LEDs
#endif

  if (!Ps3.isConnected()) {
    stopMotors();                     // safety: stop if controller is lost
    appliedSpeed = 0.0f;
    lastCommand = "Stop";
    ecuThrottle = 0; ecuBrake = false;   // report standstill on the bus
    throttledPrint("Controller disconnected...");
    return;
  }

  speedChanged = false;

  bool currL2 = Ps3.data.button.l2;
  bool currL1 = Ps3.data.button.l1;
  bool currR1 = Ps3.data.button.r1;

  if (currL2 && !prevL2)      { currentSpeed = TOP_SPEED * 0.5f; speedChanged = true; Serial.println("Speed: 50%");  }
  else if (currL1 && !prevL1) { currentSpeed = TOP_SPEED * 0.7f; speedChanged = true; Serial.println("Speed: 70%");  }
  else if (currR1 && !prevR1) { currentSpeed = TOP_SPEED;        speedChanged = true; Serial.println("Speed: 100%"); }
  prevL2 = currL2; prevL1 = currL1; prevR1 = currR1;

  // ── Brake (R2) has priority over every movement ──────────────────
  // R2 is pressure-sensitive (0..255): press harder to brake harder.
  uint8_t r2 = Ps3.data.analog.button.r2;
  if (r2 > 20) {
    brakeMotors(r2);
    appliedSpeed = 0.0f;                 // kill the ramp so we restart from 0 after braking
    lastCommand = "Brake";
    ecuThrottle = 0; ecuBrake = true;   // broadcast brake ON, throttle 0
    throttledPrint("Brake");
    return;                       // ignore direction buttons while braking
  }

  bool up    = Ps3.data.button.triangle;
  bool down  = Ps3.data.button.cross;
  bool left  = Ps3.data.button.left;
  bool right = Ps3.data.button.right;

  float dSpd = diagonalSpeed(currentSpeed);

  // ── Pick the direction + target speed from the buttons ───────────
  void (*moveFn)(float) = nullptr;
  const char *cmd = "Stop";
  float target = 0.0f;
  if      (up   && right) { moveFn = upRight;   cmd = "Up-Right";   target = dSpd; }
  else if (up   && left)  { moveFn = upLeft;    cmd = "Up-Left";    target = dSpd; }
  else if (down && right) { moveFn = downRight; cmd = "Down-Right"; target = dSpd; }
  else if (down && left)  { moveFn = downLeft;  cmd = "Down-Left";  target = dSpd; }
  else if (up)            { moveFn = forward;   cmd = "Forward";    target = currentSpeed; }
  else if (down)          { moveFn = backward;  cmd = "Backward";   target = currentSpeed; }
  else if (right)         { moveFn = turnRight; cmd = "Right";      target = currentSpeed; }
  else if (left)          { moveFn = turnLeft;  cmd = "Left";       target = currentSpeed; }

  // ── Gradual accel / decel (inertia, like a real car) ─────────────
  // appliedSpeed eases toward the target instead of snapping to it.
  if (appliedSpeed < target)      appliedSpeed = min(target, appliedSpeed + ACCEL_STEP);
  else if (appliedSpeed > target) appliedSpeed = max(target, appliedSpeed - DECEL_STEP);

  // ── Apply to the motors ──────────────────────────────────────────
  if (moveFn && appliedSpeed > 1.0f) moveFn(appliedSpeed);   // keep the ramp moving each cycle
  else                               stopMotors();
  lastCommand = cmd;
  throttledPrint(cmd);

  // ── Broadcast the REAL applied speed, so the dashboard needles follow
  //    the acceleration smoothly instead of jumping. ────────────────
  ecuBrake = false;                               // brake path returned earlier
  ecuThrottle = (uint8_t)((appliedSpeed * 100.0f) / MAX_DUTY + 0.5f);
}
