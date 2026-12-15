/**
 * CanDashScreen.h
 * "Car" screen: live instrument cluster fed by the CAN bus.
 *   - RPM arc gauge, speed, throttle bar, brake indicator
 *   - CAN bus panel (status, frames/s, total, counter errors, bad frames)
 *
 * It owns a 50 ms lv_timer that reads CanBus::snapshot() and updates the
 * existing widgets in place (no rebuild, so no flicker at 20 Hz).
 */
#pragma once

#include "Screen.h"

class CanDashScreen : public Screen {
public:
    void create(lv_obj_t *parent) override;
    void destroy() override;
    void refresh() override { update(); }   // never rebuild: the timer keeps it fresh
    const char *getName() override { return "Car"; }

private:
    static void onTimer(lv_timer_t *t);
    void update();

    lv_timer_t *timer = nullptr;

    // Widgets updated every tick
    lv_obj_t *rpmArc = nullptr;
    lv_obj_t *rpmLabel = nullptr;
    lv_obj_t *speedLabel = nullptr;
    lv_obj_t *throttleBar = nullptr;
    lv_obj_t *throttleLabel = nullptr;
    lv_obj_t *brakePanel = nullptr;
    lv_obj_t *brakeLabel = nullptr;
    lv_obj_t *statusVal = nullptr;
    lv_obj_t *rateVal = nullptr;
    lv_obj_t *totalVal = nullptr;
    lv_obj_t *cntErrVal = nullptr;
    lv_obj_t *badVal = nullptr;
    lv_obj_t *logLabel = nullptr;   // last few raw frames (ID + data), unknown IDs highlighted

    // Last values shown (skip redundant redraws)
    int lastRpm = -1, lastSpeed = -1, lastThrottle = -1, lastBrake = -1, lastStatus = -1;
    int lastRate = -1, lastTotal = -1, lastCntErr = -1, lastBad = -1;
    int lastAttack = -1;   // brake panel doubles as a red "UNDER ATTACK" banner while flooded
    uint32_t lastLogSeq = 0;   // only rebuild the log text when new frames actually arrived
};
