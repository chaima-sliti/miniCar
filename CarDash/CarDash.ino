/**
 * CarDash.ino
 * Minimal car dashboard: boots the VIEWE board + LVGL, starts the CAN
 * receiver, and shows one full-screen instrument cluster
 * (RPM, speed, throttle, brake, CAN bus status).
 * No WiFi, no other screens.
 */
#include <Arduino.h>
#include <esp_display_panel.hpp>
#include <lvgl.h>
#include "lvgl_v8_port.h"

#include "src/config/Config.h"
#include "src/can/CanBus.h"
#include "driver/twai.h"
#include "src/ui/CanDashScreen.h"

using namespace esp_panel::drivers;
using namespace esp_panel::board;

CanDashScreen dashScreen;

void setup()
{
    Serial.begin(115200);
    Serial.println(APP_NAME);

    Serial.println("Initializing board");
    Board *board = new Board();
    board->init();
#if LVGL_PORT_AVOID_TEARING_MODE
    auto lcd = board->getLCD();
    lcd->configFrameBufferNumber(LVGL_PORT_DISP_BUFFER_NUM);
#if ESP_PANEL_DRIVERS_BUS_ENABLE_RGB && CONFIG_IDF_TARGET_ESP32S3
    auto lcd_bus = lcd->getBus();
    if (lcd_bus->getBasicAttributes().type == ESP_PANEL_BUS_TYPE_RGB) {
        static_cast<BusRGB *>(lcd_bus)->configRGB_BounceBufferSize(lcd->getFrameWidth() * 20);
    }
#endif
#endif
    delay(300);
    assert(board->begin());

    Serial.println("Initializing LVGL");
    lvgl_port_init(board->getLCD(), board->getTouch());

    // Start CAN after the display is up, so a pin clash shows as a clear error
    if (!CanBus::instance().begin()) {
        Serial.println("CAN failed to start (check CAN_TX_GPIO / CAN_RX_GPIO in Config.h)");
    }

    Serial.println("Creating UI");
    lvgl_port_lock(-1);

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, COLOR_BG_DARK, 0);
    lv_obj_set_style_pad_all(scr, 16, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    dashScreen.create(scr);

    lvgl_port_unlock();
}

void loop()
{
    delay(1000);

    // CAN diagnostic, once per second, on the Serial Monitor (115200)
    CanSnapshot s = CanBus::instance().snapshot();
    twai_status_info_t st = {};
    twai_get_status_info(&st);
    const char *sn[] = {"STOPPED", "RUNNING", "BUS_OFF", "RECOVERING"};
    Serial.printf("CAN %s  frames=%lu (%lu/s)  thr=%u%% rpm=%u spd=%u brake=%d  bad=%lu  rxErrCnt=%lu txErrCnt=%lu busErr=%lu\n",
                  sn[st.state & 3], (unsigned long)s.framesTotal, (unsigned long)s.framesPerSec,
                  s.throttle, s.rpm, s.speed, s.brake, (unsigned long)s.badFrames,
                  (unsigned long)st.rx_error_counter, (unsigned long)st.tx_error_counter,
                  (unsigned long)st.bus_error_count);
}
