#include "CanDashScreen.h"
#include "../config/Config.h"
#include "../can/CanBus.h"

// Frame is considered "live" if the last one arrived within this window.
// 0x100 is sent every 20 ms and 0x200 every 50 ms, so this tolerates a few losses.
static const uint32_t STALE_MS = 250;

// Normal bus load is ~70 frames/s (throttle 50/s + brake 20/s). A DoS or fuzzing
// flood pushes this into the thousands. Above this rate we treat the bus as
// under attack: the gauges fail safe to 0 and the status shows ATTACK, instead
// of calmly displaying whatever values still slip through the flood.
static const uint32_t FLOOD_RATE = 300;   // frames/s

static const lv_color_t C_GREEN  = lv_color_hex(0x10B981);
static const lv_color_t C_ORANGE = lv_color_hex(0xF59E0B);
static const lv_color_t C_RED    = lv_color_hex(0xEF4444);
static const lv_color_t C_BLUE   = lv_color_hex(0x3B82F6);

// A rounded dark panel used by every block on this screen.
static lv_obj_t *makePanel(lv_obj_t *parent, lv_coord_t w, lv_coord_t h)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_size(p, w, h);
    lv_obj_set_style_bg_color(p, COLOR_BG_DARK2, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_pad_all(p, 12, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static lv_obj_t *makeLabel(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

// One "name ........ value" line; returns the value label so it can be updated.
static lv_obj_t *addRow(lv_obj_t *parent, const char *name)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, lv_pct(100), 18);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *n = makeLabel(row, name, &lv_font_montserrat_14, COLOR_TEXT_MUTED);
    lv_obj_align(n, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *v = makeLabel(row, "--", &lv_font_montserrat_14, COLOR_TEXT_LIGHT);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    return v;
}

void CanDashScreen::create(lv_obj_t *parent)
{
    // Reset the "last shown" cache: the widgets are brand new
    lastRpm = lastSpeed = lastThrottle = lastBrake = lastStatus = -1;
    lastRate = lastTotal = lastCntErr = lastBad = -1;
    lastAttack = -1;

    root = lv_obj_create(parent);
    lv_obj_set_size(root, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_pad_column(root, 12, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);

    // ================= Left: RPM gauge + throttle =================
    lv_obj_t *left = makePanel(root, 440, lv_pct(100));

    rpmArc = lv_arc_create(left);
    lv_obj_set_size(rpmArc, 290, 290);
    lv_arc_set_rotation(rpmArc, 135);          // gauge opens at the bottom
    lv_arc_set_bg_angles(rpmArc, 0, 270);
    lv_arc_set_range(rpmArc, 0, 6000);
    lv_arc_set_value(rpmArc, 0);
    lv_obj_remove_style(rpmArc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(rpmArc, LV_OBJ_FLAG_CLICKABLE);   // a display, not a control
    lv_obj_set_style_arc_width(rpmArc, 18, LV_PART_MAIN);
    lv_obj_set_style_arc_width(rpmArc, 18, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(rpmArc, lv_color_hex(0x24355C), LV_PART_MAIN);
    lv_obj_set_style_arc_color(rpmArc, C_BLUE, LV_PART_INDICATOR);
    lv_obj_align(rpmArc, LV_ALIGN_TOP_MID, 0, 0);

    rpmLabel = makeLabel(rpmArc, "0", &lv_font_montserrat_48, COLOR_TEXT_LIGHT);
    lv_obj_align(rpmLabel, LV_ALIGN_CENTER, 0, -8);
    lv_obj_t *rpmUnit = makeLabel(rpmArc, "RPM", &lv_font_montserrat_14, COLOR_TEXT_MUTED);
    lv_obj_align(rpmUnit, LV_ALIGN_CENTER, 0, 28);

    // Throttle: caption + value on one line, bar underneath
    lv_obj_t *thrCap = makeLabel(left, "THROTTLE", &lv_font_montserrat_12, COLOR_TEXT_MUTED);
    lv_obj_align(thrCap, LV_ALIGN_BOTTOM_LEFT, 0, -26);
    throttleLabel = makeLabel(left, "0%", &lv_font_montserrat_16, COLOR_TEXT_LIGHT);
    lv_obj_align(throttleLabel, LV_ALIGN_BOTTOM_RIGHT, 0, -24);

    throttleBar = lv_bar_create(left);
    lv_obj_set_size(throttleBar, 416, 16);
    lv_bar_set_range(throttleBar, 0, 100);
    lv_bar_set_value(throttleBar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(throttleBar, lv_color_hex(0x24355C), LV_PART_MAIN);
    lv_obj_set_style_bg_color(throttleBar, C_GREEN, LV_PART_INDICATOR);
    lv_obj_align(throttleBar, LV_ALIGN_BOTTOM_MID, 0, 0);

    // ================= Right column =================
    lv_obj_t *right = lv_obj_create(root);
    lv_obj_set_height(right, lv_pct(100));
    lv_obj_set_flex_grow(right, 1);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(right, 0, 0);
    lv_obj_set_style_pad_all(right, 0, 0);
    lv_obj_set_style_pad_row(right, 12, 0);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(right, LV_OBJ_FLAG_SCROLLABLE);

    // --- Speed ---
    lv_obj_t *speedPanel = makePanel(right, lv_pct(100), 120);
    lv_obj_t *spdCap = makeLabel(speedPanel, "SPEED", &lv_font_montserrat_12, COLOR_TEXT_MUTED);
    lv_obj_align(spdCap, LV_ALIGN_TOP_LEFT, 0, 0);
    speedLabel = makeLabel(speedPanel, "0", &lv_font_montserrat_48, COLOR_TEXT_LIGHT);
    lv_obj_align(speedLabel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *kmh = makeLabel(speedPanel, "km/h", &lv_font_montserrat_16, COLOR_TEXT_MUTED);
    lv_obj_align(kmh, LV_ALIGN_BOTTOM_RIGHT, 0, -6);

    // --- Brake ---
    brakePanel = makePanel(right, lv_pct(100), 56);
    lv_obj_set_style_bg_color(brakePanel, lv_color_hex(0x24355C), 0);
    brakeLabel = makeLabel(brakePanel, "BRAKE OFF", &lv_font_montserrat_22, COLOR_TEXT_MUTED);
    lv_obj_center(brakeLabel);

    // --- Bus status ---
    lv_obj_t *busPanel = makePanel(right, lv_pct(100), 144);
    lv_obj_set_flex_grow(busPanel, 1);   // take the remaining height
    lv_obj_set_style_pad_all(busPanel, 10, 0);
    lv_obj_set_flex_flow(busPanel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(busPanel, 0, 0);
    makeLabel(busPanel, "CAN BUS  |  500 kbit/s", &lv_font_montserrat_12, COLOR_TEXT_MUTED);
    statusVal = addRow(busPanel, "Status");
    rateVal   = addRow(busPanel, "Frames / s");
    totalVal  = addRow(busPanel, "Total frames");
    cntErrVal = addRow(busPanel, "Counter errors");
    badVal    = addRow(busPanel, "Bad frames");

    // --- Recent frames (last few raw frames; unknown IDs in red) ---
    lv_obj_t *logCap = makeLabel(busPanel, "RECENT FRAMES", &lv_font_montserrat_12, COLOR_TEXT_MUTED);
    lv_obj_set_style_pad_top(logCap, 8, 0);

    logLabel = lv_label_create(busPanel);
    lv_obj_set_width(logLabel, lv_pct(100));
    lv_obj_set_style_text_font(logLabel, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(logLabel, COLOR_TEXT_LIGHT, 0);
    lv_label_set_long_mode(logLabel, LV_LABEL_LONG_CLIP);
    lv_label_set_recolor(logLabel, true);   // lets a line be wrapped in "#rrggbb text#" to color it
    lv_label_set_text(logLabel, "--");

    // 20 Hz refresh. LVGL timers run inside the LVGL task, so touching widgets here is safe.
    timer = lv_timer_create(onTimer, 50, this);
    update();
}

void CanDashScreen::destroy()
{
    // The timer points at `this`, so it must die with the screen.
    if (timer != nullptr) {
        lv_timer_del(timer);
        timer = nullptr;
    }
    Screen::destroy();
    rpmArc = rpmLabel = speedLabel = throttleBar = throttleLabel = nullptr;
    brakePanel = brakeLabel = statusVal = rateVal = totalVal = cntErrVal = badVal = nullptr;
    logLabel = nullptr;
}

void CanDashScreen::onTimer(lv_timer_t *t)
{
    static_cast<CanDashScreen *>(t->user_data)->update();
}

void CanDashScreen::update()
{
    if (root == nullptr) return;

    CanSnapshot s = CanBus::instance().snapshot();
    uint32_t now = millis();

    bool thrLive = s.lastThrottleMs != 0 && (now - s.lastThrottleMs) < STALE_MS;
    bool brkLive = s.lastBrakeMs != 0 && (now - s.lastBrakeMs) < STALE_MS;

    // Flood / DoS: an abnormally high frame rate means the bus is being jammed.
    // We stop trusting the decoded signals and fail the gauges safe to 0, the
    // same way the ECU drops its LED actuator to 0 while flooded.
    bool underAttack = s.framesPerSec > FLOOD_RATE;

    // ---- Signals (0 when frames stop arriving OR while under attack) ----
    int rpm      = (thrLive && !underAttack) ? s.rpm : 0;
    int speed    = (thrLive && !underAttack) ? s.speed : 0;
    int throttle = (thrLive && !underAttack) ? s.throttle : 0;
    int brake    = (brkLive && !underAttack) ? (s.brake ? 1 : 0) : 0;

    if (rpm != lastRpm) {
        lastRpm = rpm;
        lv_arc_set_value(rpmArc, rpm);
        lv_label_set_text_fmt(rpmLabel, "%d", rpm);
        lv_color_t c = (rpm >= 5400) ? C_RED : (rpm >= 4500) ? C_ORANGE : C_BLUE;   // redline colours
        lv_obj_set_style_arc_color(rpmArc, c, LV_PART_INDICATOR);
    }
    if (speed != lastSpeed) {
        lastSpeed = speed;
        lv_label_set_text_fmt(speedLabel, "%d", speed);
    }
    if (throttle != lastThrottle) {
        lastThrottle = throttle;
        lv_bar_set_value(throttleBar, throttle, LV_ANIM_OFF);
        lv_label_set_text_fmt(throttleLabel, "%d%%", throttle);
    }
    // Brake panel. While under attack it is taken over as a red "UNDER ATTACK"
    // banner, so the flood is impossible to miss on the screen.
    int attackFlag = underAttack ? 1 : 0;
    if (brake != lastBrake || attackFlag != lastAttack) {
        lastBrake = brake;
        lastAttack = attackFlag;
        if (underAttack) {
            lv_obj_set_style_bg_color(brakePanel, C_RED, 0);
            lv_label_set_text(brakeLabel, "! UNDER ATTACK");
            lv_obj_set_style_text_color(brakeLabel, lv_color_white(), 0);
        } else {
            lv_obj_set_style_bg_color(brakePanel, brake ? C_RED : lv_color_hex(0x24355C), 0);
            lv_label_set_text(brakeLabel, brake ? "BRAKE ON" : "BRAKE OFF");
            lv_obj_set_style_text_color(brakeLabel, brake ? lv_color_white() : COLOR_TEXT_MUTED, 0);
        }
    }

    // ---- Bus panel ----
    // 0 = CAN off, 1 = bus-off, 2 = no data, 3 = live, 4 = under attack (flood)
    // Attack takes priority: even though frames are "live", they can't be trusted.
    int status = !s.started ? 0 : underAttack ? 4 : (s.busState == 2 || s.busState == 3) ? 1 : (!thrLive && !brkLive) ? 2 : 3;
    if (status != lastStatus) {
        lastStatus = status;
        static const char *txt[] = {"CAN OFF", "BUS OFF", "NO DATA", "LIVE", "UNDER ATTACK"};
        lv_label_set_text(statusVal, txt[status]);
        lv_obj_set_style_text_color(statusVal, status == 3 ? C_GREEN : status == 2 ? C_ORANGE : C_RED, 0);
    }
    if ((int)s.framesPerSec != lastRate) {
        lastRate = (int)s.framesPerSec;
        lv_label_set_text_fmt(rateVal, "%d", lastRate);
    }
    if ((int)s.framesTotal != lastTotal) {
        lastTotal = (int)s.framesTotal;
        lv_label_set_text_fmt(totalVal, "%d", lastTotal);
    }
    if ((int)s.counterErrors != lastCntErr) {
        lastCntErr = (int)s.counterErrors;
        lv_label_set_text_fmt(cntErrVal, "%d", lastCntErr);
        lv_obj_set_style_text_color(cntErrVal, lastCntErr ? C_RED : COLOR_TEXT_LIGHT, 0);
    }
    if ((int)s.badFrames != lastBad) {
        lastBad = (int)s.badFrames;
        lv_label_set_text_fmt(badVal, "%d", lastBad);
        lv_obj_set_style_text_color(badVal, lastBad ? C_RED : COLOR_TEXT_LIGHT, 0);
    }

    // ---- Recent frames log ----
    // Only rebuild the text when something new actually arrived. This is what
    // keeps a DoS flood (thousands of frames/sec) cheap: no matter how fast
    // frames come in, this label is still only re-formatted at the timer's
    // own rate (20 Hz), and the ring buffer just keeps the latest few.
    if (s.logSeq != lastLogSeq) {
        lastLogSeq = s.logSeq;

        uint32_t n = s.logSeq < CAN_LOG_CAPACITY ? s.logSeq : CAN_LOG_CAPACITY;
        uint32_t oldestIdx = (s.logSeq - n) % CAN_LOG_CAPACITY;

        char buf[256];
        int pos = 0;
        buf[0] = '\0';

        for (uint32_t i = 0; i < n && pos < (int)sizeof(buf) - 60; i++) {
            const CanLogEntry &e = s.log[(oldestIdx + i) % CAN_LOG_CAPACITY];

            const char *tag = (e.id == 0x100) ? "THR" : (e.id == 0x200) ? "BRK" : nullptr;
            char line[80];
            if (tag != nullptr) {
                // Known, well-formed frame: plain text, no recolor markup needed.
                snprintf(line, sizeof(line), "%s  %3d %3d %3d %3d %3d %3d %3d %3d\n",
                         tag, e.data[0], e.data[1], e.data[2], e.data[3],
                         e.data[4], e.data[5], e.data[6], e.data[7]);
            } else {
                // Unknown ID or malformed frame: likely a Fuzzy/DoS injection. Highlight in red.
                snprintf(line, sizeof(line), "#ff5c5c 0x%03lX %3d %3d %3d %3d %3d %3d %3d %3d  ?#\n",
                         (unsigned long)e.id, e.data[0], e.data[1], e.data[2], e.data[3],
                         e.data[4], e.data[5], e.data[6], e.data[7]);
            }
            pos += snprintf(buf + pos, sizeof(buf) - pos, "%s", line);
        }
        if (n == 0) { buf[0] = '-'; buf[1] = '-'; buf[2] = '\0'; }

        lv_label_set_text(logLabel, buf);
    }
}
