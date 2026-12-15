/*
  CAN BUS DIAGNOSTIC - ESP32 + SN65HVD230 on GPIO21 (TX) / GPIO22 (RX), 500 kbit/s.
  No Bluetooth, no motors. Sends ONE test frame per second and reports bus health.
  Slow on purpose -> no error storm, no crash, safe on an incomplete bus.

  How to read it:
   - txOk climbs & txErrCnt stays ~0  -> frames are ACKed = BUS OK (a 2nd node answers)
   - txErrCnt climbs to 128+ / state=BUS_OFF -> NO node acknowledges
        => wiring problem: CANH/CANL, no common GND, no 120 ohm, or dead transceiver
   - rx climbs -> this node RECEIVES frames from another node (that link works)
*/
#include "driver/twai.h"

const gpio_num_t TX_PIN = GPIO_NUM_21;
const gpio_num_t RX_PIN = GPIO_NUM_22;

unsigned long lastTx = 0, lastRpt = 0;
unsigned long rxCount = 0, txOk = 0, txFail = 0;

void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.println("\n=== CAN BUS DIAGNOSTIC ===");

  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(TX_PIN, RX_PIN, TWAI_MODE_NORMAL);
  g.rx_queue_len = 32;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

  if (twai_driver_install(&g, &t, &f) == ESP_OK && twai_start() == ESP_OK) {
    Serial.println("CAN ready: 500 kbit/s, TX=GPIO21 RX=GPIO22. Sending 1 test frame/s.");
  } else {
    Serial.println("CAN install FAILED");
  }
}

void loop() {
  unsigned long now = millis();

  // Drain any received frames and show them
  twai_message_t m;
  while (twai_receive(&m, 0) == ESP_OK) {
    rxCount++;
    Serial.printf("  RX  id=0x%X  dlc=%d\n", (unsigned)m.identifier, m.data_length_code);
  }

  // Send one test frame per second
  if (now - lastTx >= 1000) {
    lastTx = now;
    twai_message_t tx = {};
    tx.identifier = 0x123;
    tx.data_length_code = 8;
    for (int i = 0; i < 8; i++) tx.data[i] = i;
    if (twai_transmit(&tx, pdMS_TO_TICKS(50)) == ESP_OK) txOk++; else txFail++;
  }

  // Report bus health once per second
  if (now - lastRpt >= 1000) {
    lastRpt = now;
    twai_status_info_t st;
    twai_get_status_info(&st);
    const char *sn[] = {"STOPPED", "RUNNING", "BUS_OFF", "RECOVERING"};
    Serial.printf("state=%s  txErrCnt=%d  rxErrCnt=%d  txOk=%lu  txFail=%lu  rx=%lu\n",
                  sn[st.state], st.tx_error_counter, st.rx_error_counter, txOk, txFail, rxCount);
    if (st.state == TWAI_STATE_BUS_OFF)      twai_initiate_recovery();
    else if (st.state == TWAI_STATE_STOPPED) twai_start();
  }

  delay(5);   // feed the watchdog -> no crash even if the bus is broken
}
