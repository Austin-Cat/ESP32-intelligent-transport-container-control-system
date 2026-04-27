/**
 * ui_app.cpp — 恒温恒压监控终端 UI (完整实现)
 * 1024x600 | LVGL v8 | HyperOS 扁平化
 */
#include <Arduino.h>
#include <WiFi.h>
#include "SD.h"
#include <SPI.h>
#include <time.h>
#include "waveshare_sd_card.h"
#include "ui_app.h"
#include "chinese_font_16.h"
#include "chinese_font_28.h"
#include "chinese_font_64.h"

/* ═══════════════ 全局 ═══════════════ */
/* 全局字体：中文主字体 + LVGL默认字体(fallback给FontAwesome符号用) */
static lv_font_t ui_font;
static lv_font_t ui_font_big;  /* 28px 大数字字体 */
static lv_font_t ui_font_huge; /* 64px 超大数值字体 */

/* ═══════════════ 背光 PWM (GPIO2 LEDC) ═══════════════ */
#define BL_PWM_FREQ  5000
#define BL_PWM_RES   8
#define BL_PIN       2

void ui_brightness_init() {
    ledcAttach(BL_PIN, BL_PWM_FREQ, BL_PWM_RES);
    ledcWrite(BL_PIN, (uint32_t)g_app.brightness * 255 / 100);
    g_app.screen_on = true;
    Serial.printf("[BL] PWM init: brightness=%d%%\n", g_app.brightness);
}

void ui_brightness_apply(uint8_t pct) {
    if (pct > 100) pct = 100;
    g_app.brightness = pct;
    if (g_app.screen_on)
        ledcWrite(BL_PIN, (uint32_t)pct * 255 / 100);
}

void ui_backlight_off() {
    ledcWrite(BL_PIN, 0);
    g_app.screen_on = false;
    Serial.println("[BL] Backlight OFF");
}

void ui_backlight_on() {
    ledcWrite(BL_PIN, (uint32_t)g_app.brightness * 255 / 100);
    g_app.screen_on = true;
    Serial.println("[BL] Backlight ON");
}

nav_id_t current_nav = NAV_DASHBOARD;
static lv_obj_t *scr[NAV_COUNT] = {};   /* 5个屏幕对象 */
static bool scr_created[NAV_COUNT] = {}; /* 懒加载标记 */
unsigned long last_user_activity_ms = 0;  /* 息屏追踪 */
static void user_activity() { last_user_activity_ms = millis(); }

/* 懒加载：首次切换到某页面时才创建 */
static void ensure_screen(nav_id_t idx);

/* 状态栏 */
static lv_obj_t *sb_time  = NULL;
static lv_obj_t *sb_alarm = NULL;
static lv_obj_t *sb_wifi  = NULL;

/* 底部导航 */
static lv_obj_t *nav_icons[NAV_COUNT]  = {};
static lv_obj_t *nav_labels[NAV_COUNT] = {};
static lv_obj_t *alarm_dot = NULL;

static const char *nav_sym[NAV_COUNT] = {
    LV_SYMBOL_HOME, LV_SYMBOL_IMAGE, LV_SYMBOL_SETTINGS,
    LV_SYMBOL_WARNING, LV_SYMBOL_DRIVE
};
static const char *nav_name[NAV_COUNT] = {
    "\xe4\xb8\xbb\xe9\xa1\xb5",           /* 主页 */
    "\xe4\xbb\xaa\xe8\xa1\xa8\xe7\x9b\x98",  /* 仪表盘 */
    "\xe8\xae\xbe\xe7\xbd\xae",           /* 设置 */
    "\xe5\x91\x8a\xe8\xad\xa6",           /* 告警 */
    "\xe7\xb3\xbb\xe7\xbb\x9f",           /* 系统 */
};

/* ═══════════════ 仪表盘控件 ═══════════════ */
static lv_obj_t *multi_cont = NULL, *single_cont = NULL;
static lv_obj_t *val_temp, *val_humi, *val_press, *val_accel;
static lv_obj_t *tr_temp, *tr_humi, *tr_press, *tr_accel;
static lv_obj_t *dash_ac_dot, *dash_ac_lbl;      /* 仪表盘空调状态 */
static lv_obj_t *dash_valve_dot, *dash_valve_lbl; /* 仪表盘电磁阀状态 */
static lv_obj_t *sv_value, *sv_unit, *sv_label, *sv_min, *sv_max, *sv_trend;
static lv_obj_t *sv_chart = NULL;
static lv_chart_series_t *sv_series = NULL;
static lv_obj_t *mode_btn_lbl = NULL;

/* 多参视图迷你图表 */
static lv_obj_t *mini_chart[4] = {};
static lv_chart_series_t *mini_series[4] = {};
static lv_obj_t *mini_val_lbl[4] = {};

/* ═══════════════ 设置控件 ═══════════════ */
static lv_obj_t *set_content = NULL;
static setting_cat_t set_cat = SET_BASIC;


/* ═══════════════ 告警控件 ═══════════════ */
static lv_obj_t *alm_list = NULL;
static lv_obj_t *alm_count_lbl = NULL;
static lv_obj_t *alm_status_lbl = NULL;

/* ═══════════════ 锁屏控件 ═══════════════ */
static lv_obj_t *lock_overlay     = NULL;
static lv_obj_t *lock_sensor_card = NULL;  /* 传感器信息卡片 */
static lv_obj_t *lock_pwd_area    = NULL;  /* 密码输入区域 */
static lv_obj_t *lock_val_lbl[4]  = {};    /* 温度/湿度/压力/加速度 */
static lv_obj_t *lock_pwd_ta      = NULL;
static lv_obj_t *lock_kb          = NULL;
static lv_obj_t *lock_msg_lbl     = NULL;
bool           lock_info_shown  = false;  /* 信息是否已显示 */
static uint32_t  lock_blocked_until = 0;    /* 连续错误锁定截止时间 (millis) */

/* ═══════════════ 数值直接输入控件 ═══════════════ */
typedef struct { float *target; float min, max, step; lv_obj_t *val_lbl; const char *fmt; const char *unit; bool kb_enabled; } adj_ctx_t;
static adj_ctx_t *num_input_ctx = NULL;   /* 当前正在输入的数值上下文 */
static lv_obj_t *num_kb = NULL;           /* 数值输入键盘 */
static uint32_t  num_kb_created_ms = 0;   /* 防止创建瞬间误触发 */
static void num_value_click(lv_event_t *e); /* 前向声明 */

/* ═══════════════ 工具函数 ═══════════════ */
/* 替代 set_label_fmt（LVGL的%f格式在ESP32上有bug） */
static void set_label_fmt(lv_obj_t *lbl, const char *fmt, ...) {
    char buf[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    lv_label_set_text(lbl, buf);
}

static lv_obj_t *mk_card(lv_obj_t *p, lv_coord_t w, lv_coord_t h) {
    lv_obj_t *c = lv_obj_create(p);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, RADIUS_LG, 0);
    lv_obj_set_style_shadow_width(c, 0, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_pad_all(c, 16, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static lv_obj_t *mk_label(lv_obj_t *p, const char *txt, int sz, lv_color_t clr) {
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, clr, 0);
    lv_obj_set_style_text_font(l, &ui_font, 0);
    (void)sz;
    return l;
}

static lv_obj_t *mk_btn(lv_obj_t *p, const char *txt, lv_color_t bg, lv_color_t fg) {
    lv_obj_t *b = lv_btn_create(p);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 36);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_radius(b, RADIUS_SM, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_text_color(b, fg, 0);
    lv_obj_set_style_text_font(b, &ui_font, 0);
    lv_obj_set_style_pad_hor(b, 14, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *mk_switch(lv_obj_t *p, bool on) {
    lv_obj_t *sw = lv_switch_create(p);
    lv_obj_set_size(sw, 50, 26);
    lv_obj_set_style_bg_color(sw, CLR_BORDER, 0);
    lv_obj_set_style_bg_color(sw, CLR_PRIMARY, (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    return sw;
}

/* ═══════════════════════════════════════════════
 *  导航栏
 * ═══════════════════════════════════════════════ */
static void nav_click(lv_event_t *e) {
    user_activity();
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    ensure_screen((nav_id_t)idx);
    current_nav = (nav_id_t)idx;
    lv_scr_load(scr[idx]);
    /* 高亮当前页面的导航图标 - 遍历当前屏幕的导航栏 */
    lv_obj_t *nav_bar = lv_obj_get_child(scr[idx], lv_obj_get_child_cnt(scr[idx]) - 1);
    if (nav_bar) {
        int cnt = lv_obj_get_child_cnt(nav_bar);
        for (int i = 0; i < cnt && i < NAV_COUNT; i++) {
            lv_obj_t *item = lv_obj_get_child(nav_bar, i);
            if (!item) continue;
            lv_obj_t *ic = lv_obj_get_child(item, 0);
            lv_obj_t *lb = lv_obj_get_child(item, 1);
            lv_color_t c = (i == idx) ? CLR_PRIMARY : CLR_TEXT3;
            if (ic) lv_obj_set_style_text_color(ic, c, 0);
            if (lb) lv_obj_set_style_text_color(lb, c, 0);
        }
    }
}

static void create_nav_bar(lv_obj_t *parent) {
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_set_size(bar, SCREEN_W, NAV_H);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_color(bar, CLR_DIVIDER, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 0; i < NAV_COUNT; i++) {
        lv_obj_t *item = lv_obj_create(bar);
        lv_obj_set_size(item, SCREEN_W / NAV_COUNT - 4, NAV_H - 4);
        lv_obj_set_style_bg_opa(item, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(item, 0, 0);
        lv_obj_set_style_pad_all(item, 0, 0);
        lv_obj_clear_flag(item, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(item, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(item, nav_click, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        nav_icons[i] = lv_label_create(item);
        lv_label_set_text(nav_icons[i], nav_sym[i]);
        lv_obj_set_style_text_font(nav_icons[i], &ui_font, 0);
        lv_obj_set_style_text_color(nav_icons[i], CLR_TEXT3, 0);

        nav_labels[i] = lv_label_create(item);
        lv_label_set_text(nav_labels[i], nav_name[i]);
        lv_obj_set_style_text_font(nav_labels[i], &ui_font, 0);
        lv_obj_set_style_text_color(nav_labels[i], CLR_TEXT3, 0);
    }

    /* 告警红点 */
    alarm_dot = lv_obj_create(bar);
    lv_obj_set_size(alarm_dot, 8, 8);
    lv_obj_set_style_bg_color(alarm_dot, CLR_ERROR, 0);
    lv_obj_set_style_radius(alarm_dot, 4, 0);
    lv_obj_set_style_border_width(alarm_dot, 0, 0);
    lv_obj_add_flag(alarm_dot, LV_OBJ_FLAG_HIDDEN);
}

/* ═══════════════════════════════════════════════
 *  状态栏
 * ═══════════════════════════════════════════════ */
static void create_status_bar(lv_obj_t *parent) {
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_set_size(bar, SCREEN_W, 40);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_hor(bar, 16, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, LV_SYMBOL_EYE_OPEN " \xe6\x81\x92\xe6\xb8\xa9\xe6\x81\x92\xe5\x8e\x8b\xe7\x9b\x91\xe6\x8e\xa7\xe7\xbb\x88\xe7\xab\xaf");
    lv_obj_set_style_text_font(title, &ui_font, 0);
    lv_obj_set_style_text_color(title, CLR_TEXT, 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *conn = lv_label_create(bar);
    lv_label_set_text(conn, LV_SYMBOL_WIFI " CAN");
    lv_obj_set_style_text_font(conn, &ui_font, 0);
    lv_obj_set_style_text_color(conn, CLR_SUCCESS, 0);
    lv_obj_align(conn, LV_ALIGN_RIGHT_MID, -220, 0);

    /* WiFi 信号强度指示 */
    sb_wifi = lv_label_create(bar);
    lv_label_set_text(sb_wifi, LV_SYMBOL_WIFI " --");
    lv_obj_set_style_text_font(sb_wifi, &ui_font, 0);
    lv_obj_set_style_text_color(sb_wifi, CLR_TEXT3, 0);
    lv_obj_align(sb_wifi, LV_ALIGN_RIGHT_MID, -160, 0);

    sb_alarm = lv_label_create(bar);
    lv_label_set_text(sb_alarm, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_font(sb_alarm, &ui_font, 0);
    lv_obj_set_style_text_color(sb_alarm, CLR_ERROR, 0);
    lv_obj_align(sb_alarm, LV_ALIGN_RIGHT_MID, -110, 0);
    lv_obj_add_flag(sb_alarm, LV_OBJ_FLAG_HIDDEN);

    sb_time = lv_label_create(bar);
    lv_label_set_text(sb_time, "00:00:00");
    lv_obj_set_style_text_font(sb_time, &ui_font, 0);
    lv_obj_set_style_text_color(sb_time, CLR_TEXT2, 0);
    lv_obj_align(sb_time, LV_ALIGN_RIGHT_MID, 0, 0);
}

/* 更新状态栏时间 + WiFi 信号 */
static bool ntp_synced = false;
static void update_status_bar() {
    /* WiFi 信号强度 */
    if (sb_wifi) {
        if (WiFi.status() == WL_CONNECTED) {
            g_app.wifi_connected = true;
            g_app.wifi_rssi = WiFi.RSSI();
            char wbuf[20];
            snprintf(wbuf, sizeof(wbuf), LV_SYMBOL_WIFI " %d", g_app.wifi_rssi);
            lv_label_set_text(sb_wifi, wbuf);
            lv_obj_set_style_text_color(sb_wifi, CLR_SUCCESS, 0);
            /* 首次连接时同步 NTP */
            if (!ntp_synced) {
                configTime(8 * 3600, 0, "ntp.aliyun.com", "pool.ntp.org");
                ntp_synced = true;
                Serial.println("[NTP] Time synced via WiFi");
            }
        } else if (g_app.wifi_enabled) {
            lv_label_set_text(sb_wifi, LV_SYMBOL_WIFI " ..");
            lv_obj_set_style_text_color(sb_wifi, CLR_WARNING, 0);
        } else {
            lv_label_set_text(sb_wifi, LV_SYMBOL_WIFI " --");
            lv_obj_set_style_text_color(sb_wifi, CLR_TEXT3, 0);
        }
    }

    /* 时间显示 */
    char buf[16];
    if (ntp_synced && WiFi.status() == WL_CONNECTED) {
        struct tm t;
        if (getLocalTime(&t, 100)) {
            snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
        } else {
            unsigned long sec = millis() / 1000;
            snprintf(buf, sizeof(buf), "%02d:%02d:%02d", (sec/3600)%24, (sec/60)%60, sec%60);
        }
    } else {
        unsigned long sec = millis() / 1000;
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d", (sec/3600)%24, (sec/60)%60, sec%60);
    }
    lv_label_set_text(sb_time, buf);
    if (g_app.alarm_active) {
        lv_obj_clear_flag(sb_alarm, LV_OBJ_FLAG_HIDDEN);
        if (alarm_dot) lv_obj_clear_flag(alarm_dot, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(sb_alarm, LV_OBJ_FLAG_HIDDEN);
        if (alarm_dot) lv_obj_add_flag(alarm_dot, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ═══════════════════════════════════════════════
 *  趋势箭头
 * ═══════════════════════════════════════════════ */
static const char *trend_sym(float t) {
    if (t > 0.5f)  return LV_SYMBOL_UP;
    if (t < -0.5f) return LV_SYMBOL_DOWN;
    return LV_SYMBOL_MINUS;
}
static lv_color_t trend_clr(float t) {
    if (t > 0.5f)  return CLR_ERROR;
    if (t < -0.5f) return CLR_INFO;
    return CLR_TEXT3;
}

/* 传感器图表卡片 (多参模式) */
static lv_obj_t *mk_chart_card(lv_obj_t *p, const char *icon, const char *name,
    lv_color_t accent, lv_obj_t **out_val, lv_obj_t **out_tr,
    lv_obj_t **out_chart, lv_chart_series_t **out_series, lv_obj_t **out_val_lbl,
    int16_t y_min, int16_t y_max)
{
    lv_obj_t *card = lv_obj_create(p);
    lv_obj_set_size(card, 490, 220);
    lv_obj_set_style_bg_color(card, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, RADIUS_LG, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部色条 */
    lv_obj_t *bar = lv_obj_create(card);
    lv_obj_set_size(bar, 490, 4);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, -12, -12);
    lv_obj_set_style_bg_color(bar, accent, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_border_width(bar, 0, 0);

    /* 图标 + 名称 + 当前值 */
    lv_obj_t *hdr = lv_obj_create(card);
    lv_obj_set_size(hdr, LV_PCT(100), 30);
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic = lv_label_create(hdr);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_color(ic, accent, 0);
    lv_obj_set_style_text_font(ic, &ui_font, 0);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *nm = lv_label_create(hdr);
    lv_label_set_text(nm, name);
    lv_obj_set_style_text_color(nm, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(nm, &ui_font, 0);
    lv_obj_align(nm, LV_ALIGN_LEFT_MID, 22, 0);

    *out_val_lbl = lv_label_create(hdr);
    lv_label_set_text(*out_val_lbl, "--");
    lv_obj_set_style_text_color(*out_val_lbl, accent, 0);
    lv_obj_set_style_text_font(*out_val_lbl, &ui_font, 0);
    lv_obj_align(*out_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 趋势箭头 */
    *out_tr = lv_label_create(hdr);
    lv_label_set_text(*out_tr, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_color(*out_tr, CLR_TEXT3, 0);
    lv_obj_set_style_text_font(*out_tr, &ui_font, 0);
    lv_obj_align(*out_tr, LV_ALIGN_RIGHT_MID, -60, 0);

    /* 迷你图表 */
    *out_chart = lv_chart_create(card);
    lv_obj_set_size(*out_chart, LV_PCT(100), 140);
    lv_obj_align(*out_chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_chart_set_type(*out_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(*out_chart, 60);
    lv_chart_set_range(*out_chart, LV_CHART_AXIS_PRIMARY_Y, y_min, y_max);
    lv_chart_set_div_line_count(*out_chart, 3, 6);
    lv_chart_set_update_mode(*out_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_radius(*out_chart, RADIUS_SM, 0);
    lv_obj_set_style_border_width(*out_chart, 1, 0);
    lv_obj_set_style_border_color(*out_chart, CLR_BORDER, 0);

    *out_series = lv_chart_add_series(*out_chart, accent, LV_CHART_AXIS_PRIMARY_Y);

    return card;
}

/* 控制指示灯 */
static lv_obj_t *mk_ctrl_item(lv_obj_t *p, const char *name, lv_obj_t **dot) {
    lv_obj_t *item = lv_obj_create(p);
    lv_obj_set_size(item, 180, 36);
    lv_obj_set_style_bg_opa(item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(item, 0, 0);
    lv_obj_set_style_pad_all(item, 0, 0);
    lv_obj_clear_flag(item, LV_OBJ_FLAG_SCROLLABLE);

    *dot = lv_obj_create(item);
    lv_obj_set_size(*dot, 12, 12);
    lv_obj_set_style_bg_color(*dot, CLR_TEXT3, 0);
    lv_obj_set_style_radius(*dot, 6, 0);
    lv_obj_set_style_border_width(*dot, 0, 0);
    lv_obj_align(*dot, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *lbl = lv_label_create(item);
    lv_label_set_text(lbl, name);
    lv_obj_set_style_text_color(lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(lbl, &ui_font, 0);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 20, 0);
    return item;
}

/* ═══════════════════════════════════════════════
 *  模式切换按钮回调
 * ═══════════════════════════════════════════════ */
static void mode_btn_click(lv_event_t *e) {
    user_activity();
    if (g_app.dash_mode == DASH_MULTI) {
        g_app.dash_mode = DASH_SINGLE_TEMP;
    } else {
        int m = (int)g_app.dash_mode + 1;
        if (m > DASH_SINGLE_ACCEL) m = 0;
        g_app.dash_mode = (dash_mode_t)m;
    }
    if (g_app.dash_mode == DASH_MULTI) {
        lv_obj_clear_flag(multi_cont, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(single_cont, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(mode_btn_lbl, LV_SYMBOL_LIST);
    } else {
        lv_obj_add_flag(multi_cont, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(single_cont, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(mode_btn_lbl, LV_SYMBOL_IMAGE);
    }
}

/* ═══════════════════════════════════════════════
 *  主页 — 2/3 四宫格实时数值 + 1/3 开锁按钮
 * ═══════════════════════════════════════════════ */
/* 四宫格数值标签 */
static lv_obj_t *home_val_lbl[4] = {};    /* 温度/湿度/压力/加速度 数值 */
static lv_obj_t *home_tr_lbl[4]  = {};    /* 趋势箭头 */

/* 开锁按钮及其标签 */
static lv_obj_t *home_box_btn    = NULL;
static lv_obj_t *home_box_btn_lbl = NULL;
static lv_obj_t *home_box_status = NULL;  /* "已锁定"/"已解锁" 状态文字 */

/* 底部设备状态 */
static lv_obj_t *home_ac_lbl     = NULL;  /* 空调状态 */
static lv_obj_t *home_ac_dot     = NULL;  /* 空调状态圆点 */
static lv_obj_t *home_valve_lbl  = NULL;  /* 电磁阀状态 */
static lv_obj_t *home_valve_dot  = NULL;  /* 电磁阀状态圆点 */
static lv_obj_t *home_led_sw     = NULL;  /* LED 开关 */
static lv_obj_t *home_bat_lbl    = NULL;  /* 电池电量 */

/* 开锁按钮回调 */
static void box_btn_click(lv_event_t *e) {
    user_activity();
    switch (g_app.box_state) {
        case BOX_LOCKED:
            g_app.box_state = BOX_UNLOCKING;
            break;
        case BOX_UNLOCKED:
            g_app.box_state = BOX_LOCKING;
            break;
        default:
            break;  /* 解锁中/锁定中时按钮不可操作 */
    }
}

/* LED 开关回调 */
static void led_sw_click(lv_event_t *e) {
    user_activity();
    g_app.led_on = !g_app.led_on;
}

/* 创建单个数值卡片 */
static lv_obj_t *mk_val_card(lv_obj_t *p, const char *icon, const char *name,
    lv_color_t accent, lv_color_t bg_clr, const char *unit,
    lv_obj_t **out_val, lv_obj_t **out_tr)
{
    lv_obj_t *card = lv_obj_create(p);
    lv_obj_set_size(card, 490, 168);
    lv_obj_set_style_bg_color(card, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, RADIUS_LG, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶部色条 */
    lv_obj_t *bar = lv_obj_create(card);
    lv_obj_set_size(bar, 490, 4);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, -12, -12);
    lv_obj_set_style_bg_color(bar, accent, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_border_width(bar, 0, 0);

    /* 图标 + 名称 (左上角，紧凑) */
    lv_obj_t *nm = lv_label_create(card);
    lv_label_set_text(nm, icon);
    lv_obj_set_style_text_color(nm, accent, 0);
    lv_obj_set_style_text_font(nm, &ui_font, 0);
    lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *name_lbl = lv_label_create(card);
    lv_label_set_text(name_lbl, name);
    lv_obj_set_style_text_color(name_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(name_lbl, &ui_font, 0);
    lv_obj_align(name_lbl, LV_ALIGN_TOP_LEFT, 24, 0);

    /* 大数值 — 居中显示 */
    *out_val = lv_label_create(card);
    lv_label_set_text(*out_val, "--");
    lv_obj_set_style_text_color(*out_val, CLR_TEXT, 0);
    lv_obj_set_style_text_font(*out_val, &ui_font_huge, 0);
    lv_obj_align(*out_val, LV_ALIGN_CENTER, 0, 8);

    /* 趋势箭头 (数值左侧) */
    *out_tr = lv_label_create(card);
    lv_label_set_text(*out_tr, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_color(*out_tr, CLR_TEXT3, 0);
    lv_obj_set_style_text_font(*out_tr, &ui_font, 0);
    lv_obj_align(*out_tr, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    /* 单位 (右下角) */
    lv_obj_t *u = lv_label_create(card);
    lv_label_set_text(u, unit);
    lv_obj_set_style_text_color(u, CLR_TEXT3, 0);
    lv_obj_set_style_text_font(u, &ui_font, 0);
    lv_obj_align(u, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    return card;
}

static void create_home() {
    scr[NAV_HOME] = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr[NAV_HOME], CLR_BG, 0);
    lv_obj_set_style_bg_opa(scr[NAV_HOME], LV_OPA_COVER, 0);

    create_status_bar(scr[NAV_HOME]);

    /* ── 主内容区域 ── */
    lv_obj_t *body = lv_obj_create(scr[NAV_HOME]);
    lv_obj_set_size(body, SCREEN_W, SCREEN_H - STATUS_H - NAV_H);
    lv_obj_align(body, LV_ALIGN_TOP_MID, 0, STATUS_H);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body, 0, 0);
    lv_obj_set_style_pad_all(body, 12, 0);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, 10, 0);

    /* ═══ 上部 2/3：四宫格 ═══ */
    lv_obj_t *grid = lv_obj_create(body);
    lv_obj_set_size(grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(grid, 10, 0);
    lv_obj_set_style_pad_row(grid, 10, 0);

    /* 温度卡片 — 红橙色 */
    mk_val_card(grid, LV_SYMBOL_WARNING, "\xe6\xb8\xa9\xe5\xba\xa6",
        CLR_TEMP, CLR_TEMP_BG, "\xc2\xb0""C",
        &home_val_lbl[0], &home_tr_lbl[0]);

    /* 湿度卡片 — 蓝色 */
    mk_val_card(grid, LV_SYMBOL_TINT, "\xe6\xb9\xbf\xe5\xba\xa6",
        CLR_HUMI, CLR_HUMI_BG, "%RH",
        &home_val_lbl[1], &home_tr_lbl[1]);

    /* 压力卡片 — 紫色 */
    mk_val_card(grid, LV_SYMBOL_CHARGE, "\xe5\x8e\x8b\xe5\x8a\x9b",
        CLR_PRESS, CLR_PRESS_BG, "Pa",
        &home_val_lbl[2], &home_tr_lbl[2]);

    /* 加速度卡片 — 绿色 */
    mk_val_card(grid, LV_SYMBOL_REFRESH, "\xe5\x8a\xa0\xe9\x80\x9f\xe5\xba\xa6",
        CLR_ACCEL, CLR_ACCEL_BG, "m/s\xc2\xb2",
        &home_val_lbl[3], &home_tr_lbl[3]);

    /* ═══ 下部 1/3：开锁按钮 + 设备状态 ═══ */
    lv_obj_t *bottom = lv_obj_create(body);
    lv_obj_set_size(bottom, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bottom, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bottom, 0, 0);
    lv_obj_set_style_pad_all(bottom, 0, 0);
    lv_obj_clear_flag(bottom, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(bottom, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(bottom, 10, 0);

    /* 状态文字 "已锁定" */
    home_box_status = lv_label_create(bottom);
    lv_label_set_text(home_box_status, "\xe5\xb7\xb2\xe9\x94\x81\xe5\xae\x9a");
    lv_obj_set_style_text_color(home_box_status, CLR_SUCCESS, 0);
    lv_obj_set_style_text_font(home_box_status, &ui_font, 0);

    /* 开锁按钮 — 大长方形圆角按钮 */
    home_box_btn = lv_btn_create(bottom);
    lv_obj_set_size(home_box_btn, 320, 56);
    lv_obj_set_style_bg_color(home_box_btn, CLR_SUCCESS, 0);
    lv_obj_set_style_radius(home_box_btn, RADIUS_LG, 0);
    lv_obj_set_style_shadow_width(home_box_btn, 0, 0);
    lv_obj_set_style_border_width(home_box_btn, 0, 0);
    lv_obj_add_event_cb(home_box_btn, box_btn_click, LV_EVENT_CLICKED, NULL);

    home_box_btn_lbl = lv_label_create(home_box_btn);
    lv_label_set_text(home_box_btn_lbl, "\xe5\xbc\x80\xe7\xae\xb1");
    lv_obj_set_style_text_color(home_box_btn_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(home_box_btn_lbl, &ui_font, 0);
    lv_obj_center(home_box_btn_lbl);

    /* ── 设备状态行：空调 | 电磁阀 | LED ── */
    lv_obj_t *dev_row = lv_obj_create(bottom);
    lv_obj_set_size(dev_row, LV_PCT(100), 44);
    lv_obj_set_style_bg_color(dev_row, CLR_CARD, 0);
    lv_obj_set_style_radius(dev_row, RADIUS_MD, 0);
    lv_obj_set_style_shadow_width(dev_row, 0, 0);
    lv_obj_set_style_border_width(dev_row, 0, 0);
    lv_obj_set_style_pad_all(dev_row, 0, 0);
    lv_obj_clear_flag(dev_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(dev_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dev_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 空调状态 */
    lv_obj_t *ac_item = lv_obj_create(dev_row);
    lv_obj_set_size(ac_item, LV_PCT(24), 44);
    lv_obj_set_style_bg_opa(ac_item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ac_item, 0, 0);
    lv_obj_set_style_pad_all(ac_item, 0, 0);
    lv_obj_clear_flag(ac_item, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(ac_item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ac_item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ac_item, 6, 0);

    lv_obj_t *ac_dot = lv_obj_create(ac_item);
    lv_obj_set_size(ac_dot, 10, 10);
    lv_obj_set_style_radius(ac_dot, 5, 0);
    lv_obj_set_style_bg_color(ac_dot, CLR_TEXT3, 0);
    lv_obj_set_style_border_width(ac_dot, 0, 0);
    home_ac_dot = ac_dot;
    home_ac_lbl = lv_label_create(ac_item);
    lv_label_set_text(home_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\x85\xb3\xe9\x97\xad");
    lv_obj_set_style_text_color(home_ac_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(home_ac_lbl, &ui_font, 0);

    /* 电磁阀状态 */
    lv_obj_t *valve_item = lv_obj_create(dev_row);
    lv_obj_set_size(valve_item, LV_PCT(24), 44);
    lv_obj_set_style_bg_opa(valve_item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(valve_item, 0, 0);
    lv_obj_set_style_pad_all(valve_item, 0, 0);
    lv_obj_clear_flag(valve_item, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(valve_item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(valve_item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(valve_item, 6, 0);

    lv_obj_t *valve_dot = lv_obj_create(valve_item);
    lv_obj_set_size(valve_dot, 10, 10);
    lv_obj_set_style_radius(valve_dot, 5, 0);
    lv_obj_set_style_bg_color(valve_dot, CLR_TEXT3, 0);
    lv_obj_set_style_border_width(valve_dot, 0, 0);
    home_valve_dot = valve_dot;

    home_valve_lbl = lv_label_create(valve_item);
    lv_label_set_text(home_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe5\x85\xb3\xe9\x97\xad");
    lv_obj_set_style_text_color(home_valve_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(home_valve_lbl, &ui_font, 0);

    /* LED 快捷开关 */
    lv_obj_t *led_item = lv_obj_create(dev_row);
    lv_obj_set_size(led_item, LV_PCT(24), 44);
    lv_obj_set_style_bg_opa(led_item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(led_item, 0, 0);
    lv_obj_set_style_pad_all(led_item, 0, 0);
    lv_obj_clear_flag(led_item, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(led_item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(led_item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(led_item, 6, 0);

    lv_obj_t *led_lbl = lv_label_create(led_item);
    lv_label_set_text(led_lbl, "LED");
    lv_obj_set_style_text_color(led_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(led_lbl, &ui_font, 0);

    home_led_sw = lv_switch_create(led_item);
    lv_obj_set_size(home_led_sw, 44, 24);
    lv_obj_set_style_bg_color(home_led_sw, CLR_BORDER, 0);
    lv_obj_set_style_bg_color(home_led_sw, CLR_PRIMARY,
        (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
    if (g_app.led_on) lv_obj_add_state(home_led_sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(home_led_sw, led_sw_click, LV_EVENT_CLICKED, NULL);

    /* 电池电量 */
    lv_obj_t *bat_item = lv_obj_create(dev_row);
    lv_obj_set_size(bat_item, LV_PCT(24), 44);
    lv_obj_set_style_bg_opa(bat_item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bat_item, 0, 0);
    lv_obj_set_style_pad_all(bat_item, 0, 0);
    lv_obj_clear_flag(bat_item, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(bat_item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bat_item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bat_item, 6, 0);

    lv_obj_t *bat_ic = lv_label_create(bat_item);
    lv_label_set_text(bat_ic, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_color(bat_ic, CLR_SUCCESS, 0);
    lv_obj_set_style_text_font(bat_ic, &ui_font, 0);

    home_bat_lbl = lv_label_create(bat_item);
    lv_label_set_text(home_bat_lbl, "85%");
    lv_obj_set_style_text_color(home_bat_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(home_bat_lbl, &ui_font, 0);

    create_nav_bar(scr[NAV_HOME]);
}

static void update_home() {
    if (!home_val_lbl[0]) return;
    static uint32_t last_home_ms = 0;
    if (millis() - last_home_ms < 500) return;
    last_home_ms = millis();

    /* ── 四宫格数值 ── */
    float vals[]  = { g_app.temperature, g_app.humidity, g_app.pressure, g_app.acceleration };
    float trends[] = { g_app.temp_trend, g_app.humi_trend, g_app.press_trend, g_app.accel_trend };
    const char *fmts[] = { "%.1f", "%.1f", "%.0f", "%.2f" };

    for (int i = 0; i < 4; i++) {
        char buf[16];
        snprintf(buf, sizeof(buf), fmts[i], vals[i]);
        lv_label_set_text(home_val_lbl[i], buf);

        /* 趋势箭头 */
        lv_label_set_text(home_tr_lbl[i], trend_sym(trends[i]));
        lv_obj_set_style_text_color(home_tr_lbl[i], trend_clr(trends[i]), 0);
    }

    /* ── 开锁按钮状态 ── */
    switch (g_app.box_state) {
        case BOX_LOCKED:
            lv_label_set_text(home_box_btn_lbl, "\xe5\xbc\x80\xe7\xae\xb1");
            lv_obj_set_style_bg_color(home_box_btn, CLR_SUCCESS, 0);
            lv_obj_clear_state(home_box_btn, LV_STATE_DISABLED);
            lv_obj_set_style_bg_opa(home_box_btn, LV_OPA_COVER, 0);
            lv_label_set_text(home_box_status, "\xe5\xb7\xb2\xe9\x94\x81\xe5\xae\x9a");
            lv_obj_set_style_text_color(home_box_status, CLR_SUCCESS, 0);
            break;
        case BOX_UNLOCKING:
            lv_label_set_text(home_box_btn_lbl, "\xe8\xa7\xa3\xe9\x94\x81\xe4\xb8\xad...");
            lv_obj_set_style_bg_color(home_box_btn, CLR_WARNING, 0);
            lv_obj_add_state(home_box_btn, LV_STATE_DISABLED);
            lv_label_set_text(home_box_status, "\xe6\xad\xa3\xe5\x9c\xa8\xe8\xa7\xa3\xe9\x94\x81");
            lv_obj_set_style_text_color(home_box_status, CLR_WARNING, 0);
            break;
        case BOX_UNLOCKED:
            lv_label_set_text(home_box_btn_lbl, "\xe9\x94\x81\xe5\xae\x9a");
            lv_obj_set_style_bg_color(home_box_btn, CLR_PRIMARY, 0);
            lv_obj_clear_state(home_box_btn, LV_STATE_DISABLED);
            lv_obj_set_style_bg_opa(home_box_btn, LV_OPA_COVER, 0);
            lv_label_set_text(home_box_status, "\xe5\xb7\xb2\xe8\xa7\xa3\xe9\x94\x81");
            lv_obj_set_style_text_color(home_box_status, CLR_PRIMARY, 0);
            break;
        case BOX_LOCKING:
            lv_label_set_text(home_box_btn_lbl, "\xe9\x94\x81\xe5\xae\x9a\xe4\xb8\xad...");
            lv_obj_set_style_bg_color(home_box_btn, CLR_WARNING, 0);
            lv_obj_add_state(home_box_btn, LV_STATE_DISABLED);
            lv_label_set_text(home_box_status, "\xe6\xad\xa3\xe5\x9c\xa8\xe9\x94\x81\xe5\xae\x9a");
            lv_obj_set_style_text_color(home_box_status, CLR_WARNING, 0);
            break;
    }

    /* ── 设备状态 ── */
    /* 空调 — 制冷/制热/待机 */
    if (home_ac_lbl) {
        switch (g_app.ac_mode) {
            case AC_COOLING:
                lv_label_set_text(home_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\x88\xb6\xe5\x86\xb7");
                lv_obj_set_style_text_color(home_ac_lbl, CLR_INFO, 0);
                if (home_ac_dot) lv_obj_set_style_bg_color(home_ac_dot, CLR_INFO, 0);
                break;
            case AC_HEATING:
                lv_label_set_text(home_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\x88\xb6\xe7\x83\xad");
                lv_obj_set_style_text_color(home_ac_lbl, CLR_ERROR, 0);
                if (home_ac_dot) lv_obj_set_style_bg_color(home_ac_dot, CLR_ERROR, 0);
                break;
            default:
                lv_label_set_text(home_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\xbe\x85\xe6\x9c\xba");
                lv_obj_set_style_text_color(home_ac_lbl, CLR_TEXT3, 0);
                if (home_ac_dot) lv_obj_set_style_bg_color(home_ac_dot, CLR_TEXT3, 0);
                break;
        }
    }

    /* 电磁阀 — 充压/泄压/关闭 */
    if (home_valve_lbl) {
        switch (g_app.valve_state) {
            case VALVE_ALL_CLOSED:
                lv_label_set_text(home_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe5\x85\xb3\xe9\x97\xad");
                lv_obj_set_style_text_color(home_valve_lbl, CLR_TEXT3, 0);
                if (home_valve_dot) lv_obj_set_style_bg_color(home_valve_dot, CLR_TEXT3, 0);
                break;
            case VALVE_CHARGING:
                lv_label_set_text(home_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe5\x85\x85\xe5\x8e\x8b");
                lv_obj_set_style_text_color(home_valve_lbl, CLR_SUCCESS, 0);
                if (home_valve_dot) lv_obj_set_style_bg_color(home_valve_dot, CLR_SUCCESS, 0);
                break;
            case VALVE_RELEASING:
                lv_label_set_text(home_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe6\xb3\x84\xe5\x8e\x8b");
                lv_obj_set_style_text_color(home_valve_lbl, CLR_WARNING, 0);
                if (home_valve_dot) lv_obj_set_style_bg_color(home_valve_dot, CLR_WARNING, 0);
                break;
        }
    }

    /* LED 开关 */
    if (home_led_sw) {
        if (g_app.led_on)
            lv_obj_add_state(home_led_sw, LV_STATE_CHECKED);
        else
            lv_obj_clear_state(home_led_sw, LV_STATE_CHECKED);
    }

    /* 电池电量 */
    if (home_bat_lbl) {
        char bat_buf[8];
        snprintf(bat_buf, sizeof(bat_buf), "%d%%", g_app.battery_pct);
        lv_label_set_text(home_bat_lbl, bat_buf);
        lv_obj_set_style_text_color(home_bat_lbl,
            g_app.battery_pct > 50 ? CLR_SUCCESS :
            g_app.battery_pct > 20 ? CLR_WARNING : CLR_ERROR, 0);
    }
}

/* ═══════════════════════════════════════════════
 *  创建仪表盘
 * ═══════════════════════════════════════════════ */
static void create_dashboard() {
    scr[NAV_DASHBOARD] = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr[NAV_DASHBOARD], CLR_BG, 0);
    lv_obj_set_style_bg_opa(scr[NAV_DASHBOARD], LV_OPA_COVER, 0);

    create_status_bar(scr[NAV_DASHBOARD]);

    /* ── 多参视图 ── */
    multi_cont = lv_obj_create(scr[NAV_DASHBOARD]);
    lv_obj_set_size(multi_cont, SCREEN_W, SCREEN_H - 40 - NAV_H);
    lv_obj_align(multi_cont, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_style_bg_opa(multi_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(multi_cont, 0, 0);
    lv_obj_set_style_pad_all(multi_cont, 12, 0);
    lv_obj_clear_flag(multi_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(multi_cont, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(multi_cont, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    mk_chart_card(multi_cont, LV_SYMBOL_WARNING, "\xe6\xb8\xa9\xe5\xba\xa6", CLR_TEMP, &val_temp, &tr_temp, &mini_chart[0], &mini_series[0], &mini_val_lbl[0], -30, 55);
    mk_chart_card(multi_cont, LV_SYMBOL_TINT, "\xe6\xb9\xbf\xe5\xba\xa6", CLR_HUMI, &val_humi, &tr_humi, &mini_chart[1], &mini_series[1], &mini_val_lbl[1], 0, 100);
    mk_chart_card(multi_cont, LV_SYMBOL_CHARGE, "\xe5\x8e\x8b\xe5\x8a\x9b", CLR_PRESS, &val_press, &tr_press, &mini_chart[2], &mini_series[2], &mini_val_lbl[2], -1000, 3000);
    mk_chart_card(multi_cont, LV_SYMBOL_REFRESH, "\xe5\x8a\xa0\xe9\x80\x9f\xe5\xba\xa6", CLR_ACCEL, &val_accel, &tr_accel, &mini_chart[3], &mini_series[3], &mini_val_lbl[3], 0, 10);

    /* 控制状态行 */
    lv_obj_t *ctrl_row = lv_obj_create(multi_cont);
    lv_obj_set_size(ctrl_row, 990, 44);
    lv_obj_set_style_bg_color(ctrl_row, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(ctrl_row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ctrl_row, RADIUS_MD, 0);
    lv_obj_set_style_border_width(ctrl_row, 0, 0);
    lv_obj_set_style_pad_hor(ctrl_row, 16, 0);
    lv_obj_clear_flag(ctrl_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(ctrl_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctrl_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* 空调状态 — 文字+圆点 */
    lv_obj_t *ac_item = lv_obj_create(ctrl_row);
    lv_obj_set_size(ac_item, 200, 36);
    lv_obj_set_style_bg_opa(ac_item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ac_item, 0, 0);
    lv_obj_set_style_pad_all(ac_item, 0, 0);
    lv_obj_clear_flag(ac_item, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(ac_item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ac_item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ac_item, 6, 0);

    dash_ac_dot = lv_obj_create(ac_item);
    lv_obj_set_size(dash_ac_dot, 12, 12);
    lv_obj_set_style_bg_color(dash_ac_dot, CLR_TEXT3, 0);
    lv_obj_set_style_radius(dash_ac_dot, 6, 0);
    lv_obj_set_style_border_width(dash_ac_dot, 0, 0);

    dash_ac_lbl = lv_label_create(ac_item);
    lv_label_set_text(dash_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\xbe\x85\xe6\x9c\xba");
    lv_obj_set_style_text_color(dash_ac_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(dash_ac_lbl, &ui_font, 0);

    /* 电磁阀状态 — 文字+圆点 */
    lv_obj_t *valve_item = lv_obj_create(ctrl_row);
    lv_obj_set_size(valve_item, 200, 36);
    lv_obj_set_style_bg_opa(valve_item, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(valve_item, 0, 0);
    lv_obj_set_style_pad_all(valve_item, 0, 0);
    lv_obj_clear_flag(valve_item, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(valve_item, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(valve_item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(valve_item, 6, 0);

    dash_valve_dot = lv_obj_create(valve_item);
    lv_obj_set_size(dash_valve_dot, 12, 12);
    lv_obj_set_style_bg_color(dash_valve_dot, CLR_TEXT3, 0);
    lv_obj_set_style_radius(dash_valve_dot, 6, 0);
    lv_obj_set_style_border_width(dash_valve_dot, 0, 0);

    dash_valve_lbl = lv_label_create(valve_item);
    lv_label_set_text(dash_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe5\x85\xb3\xe9\x97\xad");
    lv_obj_set_style_text_color(dash_valve_lbl, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(dash_valve_lbl, &ui_font, 0);

    /* 设定值 */
    lv_obj_t *sp = lv_label_create(multi_cont);
    set_label_fmt(sp, "\xe8\xae\xbe\xe5\xae\x9a: \xe6\xb8\xa9\xe5\xba\xa6 %.1fC | \xe5\x8e\x8b\xe5\x8a\x9b %.0f Pa",
                          g_app.temp_setpoint, g_app.press_setpoint);
    lv_obj_set_style_text_color(sp, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(sp, &ui_font, 0);

    /* ── 单参视图 (隐藏) ── */
    single_cont = lv_obj_create(scr[NAV_DASHBOARD]);
    lv_obj_set_size(single_cont, SCREEN_W, SCREEN_H - 40 - NAV_H);
    lv_obj_align(single_cont, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_style_bg_opa(single_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(single_cont, 0, 0);
    lv_obj_set_style_pad_all(single_cont, 8, 0);
    lv_obj_clear_flag(single_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(single_cont, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_flex_flow(single_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(single_cont, 6, 0);

    /* 顶部信息栏: 参数名 + 当前值 + 趋势 */
    lv_obj_t *top_bar = lv_obj_create(single_cont);
    lv_obj_set_size(top_bar, LV_PCT(100), 48);
    lv_obj_set_style_bg_color(top_bar, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(top_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(top_bar, RADIUS_MD, 0);
    lv_obj_set_style_border_width(top_bar, 0, 0);
    lv_obj_set_style_pad_hor(top_bar, 16, 0);
    lv_obj_clear_flag(top_bar, LV_OBJ_FLAG_SCROLLABLE);

    sv_label = lv_label_create(top_bar);
    lv_label_set_text(sv_label, "\xe6\xb8\xa9\xe5\xba\xa6");
    lv_obj_set_style_text_color(sv_label, CLR_TEMP, 0);
    lv_obj_set_style_text_font(sv_label, &ui_font, 0);
    lv_obj_align(sv_label, LV_ALIGN_LEFT_MID, 0, 0);

    sv_value = lv_label_create(top_bar);
    lv_label_set_text(sv_value, "22.0");
    lv_obj_set_style_text_color(sv_value, CLR_TEXT, 0);
    lv_obj_set_style_text_font(sv_value, &ui_font, 0);
    lv_obj_align(sv_value, LV_ALIGN_LEFT_MID, 60, 0);

    sv_unit = lv_label_create(top_bar);
    lv_label_set_text(sv_unit, "C");
    lv_obj_set_style_text_color(sv_unit, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(sv_unit, &ui_font, 0);
    lv_obj_align(sv_unit, LV_ALIGN_LEFT_MID, 140, 0);

    sv_trend = lv_label_create(top_bar);
    lv_label_set_text(sv_trend, LV_SYMBOL_MINUS " \xe7\xa8\xb3\xe5\xae\x9a");
    lv_obj_set_style_text_color(sv_trend, CLR_TEXT2, 0);
    lv_obj_set_style_text_font(sv_trend, &ui_font, 0);
    lv_obj_align(sv_trend, LV_ALIGN_LEFT_MID, 180, 0);

    sv_min = lv_label_create(top_bar);
    lv_label_set_text(sv_min, "\xe4\xb8\x8b\xe9\x99\x90: --");
    lv_obj_set_style_text_color(sv_min, CLR_INFO, 0);
    lv_obj_set_style_text_font(sv_min, &ui_font, 0);
    lv_obj_align(sv_min, LV_ALIGN_RIGHT_MID, -120, 0);

    sv_max = lv_label_create(top_bar);
    lv_label_set_text(sv_max, "\xe4\xb8\x8a\xe9\x99\x90: --");
    lv_obj_set_style_text_color(sv_max, CLR_ERROR, 0);
    lv_obj_set_style_text_font(sv_max, &ui_font, 0);
    lv_obj_align(sv_max, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 全屏图表 */
    sv_chart = lv_chart_create(single_cont);
    lv_obj_set_size(sv_chart, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(sv_chart, 1);
    lv_chart_set_type(sv_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(sv_chart, 60);
    lv_chart_set_range(sv_chart, LV_CHART_AXIS_PRIMARY_Y, -30, 55);
    lv_chart_set_div_line_count(sv_chart, 5, 10);
    lv_chart_set_update_mode(sv_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_radius(sv_chart, RADIUS_SM, 0);
    lv_obj_set_style_border_width(sv_chart, 1, 0);
    lv_obj_set_style_border_color(sv_chart, CLR_BORDER, 0);
    sv_series = lv_chart_add_series(sv_chart, CLR_TEMP, LV_CHART_AXIS_PRIMARY_Y);

    /* 模式切换 FAB */
    lv_obj_t *fab = lv_btn_create(scr[NAV_DASHBOARD]);
    lv_obj_set_size(fab, 50, 50);
    lv_obj_set_style_bg_color(fab, CLR_PRIMARY, 0);
    lv_obj_set_style_radius(fab, 25, 0);
    lv_obj_set_style_shadow_width(fab, 0, 0);
    lv_obj_set_style_border_width(fab, 0, 0);
    lv_obj_align(fab, LV_ALIGN_BOTTOM_RIGHT, -20, -(NAV_H + 16));
    lv_obj_add_event_cb(fab, mode_btn_click, LV_EVENT_CLICKED, NULL);
    mode_btn_lbl = lv_label_create(fab);
    lv_label_set_text(mode_btn_lbl, LV_SYMBOL_LIST);
    lv_obj_set_style_text_color(mode_btn_lbl, CLR_CARD, 0);
    lv_obj_set_style_text_font(mode_btn_lbl, &ui_font, 0);
    lv_obj_center(mode_btn_lbl);

    create_nav_bar(scr[NAV_DASHBOARD]);
}

/* ═══════════════════════════════════════════════
 *  更新仪表盘
 * ═══════════════════════════════════════════════ */
static void update_dashboard() {

    if (g_app.dash_mode == DASH_MULTI) {
        /* 温度 */
        set_label_fmt(mini_val_lbl[0], "%.1fC", g_app.temperature);
        lv_chart_set_next_value(mini_chart[0], mini_series[0], (int16_t)g_app.temperature);
        lv_label_set_text(tr_temp, trend_sym(g_app.temp_trend));
        lv_obj_set_style_text_color(tr_temp, trend_clr(g_app.temp_trend), 0);

        /* 湿度 */
        set_label_fmt(mini_val_lbl[1], "%.1f%%", g_app.humidity);
        lv_chart_set_next_value(mini_chart[1], mini_series[1], (int16_t)g_app.humidity);
        lv_label_set_text(tr_humi, trend_sym(g_app.humi_trend));
        lv_obj_set_style_text_color(tr_humi, trend_clr(g_app.humi_trend), 0);

        /* 压力 */
        set_label_fmt(mini_val_lbl[2], "%.0fPa", g_app.pressure);
        lv_chart_set_next_value(mini_chart[2], mini_series[2], (int16_t)(g_app.pressure / 10));
        lv_label_set_text(tr_press, trend_sym(g_app.press_trend));
        lv_obj_set_style_text_color(tr_press, trend_clr(g_app.press_trend), 0);

        /* 加速度 */
        set_label_fmt(mini_val_lbl[3], "%.2fg", g_app.acceleration);
        lv_chart_set_next_value(mini_chart[3], mini_series[3], (int16_t)(g_app.acceleration * 10));
        lv_label_set_text(tr_accel, trend_sym(g_app.accel_trend));
        lv_obj_set_style_text_color(tr_accel, trend_clr(g_app.accel_trend), 0);

        /* 空调状态 (与主页一致) */
        if (dash_ac_lbl) {
            switch (g_app.ac_mode) {
                case AC_COOLING:
                    lv_label_set_text(dash_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\x88\xb6\xe5\x86\xb7");
                    lv_obj_set_style_text_color(dash_ac_lbl, CLR_INFO, 0);
                    if (dash_ac_dot) lv_obj_set_style_bg_color(dash_ac_dot, CLR_INFO, 0);
                    break;
                case AC_HEATING:
                    lv_label_set_text(dash_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\x88\xb6\xe7\x83\xad");
                    lv_obj_set_style_text_color(dash_ac_lbl, CLR_ERROR, 0);
                    if (dash_ac_dot) lv_obj_set_style_bg_color(dash_ac_dot, CLR_ERROR, 0);
                    break;
                default:
                    lv_label_set_text(dash_ac_lbl, "\xe7\xa9\xba\xe8\xb0\x83 \xe5\xbe\x85\xe6\x9c\xba");
                    lv_obj_set_style_text_color(dash_ac_lbl, CLR_TEXT3, 0);
                    if (dash_ac_dot) lv_obj_set_style_bg_color(dash_ac_dot, CLR_TEXT3, 0);
                    break;
            }
        }

        /* 电磁阀状态 (与主页一致) */
        if (dash_valve_lbl) {
            switch (g_app.valve_state) {
                case VALVE_ALL_CLOSED:
                    lv_label_set_text(dash_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe5\x85\xb3\xe9\x97\xad");
                    lv_obj_set_style_text_color(dash_valve_lbl, CLR_TEXT3, 0);
                    if (dash_valve_dot) lv_obj_set_style_bg_color(dash_valve_dot, CLR_TEXT3, 0);
                    break;
                case VALVE_CHARGING:
                    lv_label_set_text(dash_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe5\x85\x85\xe5\x8e\x8b");
                    lv_obj_set_style_text_color(dash_valve_lbl, CLR_SUCCESS, 0);
                    if (dash_valve_dot) lv_obj_set_style_bg_color(dash_valve_dot, CLR_SUCCESS, 0);
                    break;
                case VALVE_RELEASING:
                    lv_label_set_text(dash_valve_lbl, "\xe7\x94\xb5\xe7\xa3\x81\xe9\x98\x80 \xe6\xb3\x84\xe5\x8e\x8b");
                    lv_obj_set_style_text_color(dash_valve_lbl, CLR_WARNING, 0);
                    if (dash_valve_dot) lv_obj_set_style_bg_color(dash_valve_dot, CLR_WARNING, 0);
                    break;
            }
        }
    }

    if (g_app.dash_mode != DASH_MULTI) {
        float val = 0; const char *nm = "", *un = "";
        lv_color_t clr = CLR_TEMP; int16_t lo = -30, hi = 55;
        float thr_lo = 0, thr_hi = 0, trend = 0;

        switch (g_app.dash_mode) {
            case DASH_SINGLE_TEMP:
                val = g_app.temperature; nm = "\xe6\xb8\xa9\xe5\xba\xa6"; un = "C";
                clr = CLR_TEMP; lo = -30; hi = 55;
                thr_lo = g_app.temp_low; thr_hi = g_app.temp_high; trend = g_app.temp_trend; break;
            case DASH_SINGLE_HUMI:
                val = g_app.humidity; nm = "\xe6\xb9\xbf\xe5\xba\xa6"; un = "%RH";
                clr = CLR_HUMI; lo = 0; hi = 100;
                thr_lo = 0; thr_hi = 100; trend = g_app.humi_trend; break;
            case DASH_SINGLE_PRESS:
                val = g_app.pressure; nm = "\xe5\x8e\x8b\xe5\x8a\x9b"; un = "Pa";
                clr = CLR_PRESS; lo = -1000; hi = 3000;
                thr_lo = g_app.press_low; thr_hi = g_app.press_high; trend = g_app.press_trend; break;
            case DASH_SINGLE_ACCEL:
                val = g_app.acceleration; nm = "\xe5\x8a\xa0\xe9\x80\x9f\xe5\xba\xa6"; un = "g";
                clr = CLR_ACCEL; lo = 0; hi = 10;
                thr_lo = 0; thr_hi = g_app.accel_limit; trend = g_app.accel_trend; break;
            default: break;
        }
        lv_label_set_text(sv_label, nm);
        lv_obj_set_style_text_color(sv_label, clr, 0);
        set_label_fmt(sv_value, "%.1f", val);
        lv_label_set_text(sv_unit, un);
        lv_chart_set_range(sv_chart, LV_CHART_AXIS_PRIMARY_Y, lo, hi);
        lv_chart_set_series_color(sv_chart, sv_series, clr);
        lv_chart_set_next_value(sv_chart, sv_series, (int16_t)val);
        lv_chart_refresh(sv_chart);

        const char *ts = trend_sym(trend);
        const char *desc = (trend > 0.5f) ? " \xe4\xb8\x8a\xe5\x8d\x87" : (trend < -0.5f) ? " \xe4\xb8\x8b\xe9\x99\x8d" : " \xe7\xa8\xb3\xe5\xae\x9a";
        char buf[32]; snprintf(buf, sizeof(buf), "%s%s", ts, desc);
        lv_label_set_text(sv_trend, buf);
        lv_obj_set_style_text_color(sv_trend, trend_clr(trend), 0);

        set_label_fmt(sv_min, "\xe4\xb8\x8b\xe9\x99\x90: %.1f", thr_lo);
        set_label_fmt(sv_max, "\xe4\xb8\x8a\xe9\x99\x90: %.1f", thr_hi);
    }
}

/* ═══════════════════════════════════════════════
 *  设置界面
 * ═══════════════════════════════════════════════ */
static lv_obj_t *sidebar_items[SET_COUNT] = {};
static lv_obj_t *sidebar_icons[SET_COUNT]  = {};
static lv_obj_t *sidebar_labels[SET_COUNT] = {};
static const char *set_names[SET_COUNT] = {
    "\xe5\x9f\xba\xe6\x9c\xac\xe5\x8f\x82\xe6\x95\xb0", "\xe5\x91\x8a\xe8\xad\xa6\xe9\x85\x8d\xe7\xbd\xae",
    "\xe5\xae\x89\xe5\x85\xa8\xe8\xae\xbe\xe7\xbd\xae", "\xe6\x98\xbe\xe7\xa4\xba\xe8\xae\xbe\xe7\xbd\xae",
    "WiFi \xe8\xae\xbe\xe7\xbd\xae", "\xe5\xad\x98\xe5\x82\xa8\xe7\xae\xa1\xe7\x90\x86",
    "\xe7\xb3\xbb\xe7\xbb\x9f\xe8\xae\xbe\xe7\xbd\xae"
};
static const char *set_icons[SET_COUNT] = {
    LV_SYMBOL_SETTINGS, LV_SYMBOL_WARNING, LV_SYMBOL_CLOSE,
    LV_SYMBOL_IMAGE, LV_SYMBOL_WIFI, LV_SYMBOL_SD_CARD, LV_SYMBOL_DRIVE
};

/* ── 数值调整回调 ── */
#define ADJ_POOL_SIZE 32
static adj_ctx_t adj_pool[ADJ_POOL_SIZE];
static int adj_idx = 0;

static void adj_click(lv_event_t *e) {
    adj_ctx_t *ctx = (adj_ctx_t*)lv_event_get_user_data(e);
    if (!ctx || !ctx->target) return;
    lv_obj_t *btn = lv_event_get_target(e);
    bool is_plus = (bool)(intptr_t)lv_obj_get_user_data(btn);
    if (is_plus) { *ctx->target += ctx->step; if (*ctx->target > ctx->max) *ctx->target = ctx->max; }
    else         { *ctx->target -= ctx->step; if (*ctx->target < ctx->min) *ctx->target = ctx->min; }
    char _buf[48];
    snprintf(_buf, sizeof(_buf), ctx->fmt, (double)*ctx->target, ctx->unit);
    lv_label_set_text(ctx->val_lbl, _buf);
}

static lv_obj_t *mk_num_setting(lv_obj_t *p, const char *name, float *target,
    const char *unit, float min, float max, float step, const char *fmt, bool kb_enabled = true)
{
    lv_obj_t *row = lv_obj_create(p);
    lv_obj_set_size(row, LV_PCT(100), 52);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *name_lbl = mk_label(row, name, 16, CLR_TEXT);
    lv_obj_align(name_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    adj_ctx_t *ctx = &adj_pool[adj_idx++ % ADJ_POOL_SIZE];

    lv_obj_t *vl = lv_label_create(row);
    char _buf[48];
    snprintf(_buf, sizeof(_buf), fmt, (double)*target, unit);
    lv_label_set_text(vl, _buf);
    lv_obj_set_style_text_color(vl, CLR_PRIMARY, 0);
    lv_obj_set_style_text_font(vl, &ui_font, 0);
    lv_obj_align(vl, LV_ALIGN_RIGHT_MID, -90, 0);

    /* 点击数值标签弹出数字键盘直接输入 */
    lv_obj_add_flag(vl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(vl, num_value_click, LV_EVENT_CLICKED, ctx);

    *ctx = { target, min, max, step, vl, fmt, unit, kb_enabled };

    /* - 按钮 */
    lv_obj_t *bm = lv_btn_create(row);
    lv_obj_set_size(bm, 36, 36);
    lv_obj_set_style_bg_color(bm, CLR_BG, 0);
    lv_obj_set_style_radius(bm, 18, 0);
    lv_obj_set_style_shadow_width(bm, 0, 0);
    lv_obj_set_style_border_width(bm, 0, 0);
    lv_obj_align(bm, LV_ALIGN_RIGHT_MID, -170, 0);
    lv_obj_t *ml = lv_label_create(bm);
    lv_label_set_text(ml, LV_SYMBOL_MINUS);
    lv_obj_set_style_text_color(ml, CLR_TEXT, 0);
    lv_obj_center(ml);
    lv_obj_set_user_data(bm, (void*)0);
    lv_obj_add_event_cb(bm, adj_click, LV_EVENT_CLICKED, ctx);

    /* + 按钮 */
    lv_obj_t *bp = lv_btn_create(row);
    lv_obj_set_size(bp, 36, 36);
    lv_obj_set_style_bg_color(bp, CLR_PRIMARY, 0);
    lv_obj_set_style_radius(bp, 18, 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_set_style_border_width(bp, 0, 0);
    lv_obj_align(bp, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_t *pl = lv_label_create(bp);
    lv_label_set_text(pl, LV_SYMBOL_PLUS);
    lv_obj_set_style_text_color(pl, CLR_CARD, 0);
    lv_obj_center(pl);
    lv_obj_set_user_data(bp, (void*)1);
    lv_obj_add_event_cb(bp, adj_click, LV_EVENT_CLICKED, ctx);

    return row;
}

static void add_div(lv_obj_t *p) {
    lv_obj_t *l = lv_obj_create(p);
    lv_obj_set_size(l, LV_PCT(100), 1);
    lv_obj_set_style_bg_color(l, CLR_DIVIDER, 0);
    lv_obj_set_style_border_width(l, 0, 0);
}

/* ── LED开关回调 ── */
static void led_switch_cb(lv_event_t *e) {
    lv_obj_t *sw = lv_event_get_target(e);
    g_app.led_on = lv_obj_has_state(sw, LV_STATE_CHECKED);
}

/* ── 6个内容面板 ── */
static void panel_basic() {
    Serial.println("[PB] 1: clean");
    lv_obj_clean(set_content);
    Serial.println("[PB] 2: title");
    mk_label(set_content, "\xe5\x9f\xba\xe6\x9c\xac\xe5\x8f\x82\xe6\x95\xb0\xe8\xae\xbe\xe7\xbd\xae", 22, CLR_TEXT);
    Serial.println("[PB] 3: temp setting");
    mk_num_setting(set_content, "\xe6\xb8\xa9\xe5\xba\xa6\xe8\xae\xbe\xe5\xae\x9a\xe5\x80\xbc", &g_app.temp_setpoint, "C", -30, 55, 0.5, "%.1f %s");
    Serial.println("[PB] 4: press setting");
    mk_num_setting(set_content, "\xe5\x8e\x8b\xe5\x8a\x9b\xe8\xae\xbe\xe5\xae\x9a\xe5\x80\xbc", &g_app.press_setpoint, "Pa", -1000, 3000, 10, "%.0f %s");
    Serial.println("[PB] 5: divider");
    add_div(set_content);
    Serial.println("[PB] 6: LED label");
    mk_label(set_content, "LED \xe7\x85\xa7\xe6\x98\x8e", 13, CLR_TEXT2);
    Serial.println("[PB] 7: LED row");
    lv_obj_t *row = lv_obj_create(set_content);
    lv_obj_set_size(row, LV_PCT(100), 48);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *led_lbl = mk_label(row, "LED \xe5\xbc\x80\xe5\x85\xb3", 16, CLR_TEXT);
    lv_obj_align(led_lbl, LV_ALIGN_LEFT_MID, 0, 0);
    Serial.println("[PB] 8: switch");
    lv_obj_t *led_sw = mk_switch(row, g_app.led_on);
    lv_obj_align(led_sw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(led_sw, led_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    Serial.println("[PB] 9: done");
}

static void panel_alarm() {
    lv_obj_clean(set_content);
    mk_label(set_content, "\xe5\x91\x8a\xe8\xad\xa6\xe9\x98\x88\xe5\x80\xbc\xe9\x85\x8d\xe7\xbd\xae", 22, CLR_TEXT);
    mk_label(set_content, "\xe6\xb8\xa9\xe5\xba\xa6\xe9\x98\x88\xe5\x80\xbc", 13, CLR_TEMP);
    mk_num_setting(set_content, "\xe6\xb8\xa9\xe5\xba\xa6\xe4\xb8\x8a\xe9\x99\x90", &g_app.temp_high, "C", 0, 55, 1, "%.1f %s");
    mk_num_setting(set_content, "\xe6\xb8\xa9\xe5\xba\xa6\xe4\xb8\x8b\xe9\x99\x90", &g_app.temp_low, "C", -30, 0, 1, "%.1f %s");
    add_div(set_content);
    mk_label(set_content, "\xe5\x8e\x8b\xe5\x8a\x9b\xe9\x98\x88\xe5\x80\xbc", 13, CLR_PRESS);
    mk_num_setting(set_content, "\xe5\x8e\x8b\xe5\x8a\x9b\xe4\xb8\x8a\xe9\x99\x90", &g_app.press_high, "Pa", 0, 3000, 50, "%.0f %s");
    mk_num_setting(set_content, "\xe5\x8e\x8b\xe5\x8a\x9b\xe4\xb8\x8b\xe9\x99\x90", &g_app.press_low, "Pa", -1000, 0, 50, "%.0f %s");
    add_div(set_content);
    mk_label(set_content, "\xe5\x8a\xa0\xe9\x80\x9f\xe5\xba\xa6\xe9\x98\x88\xe5\x80\xbc", 13, CLR_ACCEL);
    mk_num_setting(set_content, "\xe5\x8a\xa0\xe9\x80\x9f\xe5\xba\xa6\xe4\xb8\x8a\xe9\x99\x90", &g_app.accel_limit, "g", 1, 10, 0.5, "%.1f %s");
}

/* 密码相关 */
static lv_obj_t *pw_old_ta = NULL, *pw_new_ta = NULL, *pw_status = NULL;
static lv_obj_t *pw_kb = NULL;  /* 密码键盘 */

static void pw_kb_handler(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        if (pw_kb) { lv_obj_add_flag(pw_kb, LV_OBJ_FLAG_HIDDEN); }
    }
}
static void pw_ta_defocused(lv_event_t *e) {
    /* 延迟隐藏，避免点击键盘时立即收起 */
    if (pw_kb) { lv_obj_add_flag(pw_kb, LV_OBJ_FLAG_HIDDEN); }
}
static void pw_ta_focused(lv_event_t *e) {
    if (!pw_kb) {
        pw_kb = lv_keyboard_create(lv_scr_act());
        lv_obj_set_size(pw_kb, LV_PCT(100), LV_PCT(40));
        lv_obj_align(pw_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_add_event_cb(pw_kb, pw_kb_handler, LV_EVENT_ALL, NULL);
    }
    lv_keyboard_set_textarea(pw_kb, lv_event_get_target(e));
    lv_obj_clear_flag(pw_kb, LV_OBJ_FLAG_HIDDEN);
}
static void pw_click(lv_event_t *e) {
    const char *old_pw = lv_textarea_get_text(pw_old_ta);
    const char *new_pw = lv_textarea_get_text(pw_new_ta);
    if (strlen(new_pw) < 4) {
        lv_label_set_text(pw_status, "\xe5\xaf\x86\xe7\xa0\x81\xe8\x87\xb3\xe5\xb0\x91""4\xe4\xbd\x8d");
        lv_obj_set_style_text_color(pw_status, CLR_ERROR, 0);
        return;
    }
    if (strcmp(old_pw, g_app.password) == 0) {
        strncpy(g_app.password, new_pw, sizeof(g_app.password)-1);
        lv_label_set_text(pw_status, "\xe5\xaf\x86\xe7\xa0\x81\xe4\xbf\xae\xe6\x94\xb9\xe6\x88\x90\xe5\x8a\x9f");
        lv_obj_set_style_text_color(pw_status, CLR_SUCCESS, 0);
        lv_textarea_set_text(pw_old_ta, "");
        lv_textarea_set_text(pw_new_ta, "");
    } else {
        lv_label_set_text(pw_status, "\xe5\x8e\x9f\xe5\xaf\x86\xe7\xa0\x81\xe9\x94\x99\xe8\xaf\xaf");
        lv_obj_set_style_text_color(pw_status, CLR_ERROR, 0);
    }
}

static void panel_security() {
    lv_obj_clean(set_content);
    mk_label(set_content, "\xe5\xae\x89\xe5\x85\xa8\xe8\xae\xbe\xe7\xbd\xae", 22, CLR_TEXT);

    char msg[64];
    snprintf(msg, sizeof(msg), "\xe8\xbf\x9e\xe7\xbb\x9d\xe9\x94\x99\xe8\xaf\xaf\xe6\xac\xa1\xe6\x95\xb0: %d/5", g_app.fail_count);
    mk_label(set_content, msg, 13, CLR_TEXT2);

    add_div(set_content);
    mk_label(set_content, "\xe4\xbf\xae\xe6\x94\xb9\xe5\xaf\x86\xe7\xa0\x81", 13, CLR_TEXT2);

    pw_old_ta = lv_textarea_create(set_content);
    lv_obj_set_size(pw_old_ta, LV_PCT(100), 40);
    lv_textarea_set_password_mode(pw_old_ta, true);
    lv_textarea_set_placeholder_text(pw_old_ta, "\xe8\xbe\x93\xe5\x85\xa5\xe5\x8e\x9f\xe5\xaf\x86\xe7\xa0\x81");
    lv_textarea_set_one_line(pw_old_ta, true);
    lv_obj_set_style_radius(pw_old_ta, RADIUS_SM, 0);
    lv_obj_set_style_border_color(pw_old_ta, CLR_BORDER, 0);
    lv_obj_set_style_text_font(pw_old_ta, &ui_font, 0);
    lv_obj_add_event_cb(pw_old_ta, pw_ta_focused, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(pw_old_ta, pw_ta_defocused, LV_EVENT_DEFOCUSED, NULL);

    pw_new_ta = lv_textarea_create(set_content);
    lv_obj_set_size(pw_new_ta, LV_PCT(100), 40);
    lv_textarea_set_password_mode(pw_new_ta, true);
    lv_textarea_set_placeholder_text(pw_new_ta, "\xe8\xbe\x93\xe5\x85\xa5\xe6\x96\xb0\xe5\xaf\x86\xe7\xa0\x81 (\xe8\x87\xb3\xe5\xb0\x91""4\xe4\xbd\x8d)");
    lv_textarea_set_one_line(pw_new_ta, true);
    lv_obj_set_style_radius(pw_new_ta, RADIUS_SM, 0);
    lv_obj_set_style_border_color(pw_new_ta, CLR_BORDER, 0);
    lv_obj_set_style_text_font(pw_new_ta, &ui_font, 0);
    lv_obj_add_event_cb(pw_new_ta, pw_ta_focused, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(pw_new_ta, pw_ta_defocused, LV_EVENT_DEFOCUSED, NULL);

    lv_obj_t *btn = mk_btn(set_content, "\xe4\xbf\xae\xe6\x94\xb9\xe5\xaf\x86\xe7\xa0\x81", CLR_PRIMARY, CLR_CARD);
    lv_obj_add_event_cb(btn, pw_click, LV_EVENT_CLICKED, NULL);

    pw_status = mk_label(set_content, "", 13, CLR_TEXT2);
}

/* 息屏和亮度用 static float 做中间变量 */
static float _scr_timeout_f = 10.0f;
static float _brightness_f = 80.0f;

static void panel_display() {
    _scr_timeout_f = (float)g_app.screen_timeout;
    _brightness_f  = (float)g_app.brightness;
    lv_obj_clean(set_content);
    mk_label(set_content, "\xe6\x98\xbe\xe7\xa4\xba\xe8\xae\xbe\xe7\xbd\xae", 22, CLR_TEXT);
    mk_num_setting(set_content, "\xe8\x87\xaa\xe5\x8a\xa8\xe6\x81\xaf\xe5\xb1\x8f\xe6\x97\xb6\xe9\x97\xb4", &_scr_timeout_f, "\xe5\x88\x86\xe9\x92\x9f", 1, 60, 1, "%.0f %s", false);
    mk_num_setting(set_content, "\xe5\xb1\x8f\xe5\xb9\x95\xe4\xba\xae\xe5\xba\xa6", &_brightness_f, "%", 10, 100, 5, "%.0f %s", false);
    /* 说明文字 */
    mk_label(set_content, "\xe4\xae\xae\xe5\xba\xa6\xe8\xb0\x83\xe6\x95\xb4\xe5\x90\x8e\xe5\x8d\xb3\xe6\x97\xb6\xe7\x94\x9f\xe6\x95\x88", 13, CLR_TEXT2);
}

/* WiFi 相关 */
static lv_obj_t *wifi_ssid_ta = NULL, *wifi_pass_ta = NULL, *wifi_status_lbl = NULL;
static lv_obj_t *wifi_popup = NULL;  /* WiFi 选择弹窗 */

/* 关闭 WiFi 弹窗 */
static void wifi_popup_close(lv_event_t *e) {
    (void)e;
    if (wifi_popup) {
        lv_obj_del(wifi_popup);
        wifi_popup = NULL;
    }
}

/* 弹窗中点击某个 WiFi */
static void wifi_popup_item_click(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    String ssid = WiFi.SSID(idx);
    if (wifi_ssid_ta && ssid.length() > 0) {
        lv_textarea_set_text(wifi_ssid_ta, ssid.c_str());
    }
    wifi_popup_close(e);
}

/* 点击 SSID 输入框 → 打开 WiFi 扫描弹窗 */
static void wifi_ssid_ta_click(lv_event_t *e) {
    (void)e;
    /* 弹窗 - 半透明遮罩 */
    wifi_popup = lv_obj_create(scr[NAV_SETTINGS]);
    lv_obj_set_size(wifi_popup, SCREEN_W, SCREEN_H);
    lv_obj_center(wifi_popup);
    lv_obj_set_style_bg_color(wifi_popup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(wifi_popup, LV_OPA_60, 0);
    lv_obj_set_style_border_width(wifi_popup, 0, 0);
    lv_obj_set_style_radius(wifi_popup, 0, 0);
    lv_obj_set_style_pad_all(wifi_popup, 0, 0);
    lv_obj_clear_flag(wifi_popup, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(wifi_popup, wifi_popup_close, LV_EVENT_CLICKED, NULL);

    /* 弹窗内容卡片 */
    lv_obj_t *card = lv_obj_create(wifi_popup);
    lv_obj_set_size(card, 600, 440);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x3A3A50), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 标题 */
    lv_obj_t *ttl = lv_label_create(card);
    lv_label_set_text(ttl, "WiFi");
    lv_obj_set_style_text_color(ttl, lv_color_hex(0xE0E0E0), 0);
    lv_obj_set_style_text_font(ttl, &ui_font, 0);

    /* 扫描中提示 */
    lv_obj_t *scanning = lv_label_create(card);
    lv_label_set_text(scanning, "\xe6\xad\xa3\xe5\x9c\xa8\xe6\x89\xab\xe6\x8f\x8f...");
    lv_obj_set_style_text_color(scanning, lv_color_hex(0x8080A0), 0);
    lv_obj_set_style_text_font(scanning, &ui_font, 0);

    /* 强制刷新显示扫描提示 */
    lv_refr_now(NULL);

    /* 扫描 WiFi */
    int n = WiFi.scanNetworks();
    lv_label_set_text(scanning, n > 0 ? "Available:" : "No WiFi");

    /* WiFi 列表 - 可滚动区域 */
    if (n > 0) {
        lv_obj_t *list_area = lv_obj_create(card);
        lv_obj_set_size(list_area, LV_PCT(100), LV_PCT(100));
        lv_obj_set_flex_grow(list_area, 1);
        lv_obj_set_style_bg_opa(list_area, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(list_area, 0, 0);
        lv_obj_set_style_pad_all(list_area, 0, 0);
        lv_obj_set_flex_flow(list_area, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list_area, 6, 0);


        for (int i = 0; i < n && i < 10; i++) {
            lv_obj_t *item = lv_btn_create(list_area);
            lv_obj_set_size(item, LV_PCT(100), 44);
            lv_obj_set_style_bg_color(item, lv_color_hex(0x2A2A40), 0);
            lv_obj_set_style_radius(item, 10, 0);
            lv_obj_set_style_shadow_width(item, 0, 0);
            lv_obj_set_style_border_width(item, 0, 0);

            char net_buf[80];
            int rssi = WiFi.RSSI(i);
            const char *icon = (rssi > -50) ? LV_SYMBOL_WIFI : (rssi > -70) ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI;
            snprintf(net_buf, sizeof(net_buf), "  %s  %s  (%d dBm)", icon, WiFi.SSID(i).c_str(), rssi);
            lv_obj_t *lbl = lv_label_create(item);
            lv_label_set_text(lbl, net_buf);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0xE0E0E0), 0);
            lv_obj_set_style_text_font(lbl, &ui_font, 0);
            lv_obj_center(lbl);

            lv_obj_add_event_cb(item, wifi_popup_item_click, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        }
    }

    /* 关闭按钮 */
    lv_obj_t *close_btn = lv_btn_create(card);
    lv_obj_set_size(close_btn, LV_PCT(100), 40);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x3A3A50), 0);
    lv_obj_set_style_radius(close_btn, 10, 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    lv_obj_set_style_border_width(close_btn, 0, 0);
    lv_obj_add_event_cb(close_btn, wifi_popup_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_lbl = lv_label_create(close_btn);
    lv_label_set_text(close_lbl, "\xe5\x85\xb3\xe9\x97\xad");
    lv_obj_set_style_text_color(close_lbl, lv_color_hex(0xC0C0C0), 0);
    lv_obj_set_style_text_font(close_lbl, &ui_font, 0);
    lv_obj_center(close_lbl);
}

static void wifi_connect_click(lv_event_t *e) {
    const char *ssid = lv_textarea_get_text(wifi_ssid_ta);
    const char *pass = lv_textarea_get_text(wifi_pass_ta);
    if (strlen(ssid) == 0) {
        lv_label_set_text(wifi_status_lbl, "tap SSID box to select WiFi");
        lv_obj_set_style_text_color(wifi_status_lbl, CLR_ERROR, 0);
        return;
    }
    strncpy(g_app.wifi_ssid, ssid, sizeof(g_app.wifi_ssid)-1);
    strncpy(g_app.wifi_pass, pass, sizeof(g_app.wifi_pass)-1);
    g_app.wifi_enabled = true;
    WiFi.disconnect();
    delay(100);
    WiFi.begin(ssid, pass);
    lv_label_set_text(wifi_status_lbl, "\xe6\xad\xa3\xe5\x9c\xa8\xe8\xbf\x9e\xe6\x8e\xa5...");
    lv_obj_set_style_text_color(wifi_status_lbl, CLR_INFO, 0);
    /* 等待连接结果（最多 8 秒） */
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 8000) {
        delay(500);
    }
    if (WiFi.status() == WL_CONNECTED) {
        g_app.wifi_connected = true;
        g_app.wifi_rssi = WiFi.RSSI();
        snprintf(g_app.wifi_ssid, sizeof(g_app.wifi_ssid), "%s", WiFi.SSID().c_str());
        char ok_buf[64];
        snprintf(ok_buf, sizeof(ok_buf), "\xe5\xb7\xb2\xe8\xbf\x9e\xe6\x8e\xa5: %s (%d)", g_app.wifi_ssid, g_app.wifi_rssi);
        lv_label_set_text(wifi_status_lbl, ok_buf);
        lv_obj_set_style_text_color(wifi_status_lbl, CLR_SUCCESS, 0);
        /* NTP 同步 */
        configTime(8 * 3600, 0, "ntp.aliyun.com", "pool.ntp.org");
        Serial.println("[WiFi] Connected, NTP synced");
    } else {
        g_app.wifi_enabled = false;
        g_app.wifi_connected = false;
        WiFi.disconnect();
        lv_label_set_text(wifi_status_lbl, "\xe8\xbf\x9e\xe6\x8e\xa5\xe5\xa4\xb1\xe8\xb4\xa5");
        lv_obj_set_style_text_color(wifi_status_lbl, CLR_ERROR, 0);
        Serial.println("[WiFi] Connection failed");
    }
}

static void wifi_disconnect_click(lv_event_t *e) {
    WiFi.disconnect();
    g_app.wifi_enabled = false;
    g_app.wifi_connected = false;
    lv_label_set_text(wifi_status_lbl, "WiFi OFF");
    lv_obj_set_style_text_color(wifi_status_lbl, CLR_TEXT2, 0);
}

static void panel_wifi() {
    lv_obj_clean(set_content);
    mk_label(set_content, "WiFi \xe8\xae\xbe\xe7\xbd\xae", 22, CLR_TEXT);

    /* 状态显示 */
    char buf[64];
    if (g_app.wifi_connected) {
        snprintf(buf, sizeof(buf), "\xe5\xb7\xb2\xe8\xbf\x9e\xe6\x8e\xa5: %s (RSSI: %d)", g_app.wifi_ssid, g_app.wifi_rssi);
        wifi_status_lbl = mk_label(set_content, buf, 16, CLR_SUCCESS);
    } else if (g_app.wifi_enabled) {
        wifi_status_lbl = mk_label(set_content, "\xe6\xad\xa3\xe5\x9c\xa8\xe8\xbf\x9e\xe6\x8e\xa5...", 16, CLR_INFO);
    } else {
        wifi_status_lbl = mk_label(set_content, "\xe6\x9c\xaa\xe8\xbf\x9e\xe6\x8e\xa5", 16, CLR_TEXT2);
    }

    add_div(set_content);

    /* SSID 输入 - 点击弹出 WiFi 列表 */
    mk_label(set_content, "WiFi SSID (tap to select)", 13, CLR_TEXT2);
    wifi_ssid_ta = lv_textarea_create(set_content);
    lv_obj_set_size(wifi_ssid_ta, LV_PCT(100), 44);
    lv_textarea_set_one_line(wifi_ssid_ta, true);
    lv_textarea_set_placeholder_text(wifi_ssid_ta, "tap to select WiFi");
    lv_obj_set_style_radius(wifi_ssid_ta, RADIUS_SM, 0);
    lv_obj_set_style_border_color(wifi_ssid_ta, CLR_BORDER, 0);
    lv_obj_set_style_text_font(wifi_ssid_ta, &ui_font, 0);
    lv_obj_add_event_cb(wifi_ssid_ta, wifi_ssid_ta_click, LV_EVENT_CLICKED, NULL);
    if (strlen(g_app.wifi_ssid) > 0) {
        lv_textarea_set_text(wifi_ssid_ta, g_app.wifi_ssid);
    }

    /* 密码输入 */
    mk_label(set_content, "WiFi Pass", 13, CLR_TEXT2);
    wifi_pass_ta = lv_textarea_create(set_content);
    lv_obj_set_size(wifi_pass_ta, LV_PCT(100), 44);
    lv_textarea_set_password_mode(wifi_pass_ta, true);
    lv_textarea_set_one_line(wifi_pass_ta, true);
    lv_textarea_set_placeholder_text(wifi_pass_ta, "input WiFi pass");
    lv_obj_set_style_radius(wifi_pass_ta, RADIUS_SM, 0);
    lv_obj_set_style_border_color(wifi_pass_ta, CLR_BORDER, 0);
    lv_obj_set_style_text_font(wifi_pass_ta, &ui_font, 0);
    lv_obj_add_event_cb(wifi_pass_ta, pw_ta_focused, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(wifi_pass_ta, pw_ta_defocused, LV_EVENT_DEFOCUSED, NULL);

    /* 按钮行 */
    lv_obj_t *btn_row = lv_obj_create(set_content);
    lv_obj_set_size(btn_row, LV_PCT(100), 44);
    lv_obj_set_style_bg_opa(btn_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(btn_row, 0, 0);
    lv_obj_set_style_pad_all(btn_row, 0, 0);
    lv_obj_clear_flag(btn_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(btn_row, 12, 0);

    lv_obj_t *conn_btn = mk_btn(btn_row, "\xe8\xbf\x9e\xe6\x8e\xa5", CLR_PRIMARY, CLR_CARD);
    lv_obj_add_event_cb(conn_btn, wifi_connect_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *disconn_btn = mk_btn(btn_row, "Disconnect", CLR_TEXT2, CLR_CARD);
    lv_obj_add_event_cb(disconn_btn, wifi_disconnect_click, LV_EVENT_CLICKED, NULL);
}

/* SD 卡挂载（SPI 引脚与 03_SD_Test 一致） */
static bool sd_card_mount() {
    if (SD.cardType() != CARD_NONE) return true;  /* 已挂载 */
    /* SPI 已在 setup 中配置，直接尝试挂载 */
    return SD.begin(SD_SS);
}

static void panel_storage();  /* 前向声明 */
static void export_csv_click(lv_event_t *e);  /* 前向声明 */

/* SD 卡格式化回调 */
static void sd_format_click(lv_event_t *e) {
    bool is_format = (lv_event_get_user_data(e) != NULL);
    if (is_format) {
        /* 格式化 SD 卡 */
        Serial.println("[SD] Formatting...");
        sd_card_mount();
        if (SD.cardType() != CARD_NONE) {
            /* 删除所有文件 */
            File root = SD.open("/");
            File f = root.openNextFile();
            while (f) {
                SD.remove(String("/") + f.name());
                f = root.openNextFile();
            }
            writeFile(SD, "/data.csv", "idx,timestamp,temp,humi,press,accel\n");
            Serial.println("[SD] Format done");
        }
    } else {
        /* 仅清除数据文件 */
        bool ok = SD.remove("/data.csv");
        if (ok) {
            writeFile(SD, "/data.csv", "idx,timestamp,temp,humi,press,accel\n");
        }
    }
    /* 刷新面板 */
    panel_storage();
}

/* 存储管理面板 */
static lv_obj_t *storage_status_lbl = NULL;
static void panel_storage() {
    lv_obj_clean(set_content);
    mk_label(set_content, "\xe5\xad\x98\xe5\x82\xa8\xe7\xae\xa1\xe7\x90\x86", 22, CLR_TEXT);

    bool sd_ok = sd_card_mount();
    if (sd_ok) {
        uint64_t totalMB = SD.totalBytes() / (1024*1024);
        uint64_t usedMB = SD.usedBytes() / (1024*1024);
        char buf[64];
        snprintf(buf, sizeof(buf), "SD \xe5\x8d\xa1: %lluMB \xe5\xb7\xb2\xe7\x94\xa8 %lluMB", totalMB, usedMB);
        storage_status_lbl = mk_label(set_content, buf, 16, CLR_SUCCESS);

        snprintf(buf, sizeof(buf), "\xe6\x95\xb0\xe6\x8d\xae\xe6\x96\x87\xe4\xbb\xb6: /data.csv (%llu KB)",
            SD.exists("/data.csv") ? (unsigned long)(SD.open("/data.csv").size()/1024) : 0);
        mk_label(set_content, buf, 16, CLR_TEXT);

        add_div(set_content);
        mk_label(set_content, "\xe6\x93\x8d\xe4\xbd\x9c", 13, CLR_TEXT2);
        lv_obj_t *exp_btn = mk_btn(set_content, "\xe5\xaf\xbc\xe5\x87\xba CSV", CLR_PRIMARY, CLR_CARD);
        lv_obj_add_event_cb(exp_btn, export_csv_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t *clr_btn = mk_btn(set_content, "\xe6\xb8\x85\xe9\x99\xa4\xe6\x95\xb0\xe6\x8d\xae\xe6\x96\x87\xe4\xbb\xb6", CLR_ERROR, CLR_CARD);
        lv_obj_add_event_cb(clr_btn, sd_format_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t *fmt_btn = mk_btn(set_content, "\xe6\xa0\xbc\xe5\xbc\x8f\xe5\x8c\x96 SD \xe5\x8d\xa1", CLR_WARNING, CLR_CARD);
        lv_obj_add_event_cb(fmt_btn, sd_format_click, LV_EVENT_CLICKED, (void*)1);
    } else {
        storage_status_lbl = mk_label(set_content, "SD \xe5\x8d\xa1: \xe6\x9c\xaa\xe6\xa3\x80\xe6\xb5\x8b\xe5\x88\xb0", 16, CLR_ERROR);
        mk_label(set_content, "\xe8\xaf\xb7\xe6\xa3\x80\xe6\x9f\xa5 SD \xe5\x8d\xa1\xe6\x98\xaf\xe5\x90\xa6\xe6\x8f\x92\xe5\x85\xa5", 13, CLR_TEXT2);
    }
}

static void export_csv_click(lv_event_t *e) {
    if (g_data_count == 0) return;
    /* 通过串口输出CSV (实际项目中写SD卡) */
    Serial.println("=== CSV Export Start ===");
    Serial.println("idx,timestamp,temp,humi,press,accel");
    uint16_t start = (g_data_count < DATA_BUFFER_SIZE) ? 0 : g_data_head;
    for (uint16_t i = 0; i < g_data_count; i++) {
        data_record_t *r = &g_data_buffer[(start + i) % DATA_BUFFER_SIZE];
        Serial.printf("%u,%lu,%.2f,%.2f,%.2f,%.3f\n",
            i+1, (unsigned long)r->timestamp,
            r->temperature, r->humidity, r->pressure, r->acceleration);
    }
    Serial.println("=== CSV Export End ===");
}

static void factory_click(lv_event_t *e) {
    g_app.temp_high = 50; g_app.temp_low = -25;
    g_app.press_high = 2800; g_app.press_low = -800;
    g_app.accel_limit = 8;
    g_app.temp_setpoint = 22; g_app.press_setpoint = 500;
    g_app.screen_timeout = 10; g_app.lock_timeout = 5;
    g_app.brightness = 80;
    strcpy(g_app.password, "123456");
    g_app.fail_count = 0; g_app.locked = false;
    mk_label(set_content, "\xe2\x9c\x93 \xe5\xb7\xb2\xe6\x81\xa2\xe5\xa4\x8d\xe5\x87\xba\xe5\x8e\x82\xe8\xae\xbe\xe7\xbd\xae!", 16, CLR_SUCCESS);
}

static void panel_system() {
    lv_obj_clean(set_content);
    mk_label(set_content, "\xe7\xb3\xbb\xe7\xbb\x9f\xe8\xae\xbe\xe7\xbd\xae", 22, CLR_TEXT);
    mk_label(set_content, "\xe6\x95\xb0\xe6\x8d\xae\xe7\xae\xa1\xe7\x90\x86", 13, CLR_TEXT2);
    lv_obj_t *exp_btn = mk_btn(set_content, "\xe5\xaf\xbc\xe5\x87\xba\xe6\x95\xb0\xe6\x8d\xae (CSV)", CLR_PRIMARY, CLR_CARD);
    lv_obj_add_event_cb(exp_btn, export_csv_click, LV_EVENT_CLICKED, NULL);
    add_div(set_content);
    mk_label(set_content, "\xe7\xb3\xbb\xe7\xbb\x9f\xe7\xbb\xb4\xe6\x8a\xa4", 13, CLR_TEXT2);
    lv_obj_t *btn = mk_btn(set_content, "\xe6\x81\xa2\xe5\xa4\x8d\xe5\x87\xba\xe5\x8e\x82\xe8\xae\xbe\xe7\xbd\xae", CLR_ERROR, CLR_CARD);
    lv_obj_add_event_cb(btn, factory_click, LV_EVENT_CLICKED, NULL);
    char buf[64];
    snprintf(buf, sizeof(buf), "\xe6\x95\xb0\xe6\x8d\xae\xe8\xae\xb0\xe5\xbd\x95: %d / %d", g_data_count, DATA_BUFFER_SIZE);
    mk_label(set_content, buf, 16, CLR_TEXT);
    snprintf(buf, sizeof(buf), "\xe5\x91\x8a\xe8\xad\xa6\xe8\xae\xb0\xe5\xbd\x95: %d / %d", g_alarm_count, ALARM_HISTORY_MAX);
    mk_label(set_content, buf, 16, CLR_TEXT);
}

static void panel_about() {
    lv_obj_clean(set_content);
    mk_label(set_content, "\xe5\x85\xb3\xe4\xba\x8e", 22, CLR_TEXT);
    mk_label(set_content, "\xe6\x81\x92\xe6\xb8\xa9\xe6\x81\x92\xe5\x8e\x8b\xe8\xbf\x90\xe8\xbe\x93\xe5\xad\x98\xe5\x82\xa8\xe7\xae\xb1 \xe7\x9b\x91\xe6\x8e\xa7\xe7\xbb\x88\xe7\xab\xaf", 16, CLR_TEXT);
    mk_label(set_content, "Version 1.0.0", 13, CLR_TEXT2);
    add_div(set_content);
    mk_label(set_content, "MCU: ESP32-S3 (Waveshare LCD-5B)", 16, CLR_TEXT);
    mk_label(set_content, "\xe5\xb1\x8f\xe5\xb9\x95: 1024x600 RGB LCD", 16, CLR_TEXT);
    mk_label(set_content, "\xe8\xa7\xa6\xe6\x8e\xa7: GT911 \xe7\x94\xb5\xe5\xae\xb9\xe8\xa7\xa6\xe6\x91\xb8", 16, CLR_TEXT);
    mk_label(set_content, "\xe4\xb8\xbb\xe6\x8e\xa7: STM32H743ZIT6 (CAN)", 16, CLR_TEXT);
    add_div(set_content);
    mk_label(set_content, "UI: LVGL v8 | \xe8\xae\xbe\xe8\xae\xa1: HyperOS \xe6\x89\x81\xe5\xb9\xb3\xe5\x8c\x96", 13, CLR_TEXT2);
}

/* ── 侧栏点击 ── */
static void sidebar_click(lv_event_t *e) {
    user_activity();
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    set_cat = (setting_cat_t)idx;
    for (int i = 0; i < SET_COUNT; i++) {
        bool act = (i == idx);
        lv_obj_set_style_bg_color(sidebar_items[i], act ? CLR_PRIMARY : CLR_BG, 0);
        lv_obj_set_style_text_color(sidebar_icons[i], act ? CLR_CARD : CLR_TEXT, 0);
        lv_obj_set_style_text_color(sidebar_labels[i], act ? CLR_CARD : CLR_TEXT, 0);
    }
    switch (set_cat) {
        case SET_BASIC:    panel_basic();    break;
        case SET_ALARM:    panel_alarm();    break;
        case SET_SECURITY: panel_security(); break;
        case SET_DISPLAY:  panel_display();  break;
        case SET_WIFI:     panel_wifi();     break;
        case SET_STORAGE:  panel_storage();  break;
        case SET_SYSTEM:   panel_storage();  break;  /* 系统设置已合并到存储管理 */
        default: break;
    }
}

static void create_settings() {
    Serial.println("[SET] 1: creating screen");
    scr[NAV_SETTINGS] = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr[NAV_SETTINGS], CLR_BG, 0);
    lv_obj_set_style_bg_opa(scr[NAV_SETTINGS], LV_OPA_COVER, 0);
    Serial.println("[SET] 2: status bar");
    create_status_bar(scr[NAV_SETTINGS]);

    /* 侧栏 */
    lv_obj_t *sidebar = lv_obj_create(scr[NAV_SETTINGS]);
    lv_obj_set_size(sidebar, 200, SCREEN_H - 40 - NAV_H);
    lv_obj_align(sidebar, LV_ALIGN_TOP_LEFT, 0, 40);
    lv_obj_set_style_bg_color(sidebar, CLR_CARD, 0);
    lv_obj_set_style_bg_opa(sidebar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(sidebar, 0, 0);
    lv_obj_set_style_border_width(sidebar, 0, 0);
    lv_obj_set_style_pad_ver(sidebar, 12, 0);
    lv_obj_clear_flag(sidebar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(sidebar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(sidebar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(sidebar, 4, 0);

    Serial.println("[SET] 3: sidebar items");
    for (int i = 0; i < SET_COUNT; i++) {
        sidebar_items[i] = lv_obj_create(sidebar);
        lv_obj_set_size(sidebar_items[i], 184, 44);
        lv_obj_set_style_radius(sidebar_items[i], RADIUS_SM, 0);
        lv_obj_set_style_bg_color(sidebar_items[i], CLR_BG, 0);
        lv_obj_set_style_border_width(sidebar_items[i], 0, 0);
        lv_obj_set_style_pad_hor(sidebar_items[i], 12, 0);
        lv_obj_clear_flag(sidebar_items[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(sidebar_items[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(sidebar_items[i], sidebar_click, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        lv_obj_set_flex_flow(sidebar_items[i], LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(sidebar_items[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(sidebar_items[i], 10, 0);

        sidebar_icons[i] = lv_label_create(sidebar_items[i]);
        lv_label_set_text(sidebar_icons[i], set_icons[i]);
        lv_obj_set_style_text_font(sidebar_icons[i], &ui_font, 0);
        lv_obj_set_style_text_color(sidebar_icons[i], CLR_TEXT, 0);

        sidebar_labels[i] = lv_label_create(sidebar_items[i]);
        lv_label_set_text(sidebar_labels[i], set_names[i]);
        lv_obj_set_style_text_font(sidebar_labels[i], &ui_font, 0);
        lv_obj_set_style_text_color(sidebar_labels[i], CLR_TEXT, 0);
    }

    Serial.println("[SET] 4: content panel");
    /* 内容面板 */
    set_content = lv_obj_create(scr[NAV_SETTINGS]);
    lv_obj_set_size(set_content, SCREEN_W - 200, SCREEN_H - 40 - NAV_H);
    lv_obj_align(set_content, LV_ALIGN_TOP_RIGHT, 0, 40);
    lv_obj_set_style_bg_color(set_content, CLR_BG, 0);
    lv_obj_set_style_bg_opa(set_content, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(set_content, 0, 0);
    lv_obj_set_style_pad_all(set_content, 16, 0);
    lv_obj_clear_flag(set_content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(set_content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(set_content, 8, 0);

    Serial.println("[SET] 5: nav bar");
    create_nav_bar(scr[NAV_SETTINGS]);

    /* 默认选中 */
    lv_obj_set_style_bg_color(sidebar_items[0], CLR_PRIMARY, 0);
    lv_obj_set_style_text_color(sidebar_icons[0], CLR_CARD, 0);
    lv_obj_set_style_text_color(sidebar_labels[0], CLR_CARD, 0);
    Serial.println("[SET] 6: panel_basic");
    panel_basic();
    Serial.println("[SET] 7: done");
}


/* ═══════════════════════════════════════════════
 *  告警屏幕
 * ═══════════════════════════════════════════════ */
static void ack_click(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx >= 0 && idx < g_alarm_count) g_alarm_history[idx].acknowledged = true;
}
static void clear_alm_click(lv_event_t *e) {
    g_alarm_count = 0; g_app.alarm_active = false;
}

static void create_alarm() {
    scr[NAV_ALARM] = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr[NAV_ALARM], CLR_BG, 0);
    lv_obj_set_style_bg_opa(scr[NAV_ALARM], LV_OPA_COVER, 0);
    create_status_bar(scr[NAV_ALARM]);

    lv_obj_t *area = lv_obj_create(scr[NAV_ALARM]);
    lv_obj_set_size(area, SCREEN_W, SCREEN_H - 40 - NAV_H);
    lv_obj_align(area, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_style_bg_opa(area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(area, 0, 0);
    lv_obj_set_style_pad_all(area, 12, 0);
    lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(area, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(area, 8, 0);

    /* 顶栏 */
    lv_obj_t *top = lv_obj_create(area);
    lv_obj_set_size(top, LV_PCT(100), 44);
    lv_obj_set_style_bg_opa(top, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_pad_all(top, 0, 0);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    alm_status_lbl = mk_label(top, LV_SYMBOL_WARNING " \xe5\x91\x8a\xe8\xad\xa6\xe7\x9b\x91\xe6\x8e\xa7", 22, CLR_TEXT);
    lv_obj_align(alm_status_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    alm_count_lbl = mk_label(top, "\xe5\x85\xb1 0 \xe6\x9d\xa1", 13, CLR_TEXT2);
    lv_obj_align(alm_count_lbl, LV_ALIGN_LEFT_MID, 200, 0);

    lv_obj_t *clr_btn = mk_btn(top, "\xe6\xb8\x85\xe7\xa9\xba\xe5\x91\x8a\xe8\xad\xa6", CLR_ERROR, CLR_CARD);
    lv_obj_align(clr_btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(clr_btn, clear_alm_click, LV_EVENT_CLICKED, NULL);

    /* 列表 */
    lv_obj_t *card = mk_card(area, LV_PCT(100), 460);
    alm_list = lv_obj_create(card);
    lv_obj_set_size(alm_list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(alm_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(alm_list, 0, 0);
    lv_obj_set_style_pad_all(alm_list, 0, 0);
    lv_obj_set_flex_flow(alm_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(alm_list, 4, 0);

    create_nav_bar(scr[NAV_ALARM]);
}

static void update_alarm() {
    if (!alm_list) return;
    static uint16_t last_alm_count = 0xFFFF;
    static uint16_t last_alm_total = 0xFFFF;
    /* 只在告警数据变化时刷新, 避免闪烁 */
    if (g_alarm_count == last_alm_total) {
        /* 检查是否有确认状态变化 */
        uint16_t un = 0;
        for (int i = 0; i < g_alarm_count; i++) if (!g_alarm_history[i].acknowledged) un++;
        if (un == last_alm_count) return;
        last_alm_count = un;
    }
    last_alm_total = g_alarm_count;
    lv_obj_clean(alm_list);

    uint16_t unacked = 0;
    for (int i = 0; i < g_alarm_count; i++) if (!g_alarm_history[i].acknowledged) unacked++;
    set_label_fmt(alm_count_lbl, "\xe5\x85\xb1 %d \xe6\x9d\xa1 (\xe6\x9c\xaa\xe7\xa1\xae\xe8\xae\xa4 %d)", g_alarm_count, unacked);

    if (g_app.alarm_active) {
        lv_label_set_text(alm_status_lbl, LV_SYMBOL_WARNING " \xe6\x9c\x89\xe6\x9c\xaa\xe7\xa1\xae\xe8\xae\xa4\xe5\x91\x8a\xe8\xad\xa6!");
        lv_obj_set_style_text_color(alm_status_lbl, CLR_ERROR, 0);
    } else {
        lv_label_set_text(alm_status_lbl, LV_SYMBOL_OK " \xe7\xb3\xbb\xe7\xbb\x9f\xe6\xad\xa3\xe5\xb8\xb8");
        lv_obj_set_style_text_color(alm_status_lbl, CLR_SUCCESS, 0);
    }

    if (g_alarm_count == 0) {
        mk_label(alm_list, "\xe6\x9a\x82\xe6\x97\xa0\xe5\x91\x8a\xe8\xad\xa6\xe8\xae\xb0\xe5\xbd\x95", 16, CLR_TEXT2);
        return;
    }

    for (int i = g_alarm_count - 1; i >= 0 && i >= g_alarm_count - 20; i--) {
        alarm_record_t *r = &g_alarm_history[i];
        lv_color_t tc = alarm_type_clr(r->type);

        lv_obj_t *row = lv_obj_create(alm_list);
        lv_obj_set_size(row, LV_PCT(100), 50);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *bar = lv_obj_create(row);
        lv_obj_set_size(bar, 4, 50);
        lv_obj_set_style_bg_color(bar, r->acknowledged ? CLR_TEXT3 : tc, 0);
        lv_obj_set_style_radius(bar, 2, 0);
        lv_obj_set_style_border_width(bar, 0, 0);
        lv_obj_align(bar, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *type_l = mk_label(row, alarm_type_str(r->type), 16, r->acknowledged ? CLR_TEXT3 : tc);
        lv_obj_align(type_l, LV_ALIGN_LEFT_MID, 16, -8);

        char det[64];
        snprintf(det, sizeof(det), "\xe5\x80\xbc: %.1f  \xe9\x98\x88\xe5\x80\xbc: %.1f  \xe6\x97\xb6\xe9\x97\xb4: %lus", r->value, r->threshold, (unsigned long)r->timestamp);
        lv_obj_t *det_l = mk_label(row, det, 11, CLR_TEXT2);
        lv_obj_align(det_l, LV_ALIGN_LEFT_MID, 16, 10);

        if (!r->acknowledged) {
            lv_obj_t *ab = mk_btn(row, "\xe7\xa1\xae\xe8\xae\xa4", CLR_PRIMARY, CLR_CARD);
            lv_obj_set_size(ab, 60, 28);
            lv_obj_align(ab, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_add_event_cb(ab, ack_click, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        }
    }
}

/* ═══════════════ 系统页面动态标签 ═══════════════ */
static lv_obj_t *sys_runtime_lbl = NULL;
static lv_obj_t *sys_memory_lbl = NULL;
static lv_obj_t *sys_data_lbl = NULL;
static lv_obj_t *sys_alarm_lbl = NULL;

/* ═══════════════════════════════════════════════
 *  系统屏幕
 * ═══════════════════════════════════════════════ */
static void create_system() {
    scr[NAV_SYSTEM] = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr[NAV_SYSTEM], CLR_BG, 0);
    lv_obj_set_style_bg_opa(scr[NAV_SYSTEM], LV_OPA_COVER, 0);
    create_status_bar(scr[NAV_SYSTEM]);

    lv_obj_t *area = lv_obj_create(scr[NAV_SYSTEM]);
    lv_obj_set_size(area, SCREEN_W, SCREEN_H - 40 - NAV_H);
    lv_obj_align(area, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_style_bg_opa(area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(area, 0, 0);
    lv_obj_set_style_pad_all(area, 12, 0);
    lv_obj_clear_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(area, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(area, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    /* 设备信息 */
    lv_obj_t *c1 = mk_card(area, 480, 200);
    lv_obj_set_flex_flow(c1, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c1, 6, 0);
    mk_label(c1, LV_SYMBOL_WIFI " \xe8\xae\xbe\xe5\xa4\x87\xe4\xbf\xa1\xe6\x81\xaf", 22, CLR_TEXT);
    mk_label(c1, "\xe8\x8a\xaf\xe7\x89\x87: ESP32-S3", 16, CLR_TEXT);
    mk_label(c1, "\xe5\xb1\x8f\xe5\xb9\x95: 1024x600 RGB LCD", 16, CLR_TEXT);
    mk_label(c1, "\xe8\xa7\xa6\xe6\x8e\xa7: GT911 \xe7\x94\xb5\xe5\xae\xb9\xe8\xa7\xa6\xe6\x91\xb8", 16, CLR_TEXT);
    mk_label(c1, "Flash: 16MB | PSRAM: 8MB", 16, CLR_TEXT);

    /* 运行状态 */
    lv_obj_t *c2 = mk_card(area, 480, 200);
    lv_obj_set_flex_flow(c2, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c2, 6, 0);
    mk_label(c2, LV_SYMBOL_CHARGE " \xe8\xbf\x90\xe8\xa1\x8c\xe7\x8a\xb6\xe6\x80\x81", 22, CLR_TEXT);
    char buf[64];
    snprintf(buf, sizeof(buf), "\xe8\xbf\x90\xe8\xa1\x8c\xe6\x97\xb6\xe9\x97\xb4: %lu \xe7\xa7\x92", millis()/1000);
    sys_runtime_lbl = mk_label(c2, buf, 16, CLR_TEXT);
    snprintf(buf, sizeof(buf), "\xe7\xa9\xba\xe9\x97\xb2\xe5\x86\x85\xe5\xad\x98: %lu bytes", (unsigned long)esp_get_free_heap_size());
    sys_memory_lbl = mk_label(c2, buf, 16, CLR_TEXT);
    snprintf(buf, sizeof(buf), "\xe6\x95\xb0\xe6\x8d\xae\xe8\xae\xb0\xe5\xbd\x95: %d / %d", g_data_count, DATA_BUFFER_SIZE);
    sys_data_lbl = mk_label(c2, buf, 16, CLR_TEXT);
    snprintf(buf, sizeof(buf), "\xe5\x91\x8a\xe8\xad\xa6\xe8\xae\xb0\xe5\xbd\x95: %d / %d", g_alarm_count, ALARM_HISTORY_MAX);
    sys_alarm_lbl = mk_label(c2, buf, 16, CLR_TEXT);

    /* 通信状态 */
    lv_obj_t *c3 = mk_card(area, 480, 160);
    lv_obj_set_flex_flow(c3, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c3, 6, 0);
    mk_label(c3, LV_SYMBOL_LOOP " \xe9\x80\x9a\xe4\xbf\xa1\xe7\x8a\xb6\xe6\x80\x81", 22, CLR_TEXT);
    mk_label(c3, LV_SYMBOL_OK " CAN \xe6\x80\xbb\xe7\xba\xbf: \xe5\xb7\xb2\xe8\xbf\x9e\xe6\x8e\xa5", 16, CLR_SUCCESS);
    mk_label(c3, LV_SYMBOL_OK " STM32H743ZIT6: \xe5\x9c\xa8\xe7\xba\xbf", 16, CLR_SUCCESS);
    {
        bool sd_ok = sd_card_mount();
        if (sd_ok) {
            uint64_t totalMB = SD.totalBytes() / (1024*1024);
            uint64_t usedMB = SD.usedBytes() / (1024*1024);
            char sd_buf[64];
            snprintf(sd_buf, sizeof(sd_buf), LV_SYMBOL_OK " SD \xe5\x8d\xa1: %lluMB (\xe5\xb7\xb2\xe7\x94\xa8 %lluMB)", totalMB, usedMB);
            mk_label(c3, sd_buf, 16, CLR_SUCCESS);
        } else {
            mk_label(c3, LV_SYMBOL_CLOSE " SD \xe5\x8d\xa1: \xe6\x9c\xaa\xe6\xa3\x80\xe6\xb5\x8b", 16, CLR_ERROR);
        }
    }

    /* 系统操作 */
    lv_obj_t *c4 = mk_card(area, 480, 160);
    lv_obj_set_flex_flow(c4, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c4, 6, 0);
    mk_label(c4, LV_SYMBOL_SETTINGS " \xe7\xb3\xbb\xe7\xbb\x9f\xe6\x93\x8d\xe4\xbd\x9c", 22, CLR_TEXT);
    mk_btn(c4, "\xe9\x87\x8d\xe5\x90\xaf\xe8\xae\xbe\xe5\xa4\x87", CLR_WARNING, CLR_CARD);
    mk_btn(c4, "\xe6\x81\xa2\xe5\xa4\x8d\xe5\x87\xba\xe5\x8e\x82", CLR_ERROR, CLR_CARD);

    create_nav_bar(scr[NAV_SYSTEM]);
}

/* ═══════════════════════════════════════════════
 *  锁屏实现
 * ═══════════════════════════════════════════════ */
static void lock_kb_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        /* 用户按下 Enter/确认 */
        uint32_t now_sec = millis() / 1000;
        /* 检查是否在锁定期内 */
        if (millis() < lock_blocked_until) {
            uint32_t rem = (lock_blocked_until - millis()) / 1000;
            char buf[48];
            snprintf(buf, sizeof(buf), "\xe5\xb7\xb2\xe9\x94\x81\xe5\xae\x9a %lus", (unsigned long)rem);
            lv_label_set_text(lock_msg_lbl, buf);
            lv_obj_set_style_text_color(lock_msg_lbl, CLR_ERROR, 0);
            lv_textarea_set_text(lock_pwd_ta, "");
            return;
        }
        const char *pw = lv_textarea_get_text(lock_pwd_ta);
        if (strcmp(pw, g_app.password) == 0) {
            /* 密码正确 */
            g_app.fail_count = 0;
            ui_lock_screen_hide();
            user_activity();
            g_app.last_unlock_ms = millis();
            Serial.println("[LOCK] Unlocked OK");
        } else {
            /* 密码错误 */
            g_app.fail_count++;
            lv_textarea_set_text(lock_pwd_ta, "");
            if (g_app.fail_count >= 5) {
                lock_blocked_until = millis() + 600000UL;  /* 10分钟 */
                lv_label_set_text(lock_msg_lbl, "\xe9\x94\x99\xe8\xaf\xaf\xe6\xac\xa1\xe6\x95\xb0\xe8\xbf\x87\xe5\xa4\x9a\xef\xbc\x8c\xe9\x94\x81\xe5\xae\x9a 10 \xe5\x88\x86\xe9\x92\x9f");
                lv_obj_set_style_text_color(lock_msg_lbl, CLR_ERROR, 0);
                g_app.fail_count = 0;
                Serial.println("[LOCK] Too many failures, locked 10min");
            } else {
                char buf[48];
                snprintf(buf, sizeof(buf), "\xe5\xaf\x86\xe7\xa0\x81\xe9\x94\x99\xe8\xaf\xaf (%d/5)", g_app.fail_count);
                lv_label_set_text(lock_msg_lbl, buf);
                lv_obj_set_style_text_color(lock_msg_lbl, CLR_ERROR, 0);
            }
        }
    } else if (code == LV_EVENT_CANCEL) {
        lv_textarea_set_text(lock_pwd_ta, "");
    }
}

void ui_lock_screen_show() {
    if (lock_overlay) return;
    Serial.println("[LOCK] Showing lock screen");
    g_app.lock_screen_active = true;

    lock_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(lock_overlay, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(lock_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(lock_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(lock_overlay, 0, 0);
    lv_obj_set_style_radius(lock_overlay, 0, 0);
    lv_obj_set_style_pad_all(lock_overlay, 0, 0);
    lv_obj_clear_flag(lock_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(lock_overlay, LV_OBJ_FLAG_CLICKABLE);

    /* ═══ 传感器卡片 (初始隐藏，触摸后显示) ═══ */
    lock_sensor_card = lv_obj_create(lock_overlay);
    lv_obj_set_size(lock_sensor_card, 960, 200);
    lv_obj_align(lock_sensor_card, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_set_style_bg_color(lock_sensor_card, lv_color_hex(0x1A1A2E), 0);
    lv_obj_set_style_bg_opa(lock_sensor_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(lock_sensor_card, RADIUS_LG, 0);
    lv_obj_set_style_border_width(lock_sensor_card, 1, 0);
    lv_obj_set_style_border_color(lock_sensor_card, lv_color_hex(0x3A3A55), 0);
    lv_obj_set_style_pad_all(lock_sensor_card, 16, 0);
    lv_obj_clear_flag(lock_sensor_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(lock_sensor_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(lock_sensor_card, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(lock_sensor_card, LV_OBJ_FLAG_HIDDEN);  /* 初始隐藏 */

    /* 4 个传感器读数 */
    const char *icons[]  = { LV_SYMBOL_WARNING, LV_SYMBOL_TINT, LV_SYMBOL_CHARGE, LV_SYMBOL_REFRESH };
    const char *names[]  = { "\xe6\xb8\xa9\xe5\xba\xa6", "\xe6\xb9\xbf\xe5\xba\xa6", "\xe5\x8e\x8b\xe5\x8a\x9b", "\xe5\x8a\xa0\xe9\x80\x9f\xe5\xba\xa6" };
    const char *units[]  = { "\xc2\xb0""C", "%RH", "Pa", "m/s\xc2\xb2" };
    lv_color_t clrs[]    = { CLR_TEMP, CLR_HUMI, CLR_PRESS, CLR_ACCEL };

    for (int i = 0; i < 4; i++) {
        lv_obj_t *item = lv_obj_create(lock_sensor_card);
        lv_obj_set_size(item, 220, 170);
        lv_obj_set_style_bg_opa(item, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(item, 0, 0);
        lv_obj_set_style_pad_all(item, 0, 0);
        lv_obj_clear_flag(item, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(item, 8, 0);

        /* 图标+名称 */
        lv_obj_t *hdr = lv_label_create(item);
        char hdr_buf[32];
        snprintf(hdr_buf, sizeof(hdr_buf), "%s %s", icons[i], names[i]);
        lv_label_set_text(hdr, hdr_buf);
        lv_obj_set_style_text_color(hdr, clrs[i], 0);
        lv_obj_set_style_text_font(hdr, &ui_font, 0);

        /* 数值 — 大字体 */
        lock_val_lbl[i] = lv_label_create(item);
        lv_label_set_text(lock_val_lbl[i], "--");
        lv_obj_set_style_text_color(lock_val_lbl[i], lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_text_font(lock_val_lbl[i], &ui_font_big, 0);

        /* 单位 */
        lv_obj_t *u = lv_label_create(item);
        lv_label_set_text(u, units[i]);
        lv_obj_set_style_text_color(u, lv_color_hex(0x808090), 0);
        lv_obj_set_style_text_font(u, &ui_font, 0);
    }

    /* ═══ 密码输入区 (初始隐藏，触摸后显示) ═══ */
    lock_pwd_area = lv_obj_create(lock_overlay);
    lv_obj_set_size(lock_pwd_area, 600, 60);
    lv_obj_align(lock_pwd_area, LV_ALIGN_TOP_MID, 0, 250);
    lv_obj_set_style_bg_opa(lock_pwd_area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(lock_pwd_area, 0, 0);
    lv_obj_set_style_pad_all(lock_pwd_area, 0, 0);
    lv_obj_clear_flag(lock_pwd_area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(lock_pwd_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(lock_pwd_area, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(lock_pwd_area, 12, 0);
    lv_obj_add_flag(lock_pwd_area, LV_OBJ_FLAG_HIDDEN);  /* 初始隐藏 */

    /* 密码输入框 */
    lock_pwd_ta = lv_textarea_create(lock_pwd_area);
    lv_obj_set_size(lock_pwd_ta, 300, 44);
    lv_textarea_set_password_mode(lock_pwd_ta, true);
    lv_textarea_set_one_line(lock_pwd_ta, true);
    lv_textarea_set_placeholder_text(lock_pwd_ta, "\xe5\xaf\x86\xe7\xa0\x81");
    lv_textarea_set_max_length(lock_pwd_ta, 31);
    lv_obj_set_style_bg_color(lock_pwd_ta, lv_color_hex(0x2A2A45), 0);
    lv_obj_set_style_radius(lock_pwd_ta, RADIUS_MD, 0);
    lv_obj_set_style_border_color(lock_pwd_ta, lv_color_hex(0x4A4A65), 0);
    lv_obj_set_style_text_color(lock_pwd_ta, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(lock_pwd_ta, &ui_font, 0);

    /* 消息标签 */
    lock_msg_lbl = lv_label_create(lock_pwd_area);
    lv_label_set_text(lock_msg_lbl, "");
    lv_obj_set_style_text_color(lock_msg_lbl, CLR_ERROR, 0);
    lv_obj_set_style_text_font(lock_msg_lbl, &ui_font, 0);

    /* ═══ 键盘 (初始隐藏，点击密码框后显示) ═══ */
    lock_kb = lv_keyboard_create(lock_overlay);
    lv_obj_set_size(lock_kb, 960, 320);
    lv_obj_align(lock_kb, LV_ALIGN_TOP_MID, 0, 280);
    lv_keyboard_set_textarea(lock_kb, lock_pwd_ta);
    lv_obj_set_style_bg_color(lock_kb, lv_color_hex(0x1A1A2E), 0);
    lv_obj_set_style_text_color(lock_kb, lv_color_hex(0xFFFFFF), 0);
    lv_obj_add_event_cb(lock_kb, lock_kb_event, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(lock_kb, LV_OBJ_FLAG_HIDDEN);  /* 初始隐藏 */

    /* 点击密码框 → 显示键盘 + 缩小信息栏 */
    lv_obj_add_event_cb(lock_pwd_ta, [](lv_event_t *e) {
        if (lock_kb) lv_obj_clear_flag(lock_kb, LV_OBJ_FLAG_HIDDEN);
        /* 缩小信息栏 */
        if (lock_sensor_card) {
            lv_obj_set_size(lock_sensor_card, 960, 120);
            lv_obj_align(lock_sensor_card, LV_ALIGN_TOP_MID, 0, 10);
        }
        if (lock_pwd_area) {
            lv_obj_align(lock_pwd_area, LV_ALIGN_TOP_MID, 0, 140);
        }
    }, LV_EVENT_FOCUSED, NULL);

    /* 点击空白区域 → 隐藏键盘 + 恢复信息栏 */
    lv_obj_add_event_cb(lock_overlay, [](lv_event_t *e) {
        if (lock_kb) lv_obj_add_flag(lock_kb, LV_OBJ_FLAG_HIDDEN);
        if (lock_sensor_card) {
            lv_obj_set_size(lock_sensor_card, 960, 200);
            lv_obj_align(lock_sensor_card, LV_ALIGN_TOP_MID, 0, 30);
        }
        if (lock_pwd_area) {
            lv_obj_align(lock_pwd_area, LV_ALIGN_TOP_MID, 0, 250);
        }
    }, LV_EVENT_CLICKED, NULL);

    /* 标记信息还未显示 */
    lock_info_shown = false;
}

void ui_lock_show_info() {
    if (lock_info_shown) return;
    if (!lock_overlay) return;

    /* 显示传感器信息卡片和密码区域 */
    if (lock_sensor_card) lv_obj_clear_flag(lock_sensor_card, LV_OBJ_FLAG_HIDDEN);
    if (lock_pwd_area)    lv_obj_clear_flag(lock_pwd_area, LV_OBJ_FLAG_HIDDEN);

    lock_info_shown = true;
    Serial.println("[LOCK] Info shown");
}

void ui_lock_screen_hide() {
    if (!lock_overlay) return;
    Serial.println("[LOCK] Hiding lock screen");
    lv_obj_del(lock_overlay);
    lock_overlay      = NULL;
    lock_sensor_card  = NULL;
    lock_pwd_area     = NULL;
    lock_kb           = NULL;
    lock_pwd_ta       = NULL;
    lock_msg_lbl      = NULL;
    lock_info_shown   = false;
    memset(lock_val_lbl, 0, sizeof(lock_val_lbl));
    g_app.lock_screen_active = false;
}

void ui_lock_update() {
    if (!lock_overlay || !lock_val_lbl[0]) return;
    static uint32_t last_lock_ms = 0;
    if (millis() - last_lock_ms < 500) return;
    last_lock_ms = millis();

    float vals[] = { g_app.temperature, g_app.humidity, g_app.pressure, g_app.acceleration };
    const char *fmts[] = { "%.1f", "%.1f", "%.0f", "%.2f" };
    for (int i = 0; i < 4; i++) {
        char buf[16];
        snprintf(buf, sizeof(buf), fmts[i], vals[i]);
        lv_label_set_text(lock_val_lbl[i], buf);
    }

    /* 更新锁定倒计时消息 */
    if (millis() < lock_blocked_until) {
        uint32_t rem = (lock_blocked_until - millis()) / 1000;
        char buf[48];
        snprintf(buf, sizeof(buf), "\xe5\xb7\xb2\xe9\x94\x81\xe5\xae\x9a %lus", (unsigned long)rem);
        lv_label_set_text(lock_msg_lbl, buf);
    }
}

void ui_check_relock() {
    if (!g_app.lock_screen_active && g_app.lock_timeout > 0 &&
        g_app.last_unlock_ms > 0 &&
        millis() - g_app.last_unlock_ms > (unsigned long)g_app.lock_timeout * 60000UL) {
        Serial.println("[LOCK] Auto-relock (timeout)");
        ui_lock_screen_show();
    }
}

/* ═══════════════════════════════════════════════
 *  数值直接输入键盘
 * ═══════════════════════════════════════════════ */
static void num_kb_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (millis() - num_kb_created_ms < 300) return;

    if (code == LV_EVENT_READY) {
        if (num_input_ctx && num_input_ctx->target) {
            lv_obj_t *kb = lv_event_get_target(e);
            if (!kb) goto cleanup;
            lv_obj_t *ta = lv_keyboard_get_textarea(kb);
            if (!ta) goto cleanup;
            float val = atof(lv_textarea_get_text(ta));
            if (val < num_input_ctx->min) val = num_input_ctx->min;
            if (val > num_input_ctx->max) val = num_input_ctx->max;
            *num_input_ctx->target = val;
            /* 更新显示 — 只显示数值+单位，不带多余后缀 */
            char buf[32];
            snprintf(buf, sizeof(buf), num_input_ctx->fmt,
                     (double)*num_input_ctx->target, num_input_ctx->unit);
            if (num_input_ctx->val_lbl)
                lv_label_set_text(num_input_ctx->val_lbl, buf);
        }
cleanup:
        if (num_kb) { lv_obj_del(num_kb); num_kb = NULL; }
        num_input_ctx = NULL;
    } else if (code == LV_EVENT_CANCEL) {
        if (num_kb) { lv_obj_del(num_kb); num_kb = NULL; }
        num_input_ctx = NULL;
    }
}

static void num_value_click(lv_event_t *e) {
    user_activity();
    if (g_app.lock_screen_active) return;
    adj_ctx_t *ctx = (adj_ctx_t *)lv_event_get_user_data(e);
    if (!ctx || !ctx->target || !ctx->val_lbl) return;
    if (!ctx->kb_enabled) return;  /* 显示设置等不需要弹键盘 */

    /* 关闭旧键盘 */
    if (num_kb) { lv_obj_del(num_kb); num_kb = NULL; }
    num_input_ctx = ctx;

    /* 用 lv_layer_top() 做浮层，不会被父级裁剪 */
    lv_obj_t *overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(overlay, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_60, 0);
    lv_obj_set_style_border_width(overlay, 0, 0);
    lv_obj_set_style_radius(overlay, 0, 0);
    lv_obj_set_style_pad_all(overlay, 0, 0);
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
    num_kb = overlay;
    num_kb_created_ms = millis();

    /* 内容卡片 — 居中，够大 */
    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_set_size(card, 600, 420);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, RADIUS_LG, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x3A3A55), 0);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 10, 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    /* 标题 */
    lv_obj_t *title = lv_label_create(card);
    char tbuf[48];
    snprintf(tbuf, sizeof(tbuf), "\xe8\xbe\x93\xe5\x85\xa5\xe6\x95\xb0\xe5\x80\xbc (%.0f ~ %.0f)",
             (double)ctx->min, (double)ctx->max);
    lv_label_set_text(title, tbuf);
    lv_obj_set_style_text_color(title, lv_color_hex(0xE0E0E0), 0);
    lv_obj_set_style_text_font(title, &ui_font, 0);

    /* 文本框 — 只显示纯数字 */
    lv_obj_t *ta = lv_textarea_create(card);
    lv_obj_set_size(ta, LV_PCT(100), 44);
    lv_textarea_set_one_line(ta, true);
    char pbuf[16];
    snprintf(pbuf, sizeof(pbuf), "%.1f", (double)*ctx->target);
    lv_textarea_set_text(ta, pbuf);
    lv_textarea_set_accepted_chars(ta, "0123456789.-");
    lv_textarea_set_max_length(ta, 16);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0x2A2A45), 0);
    lv_obj_set_style_radius(ta, RADIUS_SM, 0);
    lv_obj_set_style_border_color(ta, CLR_PRIMARY, 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(ta, &ui_font_big, 0);

    /* 键盘 — 填充剩余空间 */
    lv_obj_t *kb = lv_keyboard_create(card);
    lv_obj_set_size(kb, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(kb, 1);
    lv_keyboard_set_textarea(kb, ta);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_obj_set_style_bg_color(kb, lv_color_hex(0x252540), 0);
    lv_obj_set_style_text_color(kb, lv_color_hex(0xFFFFFF), 0);
    lv_obj_add_event_cb(kb, num_kb_event, LV_EVENT_ALL, NULL);
}

/* ═══════════════════════════════════════════════
 *  初始化 + 更新入口
 * ═══════════════════════════════════════════════ */
void ui_app_init() {
    Serial.printf("[UI] Free heap before font: %u bytes\n", esp_get_free_heap_size());

    /* 设置中文字体，fallback到LVGL默认字体(Montserrat 14，含FontAwesome符号) */
    ui_font = chinese_font_16;
    ui_font.fallback = (lv_font_t *)LV_FONT_DEFAULT;

    /* 28px 大数字字体 */
    ui_font_big = chinese_font_28;
    ui_font_big.fallback = (lv_font_t *)LV_FONT_DEFAULT;

    /* 64px 超大数值字体 */
    ui_font_huge = chinese_font_64;
    ui_font_huge.fallback = (lv_font_t *)LV_FONT_DEFAULT;

    lv_obj_set_style_bg_color(lv_scr_act(), CLR_BG, 0);
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);

    /* 只创建主页，其他页面懒加载 */
    create_home();
    scr_created[NAV_HOME] = true;
    /* 初始高亮主页图标 */
    lv_obj_set_style_text_color(nav_icons[0], CLR_PRIMARY, 0);
    lv_obj_set_style_text_color(nav_labels[0], CLR_PRIMARY, 0);
    Serial.printf("[UI] Home created, free heap: %u bytes\n", esp_get_free_heap_size());

    lv_scr_load(scr[NAV_HOME]);
    current_nav = NAV_HOME;

    /* 全局触摸监听 — 任何触摸都更新活动时间 (用于息屏唤醒检测) */
    lv_obj_add_event_cb(lv_layer_top(),
        [](lv_event_t *e) { user_activity(); },
        LV_EVENT_PRESSED, NULL);
}

/* 懒加载：首次切换到某页面时创建 */
static void ensure_screen(nav_id_t idx) {
    if (scr_created[idx]) return;
    Serial.printf("[UI] Lazy creating screen %d, free heap: %u\n", idx, esp_get_free_heap_size());
    switch (idx) {
        case NAV_HOME:      create_home();      break;
        case NAV_DASHBOARD: create_dashboard(); break;
        case NAV_SETTINGS:  create_settings();  break;
        case NAV_ALARM:     create_alarm();      break;
        case NAV_SYSTEM:    create_system();     break;
        default: break;
    }
    scr_created[idx] = true;
    Serial.printf("[UI] Screen %d created, free heap: %u\n", idx, esp_get_free_heap_size());
}

void ui_app_update() {
    /* 全局状态栏刷新（时间+WiFi信号） */
    update_status_bar();

    /* 设置面板实时写回 (始终生效，不只是在显示设置页) */
    g_app.screen_timeout = (uint16_t)_scr_timeout_f;
    g_app.brightness = (uint8_t)_brightness_f;
    if (current_nav == NAV_SETTINGS && set_cat == SET_DISPLAY) {
        ui_brightness_apply(g_app.brightness);
    }
    switch (current_nav) {
        case NAV_HOME:      update_home();      break;
        case NAV_DASHBOARD: update_dashboard(); break;
        case NAV_ALARM:     update_alarm();     break;
        case NAV_SYSTEM: {
            char buf[64];
            if (sys_runtime_lbl) {
                snprintf(buf, sizeof(buf), "\xe8\xbf\x90\xe8\xa1\x8c\xe6\x97\xb6\xe9\x97\xb4: %lu \xe7\xa7\x92", millis()/1000);
                lv_label_set_text(sys_runtime_lbl, buf);
            }
            if (sys_memory_lbl) {
                snprintf(buf, sizeof(buf), "\xe7\xa9\xba\xe9\x97\xb2\xe5\x86\x85\xe5\xad\x98: %lu bytes", (unsigned long)esp_get_free_heap_size());
                lv_label_set_text(sys_memory_lbl, buf);
            }
            if (sys_data_lbl) {
                snprintf(buf, sizeof(buf), "\xe6\x95\xb0\xe6\x8d\xae\xe8\xae\xb0\xe5\xbd\x95: %d / %d", g_data_count, DATA_BUFFER_SIZE);
                lv_label_set_text(sys_data_lbl, buf);
            }
            if (sys_alarm_lbl) {
                snprintf(buf, sizeof(buf), "\xe5\x91\x8a\xe8\xad\xa6\xe8\xae\xb0\xe5\xbd\x95: %d / %d", g_alarm_count, ALARM_HISTORY_MAX);
                lv_label_set_text(sys_alarm_lbl, buf);
            }
            break;
        }
        default: break;
    }

    /* 锁屏数值刷新 */
    ui_lock_update();
}
