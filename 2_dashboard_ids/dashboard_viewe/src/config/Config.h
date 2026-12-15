/**
 * Config.h - colours + CAN pins for the car dashboard
 */
#pragma once
#include <lvgl.h>

#define APP_NAME "Car Dash"

// --- CAN (SN65HVD230 transceiver) ---
// Change these if GPIO17/18 are used by the display or touch on your board.
#define CAN_TX_GPIO 17
#define CAN_RX_GPIO 18

// --- Colours ---
#define COLOR_BG_DARK      lv_color_hex(0x0F1B33)
#define COLOR_BG_DARK2     lv_color_hex(0x14213D)
#define COLOR_TEXT_LIGHT   lv_color_hex(0xFFFFFF)
#define COLOR_TEXT_MUTED   lv_color_hex(0xB8C2D9)
