/**
 * CanBus.h
 * Listens on the CAN bus using the ESP32-S3's built-in TWAI controller
 * (via the SN65HVD230 transceiver) and decodes the two frames the Uno ECU sends:
 *
 *   0x100 (every 20 ms): d0 = throttle %, d1..d2 = rpm (big-endian), d3 = speed km/h, d7 = rolling counter
 *   0x200 (every 50 ms): d0 = brake (0/1),                                           d7 = rolling counter
 *
 * A background FreeRTOS task does the receiving; the UI only ever reads a
 * copy of the latest values through snapshot(), so LVGL is never blocked.
 *
 * Same singleton style as TaskRepository / WeatherRepository.
 */
#pragma once

#include <Arduino.h>

// How many of the most recent raw frames the dashboard's log panel can show.
// Kept small on purpose: the log is a live glimpse, not a full capture (that
// belongs on the PC over Serial). Bigger values cost a bit more RAM/copy time
// for no real benefit on a 20 Hz display.
static const uint8_t CAN_LOG_CAPACITY = 5;

struct CanLogEntry {
    uint32_t id = 0;
    uint8_t  dlc = 0;
    uint8_t  data[8] = {0};
    bool     unknown = false;   // true if not a plain 8-byte 0x100/0x200 frame
};

struct CanSnapshot {
    bool     started = false;     // TWAI driver is up
    uint8_t  busState = 0;        // twai_state_t: 0 stopped, 1 running, 2 bus-off, 3 recovering

    // Latest decoded signals
    uint8_t  throttle = 0;        // %
    uint16_t rpm = 0;
    uint8_t  speed = 0;           // km/h
    bool     brake = false;

    // millis() of the last valid frame of each kind (0 = never received)
    uint32_t lastThrottleMs = 0;
    uint32_t lastBrakeMs = 0;

    // Statistics (useful for spotting an attacker later)
    uint32_t framesTotal = 0;
    uint32_t framesPerSec = 0;
    uint32_t counterErrors = 0;   // rolling counter (byte 7) did not increment by 1
    uint32_t badFrames = 0;       // unknown ID, wrong length, extended or RTR frame

    // Ring buffer of the last CAN_LOG_CAPACITY raw frames (good and bad alike),
    // oldest first is NOT guaranteed by array order — see logSeq below.
    CanLogEntry log[CAN_LOG_CAPACITY];
    uint32_t    logSeq = 0;   // total frames ever appended; also the ring-buffer write cursor.
                              // The UI compares this against its own last-seen value to know
                              // whether there's anything new to redraw, and to know how many
                              // of the CAN_LOG_CAPACITY slots are valid so far (min(logSeq, CAPACITY)).
};

class CanBus {
public:
    static CanBus &instance();

    /** @brief Install + start TWAI and launch the receive task. Returns false on failure. */
    bool begin();

    /** @brief Thread-safe copy of the latest state. */
    CanSnapshot snapshot();

private:
    CanBus() {}
    static void taskEntry(void *arg);
    void taskLoop();
    void handleFrame(const void *msg);

    CanSnapshot data;
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    bool started = false;

    // Rolling-counter tracking: index 0 = frame 0x100, 1 = frame 0x200
    bool    haveCnt[2] = {false, false};
    uint8_t lastCnt[2] = {0, 0};
};
