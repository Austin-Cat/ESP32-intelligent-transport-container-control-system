/**
 * @file ui_app.h
 * @brief 恒温恒压监控终端 UI 定义
 *
 * 1024x600 | LVGL v8 | HyperOS 扁平化
 */
#ifndef UI_APP_H
#define UI_APP_H

#include <lvgl.h>

/* ── 屏幕 ── */
#define SCREEN_W  1024
#define SCREEN_H  600

/* ── HyperOS 色彩 ── */
#define CLR_BG          lv_color_hex(0xF5F5F5)
#define CLR_CARD        lv_color_hex(0xFFFFFF)
#define CLR_PRIMARY     lv_color_hex(0x0071E3)
#define CLR_TEXT        lv_color_hex(0x1D1D1F)
#define CLR_TEXT2       lv_color_hex(0x86868B)
#define CLR_TEXT3       lv_color_hex(0xAEAEB2)
#define CLR_BORDER      lv_color_hex(0xE5E5E5)
#define CLR_DIVIDER     lv_color_hex(0xF0F0F0)
#define CLR_SUCCESS     lv_color_hex(0x34C759)
#define CLR_WARNING     lv_color_hex(0xFF9500)
#define CLR_ERROR       lv_color_hex(0xFF3B30)
#define CLR_INFO        lv_color_hex(0x007AFF)

/* 传感器专属色 */
#define CLR_TEMP        lv_color_hex(0xFF6B35)
#define CLR_HUMI        lv_color_hex(0x5AC8FA)
#define CLR_PRESS       lv_color_hex(0xAF52DE)
#define CLR_ACCEL       lv_color_hex(0x30D158)
#define CLR_TEMP_BG     lv_color_hex(0xFFF3ED)
#define CLR_HUMI_BG     lv_color_hex(0xEAF6FF)
#define CLR_PRESS_BG    lv_color_hex(0xF5EDFF)
#define CLR_ACCEL_BG    lv_color_hex(0xEDFBEF)

/* ── 圆角 ── */
#define RADIUS_SM  8
#define RADIUS_MD  12
#define RADIUS_LG  16

/* ── 导航 ── */
#define NAV_COUNT  5
#define NAV_H      56
#define STATUS_H   40

typedef enum {
    NAV_HOME = 0,
    NAV_DASHBOARD,
    NAV_SETTINGS,
    NAV_ALARM,
    NAV_SYSTEM,
} nav_id_t;

/* ── 仪表盘模式 ── */
typedef enum {
    DASH_MULTI = 0,
    DASH_SINGLE_TEMP,
    DASH_SINGLE_HUMI,
    DASH_SINGLE_PRESS,
    DASH_SINGLE_ACCEL,
} dash_mode_t;

/* ── 设置分类 ── */
typedef enum {
    SET_BASIC = 0,
    SET_ALARM,
    SET_SECURITY,
    SET_DISPLAY,
    SET_WIFI,
    SET_STORAGE,
    SET_SYSTEM,
    SET_COUNT,
} setting_cat_t;

/* ── 开箱状态机 ── */
typedef enum {
    BOX_LOCKED = 0,     /* 已锁定 — 按钮显示"开箱" */
    BOX_UNLOCKING,      /* 解锁中 — 压力正在下降 */
    BOX_UNLOCKED,       /* 已解锁 — 按钮显示"锁定" */
    BOX_LOCKING,        /* 锁定中 — 压力正在上升 */
} box_state_t;

/* ── 电磁阀状态 ── */
typedef enum {
    VALVE_ALL_CLOSED = 0,  /* 两阀均关 */
    VALVE_CHARGING,        /* 充压阀开启 (电磁阀1) */
    VALVE_RELEASING,       /* 泄压阀开启 (电磁阀2) */
} valve_state_t;

/* ── 空调工作模式 ── */
typedef enum {
    AC_STANDBY = 0,    /* 待机 */
    AC_COOLING,        /* 制冷 */
    AC_HEATING,        /* 制热 */
} ac_mode_t;

/* ── 充电状态 ── */
typedef enum {
    CHARGE_NONE = 0,   /* 未充电 */
    CHARGE_CHARGING,   /* 充电中 */
    CHARGE_FULL,       /* 已充满 */
} charge_state_t;

/* ── 应用状态 ── */
typedef struct {
    float temperature, humidity, pressure, acceleration;
    float ax, ay, az;
    bool compressor_on, fan_on, heater_on, led_on;
    float temp_high, temp_low, press_high, press_low, accel_limit;
    float temp_setpoint, press_setpoint;
    uint16_t screen_timeout, lock_timeout;
    uint8_t brightness;
    char password[32];
    uint8_t fail_count;
    bool locked;
    uint32_t lock_until;
    bool screen_on;            /* backlight on/off */
    bool lock_screen_active;   /* lock overlay visible */
    uint32_t last_unlock_ms;   /* for auto-relock */
    dash_mode_t dash_mode;
    bool alarm_active;
    float temp_trend, humi_trend, press_trend, accel_trend;
    /* WiFi */
    bool wifi_enabled;
    bool wifi_connected;
    char wifi_ssid[64];
    char wifi_pass[64];
    int8_t wifi_rssi;
    /* 开箱/锁定状态机 */
    box_state_t box_state;
    /* 空调 */
    ac_mode_t ac_mode;         /* 空调工作模式 */
    /* 电磁阀 */
    valve_state_t valve_state;  /* 双阀状态 */
    /* 电池 */
    uint8_t battery_pct;       /* 电量百分比 */
    charge_state_t charge_state; /* 充电状态 */
    /* 压力控制阈值 */
    float press_charge_threshold;  /* 充压阈值 (低于此值开充压阀) */
    float press_release_threshold; /* 泄压阈值 (高于此值开泄压阀) */
} app_state_t;

/* ── 告警记录 ── */
typedef struct {
    uint8_t type;      // 0=温高 1=温低 2=压高 3=压低 4=加速
    uint32_t timestamp;
    float value, threshold;
    bool acknowledged;
} alarm_record_t;

/* ── 数据记录 ── */
typedef struct {
    uint32_t timestamp;
    float temperature, humidity, pressure, acceleration;
} data_record_t;

#define DATA_BUFFER_SIZE  256
#define ALARM_HISTORY_MAX 100

/* ── 全局声明 ── */
extern app_state_t g_app;
extern data_record_t g_data_buffer[];
extern uint16_t g_data_head, g_data_count;
extern alarm_record_t g_alarm_history[];
extern uint16_t g_alarm_count;

/* ── 当前导航 ── */
extern nav_id_t current_nav;

/* ── UI 函数 ── */
void ui_app_init();
void ui_app_update();

/* ── 亮度控制 ── */
void ui_brightness_init();
void ui_brightness_apply(uint8_t pct);
void ui_backlight_on();
void ui_backlight_off();

/* ── 锁屏 ── */
void ui_lock_screen_show();
void ui_lock_screen_hide();
void ui_lock_show_info();     /* 显示锁屏传感器信息+密码框 */
void ui_lock_update();
extern bool lock_info_shown;  /* 锁屏信息是否已显示 */
void ui_check_relock();

/* ── 告警类型文字 ── */
inline const char* alarm_type_str(uint8_t t) {
    switch(t) {
        case 0: return "温度超上限";
        case 1: return "温度低于下限";
        case 2: return "压力超上限";
        case 3: return "压力低于下限";
        case 4: return "加速度超限";
        default: return "未知";
    }
}
inline lv_color_t alarm_type_clr(uint8_t t) {
    switch(t) {
        case 0: return CLR_ERROR;
        case 1: return CLR_INFO;
        case 2: case 3: return CLR_WARNING;
        case 4: return CLR_ERROR;
        default: return CLR_TEXT3;
    }
}

#endif
