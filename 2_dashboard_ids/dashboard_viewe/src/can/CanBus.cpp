#include "CanBus.h"
#include "../config/Config.h"
#include "driver/twai.h"

CanBus &CanBus::instance()
{
    static CanBus inst;
    return inst;
}

bool CanBus::begin()
{
    if (started) return true;

    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)CAN_TX_GPIO, (gpio_num_t)CAN_RX_GPIO, TWAI_MODE_NORMAL);
    g.rx_queue_len = 32;   // default is 5: too small if the UI/WiFi hogs the CPU for a moment
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g, &t, &f) != ESP_OK) {
        Serial.println("CAN: twai_driver_install FAILED");
        return false;
    }
    if (twai_start() != ESP_OK) {
        Serial.println("CAN: twai_start FAILED");
        twai_driver_uninstall();
        return false;
    }

    started = true;
    portENTER_CRITICAL(&lock);
    data.started = true;
    portEXIT_CRITICAL(&lock);

    // Core 0 (WiFi core); LVGL runs on the Arduino core. Priority above LVGL's (2).
    xTaskCreatePinnedToCore(taskEntry, "can_rx", 4096, this, 3, nullptr, 0);
    Serial.printf("CAN: listening at 500 kbit/s (TX=GPIO%d RX=GPIO%d)\n", CAN_TX_GPIO, CAN_RX_GPIO);
    return true;
}

CanSnapshot CanBus::snapshot()
{
    portENTER_CRITICAL(&lock);
    CanSnapshot copy = data;
    portEXIT_CRITICAL(&lock);
    return copy;
}

void CanBus::taskEntry(void *arg)
{
    static_cast<CanBus *>(arg)->taskLoop();
}

void CanBus::taskLoop()
{
    uint32_t lastSecTick = millis();
    uint32_t framesAtLastTick = 0;

    for (;;) {
        twai_message_t msg;
        if (twai_receive(&msg, pdMS_TO_TICKS(50)) == ESP_OK) {
            handleFrame(&msg);
        }

        // Once per second: frame rate + bus health
        uint32_t now = millis();
        if (now - lastSecTick >= 1000) {
            lastSecTick = now;

            twai_status_info_t st;
            twai_get_status_info(&st);

            // If the controller went bus-off (e.g. heavy error injection), recover it.
            if (st.state == TWAI_STATE_BUS_OFF) {
                twai_initiate_recovery();
            } else if (st.state == TWAI_STATE_STOPPED) {
                twai_start();   // recovery finishes in STOPPED state
            }

            portENTER_CRITICAL(&lock);
            data.framesPerSec = data.framesTotal - framesAtLastTick;
            framesAtLastTick = data.framesTotal;
            data.busState = (uint8_t)st.state;
            portEXIT_CRITICAL(&lock);
        }
    }
}

void CanBus::handleFrame(const void *m)
{
    const twai_message_t *msg = static_cast<const twai_message_t *>(m);
    uint32_t now = millis();
    if (now == 0) now = 1;   // 0 means "never received"

    // Anything that is not a plain 8-byte data frame with a known ID is "bad"
    int idx = -1;
    if (!msg->extd && !msg->rtr && msg->data_length_code == 8) {
        if (msg->identifier == 0x100) idx = 0;
        else if (msg->identifier == 0x200) idx = 1;
    }

    portENTER_CRITICAL(&lock);
    data.framesTotal++;

    // Log this frame (good or bad) into the ring buffer, before any early return,
    // so an unknown/malformed ID (the signature of a Fuzzy attack) still shows up.
    CanLogEntry &slot = data.log[data.logSeq % CAN_LOG_CAPACITY];
    slot.id      = msg->identifier;
    slot.dlc     = msg->data_length_code;
    slot.unknown = (idx < 0);
    uint8_t n = slot.dlc > 8 ? 8 : slot.dlc;
    for (uint8_t i = 0; i < n; i++) slot.data[i] = msg->data[i];
    for (uint8_t i = n; i < 8; i++) slot.data[i] = 0;
    data.logSeq++;

    if (idx < 0) {
        data.badFrames++;
        portEXIT_CRITICAL(&lock);
        return;
    }

    // Rolling counter must go up by exactly 1 (wraps 255 -> 0)
    uint8_t cnt = msg->data[7];
    if (haveCnt[idx] && cnt != (uint8_t)(lastCnt[idx] + 1)) {
        data.counterErrors++;
    }
    haveCnt[idx] = true;
    lastCnt[idx] = cnt;

    if (idx == 0) {
        data.throttle = msg->data[0];
        data.rpm = ((uint16_t)msg->data[1] << 8) | msg->data[2];
        data.speed = msg->data[3];
        data.lastThrottleMs = now;
    } else {
        data.brake = (msg->data[0] != 0);
        data.lastBrakeMs = now;
    }
    portEXIT_CRITICAL(&lock);
}
