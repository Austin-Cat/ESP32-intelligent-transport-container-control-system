/**
 * 恒温恒压运输存储箱 - 显控终端
 * ESP32-S3-Touch-LCD-5B (1024x600) | LVGL v8 | HyperOS 扁平化设计
 *
 * 基于微雪官方 SDK (ESP32_Display_Panel + lvgl_v8_port)
 * 直接用 Arduino IDE 编译烧录
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_display_panel.hpp>
#include <lvgl.h>
#include "lvgl_v8_port.h"
#include "ui_app.h"
#include "waveshare_sd_card.h"

using namespace esp_panel::drivers;
using namespace esp_panel::board;

/* ═══════════════════════════════════════════════════
 *  全局状态 (在 ui_app.cpp 中也使用)
 * ═══════════════════════════════════════════════════ */
app_state_t g_app;

/* 数据环形缓冲 */
data_record_t g_data_buffer[DATA_BUFFER_SIZE];
uint16_t g_data_head  = 0;
uint16_t g_data_count = 0;

/* 告警历史 */
alarm_record_t g_alarm_history[ALARM_HISTORY_MAX];
uint16_t g_alarm_count = 0;

/* 模拟目标值 (缓升缓降用) */
static float sim_target_temp  = 22.0f;
static float sim_target_humi  = 55.0f;
static float sim_target_press = 2500.0f;
static float sim_target_accel = 0.5f;
static uint32_t sim_tick = 0;

/* 开箱压力目标 — 泄压到充压阈值以下 */
static const float BOX_UNLOCK_TARGET = 800.0f;

/* 定时器 */
static unsigned long last_data_ms = 0;
static unsigned long last_ui_ms   = 0;
static unsigned long last_wifi_ms = 0;

Board *board = nullptr;

/* 来自 ui_app.cpp */
extern unsigned long last_user_activity_ms;

/* ═══════════════════════════════════════════════════
 *  随机浮点
 * ═══════════════════════════════════════════════════ */
static float randf() { return (float)esp_random() / (float)UINT32_MAX; }
static float randf_range(float a, float b) { return a + randf() * (b - a); }

/* ═══════════════════════════════════════════════════
 *  传感器数据模拟 (缓升缓降)
 * ═══════════════════════════════════════════════════ */
void app_data_simulate()
{
    sim_tick++;

    /* 每30秒切换温度/湿度/加速度目标 */
    if (sim_tick % 30 == 0) {
        sim_target_temp  = g_app.temp_setpoint  + randf_range(-3.0f, 3.0f);
        sim_target_humi  = 55.0f + randf_range(-10.0f, 10.0f);
        sim_target_accel = 1.0f  + randf_range(-0.3f, 0.3f);
    }

    /* ── 开箱状态机：控制压力目标 ── */
    switch (g_app.box_state) {
        case BOX_LOCKED:
            /* 正常运行，压力围绕设定值波动 */
            sim_target_press = g_app.press_setpoint + randf_range(-30.0f, 30.0f);
            break;
        case BOX_UNLOCKING:
            sim_target_press = BOX_UNLOCK_TARGET;
            if (g_app.pressure <= BOX_UNLOCK_TARGET + 80.0f)
                g_app.box_state = BOX_UNLOCKED;
            break;
        case BOX_UNLOCKED:
            sim_target_press = BOX_UNLOCK_TARGET;
            break;
        case BOX_LOCKING:
            sim_target_press = g_app.press_setpoint;
            if (g_app.pressure >= g_app.press_setpoint - 50.0f)
                g_app.box_state = BOX_LOCKED;
            break;
    }

    /* ── 双电磁阀控制 (以设定值为中心，±100Pa回差) ── */
    if (g_app.box_state == BOX_LOCKED) {
        float sp = g_app.press_setpoint;
        float hyst = 100.0f;
        if (g_app.pressure < sp - hyst)
            g_app.valve_state = VALVE_CHARGING;   /* 充压阀开启 */
        else if (g_app.pressure > sp + hyst)
            g_app.valve_state = VALVE_RELEASING;  /* 泄压阀开启 */
        else
            g_app.valve_state = VALVE_ALL_CLOSED;
    } else if (g_app.box_state == BOX_UNLOCKING) {
        g_app.valve_state = VALVE_RELEASING;  /* 排气降压 */
    } else if (g_app.box_state == BOX_LOCKING) {
        g_app.valve_state = VALVE_CHARGING;   /* 充气升压 */
    } else {
        /* BOX_UNLOCKED: 电磁阀全关 */
        g_app.valve_state = VALVE_ALL_CLOSED;
    }

    /* ── 温度控制：半导体空调 (以设定值为中心，±2℃回差) ── */
    {
        float sp = g_app.temp_setpoint;
        float hyst = 2.0f;  /* 回差 */
        if (g_app.temperature > sp + hyst) {
            g_app.ac_mode = AC_COOLING;
        } else if (g_app.temperature < sp - hyst) {
            g_app.ac_mode = AC_HEATING;
        }
        /* 制冷到设定值以下停止 */
        if (g_app.ac_mode == AC_COOLING && g_app.temperature <= sp)
            g_app.ac_mode = AC_STANDBY;
        /* 制热到设定值以上停止 */
        if (g_app.ac_mode == AC_HEATING && g_app.temperature >= sp)
            g_app.ac_mode = AC_STANDBY;
    }

    /* 缓升缓降 */
    g_app.temperature  += (sim_target_temp  - g_app.temperature)  * 0.02f;
    g_app.humidity     += (sim_target_humi  - g_app.humidity)     * 0.02f;
    /* 压力：电磁阀开启时快速调整，关闭时慢速漂移 */
    {
        float press_rate = (g_app.valve_state != VALVE_ALL_CLOSED) ? 0.12f : 0.03f;
        g_app.pressure += (sim_target_press - g_app.pressure) * press_rate;
    }
    g_app.acceleration += (sim_target_accel - g_app.acceleration) * 0.02f;

    /* 空调效果模拟：制冷/制热时温度额外偏移 */
    if (g_app.ac_mode == AC_COOLING)  g_app.temperature -= 0.05f;
    if (g_app.ac_mode == AC_HEATING)  g_app.temperature += 0.05f;

    /* 噪声 */
    g_app.temperature  += randf_range(-0.1f, 0.1f);
    g_app.humidity     += randf_range(-0.3f, 0.3f);
    g_app.pressure     += randf_range(-5.0f, 5.0f);
    g_app.acceleration += randf_range(-0.02f, 0.02f);

    /* 偶尔抖动 */
    if (randf() < 0.05f) g_app.temperature += randf_range(-0.5f, 0.5f);
    if (randf() < 0.03f) g_app.pressure    += randf_range(-20.0f, 20.0f);

    /* 限幅 */
    g_app.temperature  = constrain(g_app.temperature, -10.0f, 50.0f);
    g_app.humidity     = constrain(g_app.humidity, 0.0f, 100.0f);
    g_app.pressure     = constrain(g_app.pressure, 0.0f, 10000.0f);
    g_app.acceleration = constrain(g_app.acceleration, 0.0f, 10.0f);

    /* 趋势 */
    g_app.temp_trend  = (sim_target_temp  - g_app.temperature)  * 0.1f;
    g_app.humi_trend  = (sim_target_humi  - g_app.humidity)     * 0.1f;
    g_app.press_trend = (sim_target_press - g_app.pressure)     * 0.01f;
    g_app.accel_trend = (sim_target_accel - g_app.acceleration) * 0.1f;

    /* 三轴模拟 */
    float ax = randf_range(-0.2f, 0.2f);
    float ay = randf_range(-0.2f, 0.2f);
    float az = 1.0f + randf_range(-0.1f, 0.1f);
    g_app.acceleration = sqrtf(ax*ax + ay*ay + az*az);
    g_app.acceleration = constrain(g_app.acceleration, 0.0f, 10.0f);

    /* 电池模拟 (缓慢下降) */
    if (sim_tick % 60 == 0 && g_app.battery_pct > 0)
        g_app.battery_pct--;
    if (g_app.battery_pct > 80)
        g_app.charge_state = CHARGE_FULL;
    else if (g_app.battery_pct > 20)
        g_app.charge_state = CHARGE_NONE;
    else
        g_app.charge_state = CHARGE_NONE;
}

/* ═══════════════════════════════════════════════════
 *  控制逻辑
 * ═══════════════════════════════════════════════════ */
void app_data_control_logic()
{
    /* 风扇：温度偏离设定值时开启 */
    g_app.fan_on = (g_app.temperature > g_app.temp_setpoint + 1.0f) ||
                   (g_app.temperature < g_app.temp_setpoint - 1.0f);
    /* 压缩机/加热器由空调模式决定 */
    g_app.compressor_on = (g_app.ac_mode == AC_COOLING);
    g_app.heater_on     = (g_app.ac_mode == AC_HEATING);
}

/* ═══════════════════════════════════════════════════
 *  告警检测
 * ═══════════════════════════════════════════════════ */
static uint32_t last_alarm_time[5] = {0};

void app_alarm_check()
{
    struct { float val, thr; uint8_t type; } checks[] = {
        { g_app.temperature, g_app.temp_high,  0 },
        { g_app.temperature, g_app.temp_low,   1 },
        { g_app.pressure,    g_app.press_high,  2 },
        { g_app.pressure,    g_app.press_low,   3 },
        { g_app.acceleration, g_app.accel_limit, 4 },
    };
    bool triggered[] = {
        g_app.temperature > g_app.temp_high,
        g_app.temperature < g_app.temp_low,
        g_app.pressure    > g_app.press_high,
        g_app.pressure    < g_app.press_low,
        g_app.acceleration > g_app.accel_limit,
    };

    for (int i = 0; i < 5; i++) {
        if (triggered[i]) {
            if (sim_tick - last_alarm_time[i] >= 30) {
                last_alarm_time[i] = sim_tick;
                if (g_alarm_count < ALARM_HISTORY_MAX) {
                    alarm_record_t *r = &g_alarm_history[g_alarm_count++];
                    r->type = checks[i].type;
                    r->timestamp = sim_tick;
                    r->value = checks[i].val;
                    r->threshold = checks[i].thr;
                    r->acknowledged = false;
                }
            }
        }
    }
    g_app.alarm_active = false;

    /* 检查是否有未确认告警 */
    for (int i = 0; i < g_alarm_count; i++) {
        if (!g_alarm_history[i].acknowledged) {
            g_app.alarm_active = true;
            break;
        }
    }
}

/* ═══════════════════════════════════════════════════
 *  WiFi 管理
 * ═══════════════════════════════════════════════════ */
void app_wifi_manage()
{
    if (g_app.wifi_enabled && !g_app.wifi_connected) {
        /* 尝试连接 */
        if (WiFi.status() != WL_CONNECTED) {
            WiFi.begin(g_app.wifi_ssid, g_app.wifi_pass);
        }
    }
    if (!g_app.wifi_enabled && g_app.wifi_connected) {
        WiFi.disconnect();
        g_app.wifi_connected = false;
        g_app.wifi_rssi = 0;
    }
    /* 更新状态 */
    if (g_app.wifi_enabled) {
        bool connected = (WiFi.status() == WL_CONNECTED);
        if (connected != g_app.wifi_connected) {
            g_app.wifi_connected = connected;
            if (connected) {
                g_app.wifi_rssi = WiFi.RSSI();
            }
        }
        if (connected) {
            g_app.wifi_rssi = WiFi.RSSI();
        }
    }
}

/* ═══════════════════════════════════════════════════
 *  数据记录
 * ═══════════════════════════════════════════════════ */
void app_data_record()
{
    data_record_t *rec = &g_data_buffer[g_data_head];
    rec->timestamp    = millis() / 1000;
    rec->temperature  = g_app.temperature;
    rec->humidity     = g_app.humidity;
    rec->pressure     = g_app.pressure;
    rec->acceleration = g_app.acceleration;
    g_data_head = (g_data_head + 1) % DATA_BUFFER_SIZE;
    if (g_data_count < DATA_BUFFER_SIZE) g_data_count++;

    /* 写入 SD 卡 */
    static uint16_t sd_idx = 0;
    char csv[96];
    snprintf(csv, sizeof(csv), "%u,%lu,%.2f,%.2f,%.2f,%.3f\n",
        ++sd_idx, (unsigned long)rec->timestamp,
        rec->temperature, rec->humidity, rec->pressure, rec->acceleration);
    appendFile(SD, "/data.csv", csv);
}

/* ═══════════════════════════════════════════════════
 *  setup()
 * ═══════════════════════════════════════════════════ */
void setup()
{
    Serial.begin(115200);
    Serial.println("=== 恒温恒压监控终端 v1.0 ===");

    /* ── 初始化 WiFi ── */
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    delay(100);

    /* ── 初始化板级硬件 ── */
    Serial.printf("Free heap at boot: %u bytes\n", esp_get_free_heap_size());
    Serial.println("Initializing board...");
    board = new Board();
    board->init();
    Serial.printf("Free heap after board init: %u bytes\n", esp_get_free_heap_size());

#if LVGL_PORT_AVOID_TEARING_MODE
    auto lcd = board->getLCD();
    lcd->configFrameBufferNumber(LVGL_PORT_DISP_BUFFER_NUM);
#if ESP_PANEL_DRIVERS_BUS_ENABLE_RGB && CONFIG_IDF_TARGET_ESP32S3
    auto lcd_bus = lcd->getBus();
    if (lcd_bus->getBasicAttributes().type == ESP_PANEL_BUS_TYPE_RGB) {
        static_cast<BusRGB *>(lcd_bus)->configRGB_BounceBufferSize(lcd->getFrameWidth() * 10);
    }
#endif
#endif
    assert(board->begin());

    /* ── 初始化背光 PWM (LEDC) ── */
    Serial.println("Initializing backlight PWM...");
    ui_brightness_init();

    /* ── 初始化 SD 卡 ── */
    Serial.println("Initializing SD card...");
    {
        /* 直接创建 CH422G 实例，与 03_SD_Test 示例一致 */
        esp_expander::CH422G *sd_exp = new esp_expander::CH422G(
            EXAMPLE_I2C_SCL_PIN, EXAMPLE_I2C_SDA_PIN, EXAMPLE_I2C_ADDR);
        sd_exp->init();
        sd_exp->begin();
        sd_exp->multiPinMode(SD_CS, OUTPUT);
        sd_exp->digitalWrite(SD_CS, LOW);   /* 拉低 CS 使能 SD 卡 */
        Serial.printf("[SD] CS pin (EXIO%d) pulled LOW\n", SD_CS);

        SPI.setHwCs(false);
        SPI.begin(SD_CLK, SD_MISO, SD_MOSI, SD_SS);
        Serial.printf("[SD] SPI begun: CLK=%d MISO=%d MOSI=%d SS=%d\n",
            SD_CLK, SD_MISO, SD_MOSI, SD_SS);

        if (SD.begin(SD_SS)) {
            Serial.printf("[SD] Card mounted! Type: %d\n", SD.cardType());
            Serial.printf("[SD] Total: %lluMB, Used: %lluMB\n",
                SD.totalBytes()/(1024*1024), SD.usedBytes()/(1024*1024));
            if (!SD.exists("/data.csv")) {
                writeFile(SD, "/data.csv", "idx,timestamp,temp,humi,press,accel\n");
            }
        } else {
            Serial.println("[SD] Card mount FAILED");
        }
    }

    /* ── 初始化 LVGL 移植层 ── */
    Serial.println("Initializing LVGL...");
    lvgl_port_init(board->getLCD(), board->getTouch());
    Serial.printf("Free heap after LVGL init: %u bytes\n", esp_get_free_heap_size());

    /* ── 初始化应用状态 ── */
    memset(&g_app, 0, sizeof(g_app));
    g_app.temperature    = 20.0f;
    g_app.humidity       = 50.0f;
    g_app.pressure       = 2500.0f;
    g_app.acceleration   = 0.3f;
    g_app.temp_high      = 25.0f;
    g_app.temp_low       = 15.0f;
    g_app.press_high     = 3500.0f;
    g_app.press_low      = 2000.0f;
    g_app.accel_limit    = 8.0f;
    g_app.temp_setpoint  = 20.0f;
    g_app.press_setpoint = 2750.0f;
    g_app.press_charge_threshold  = 2000.0f;  /* 充压阈值 */
    g_app.press_release_threshold = 3500.0f;  /* 泄压阈值 */
    g_app.screen_timeout = 10;
    g_app.lock_timeout   = 5;
    g_app.brightness     = 80;
    g_app.screen_on      = true;
    g_app.lock_screen_active = false;
    g_app.last_unlock_ms = 0;
    g_app.led_on         = true;
    g_app.dash_mode      = DASH_MULTI;
    g_app.box_state      = BOX_LOCKED;
    g_app.ac_mode        = AC_STANDBY;
    g_app.valve_state    = VALVE_ALL_CLOSED;
    g_app.battery_pct    = 85;
    g_app.charge_state   = CHARGE_NONE;
    strcpy(g_app.password, "123456");

    /* ── 创建 UI ── */
    Serial.println("Creating UI...");
    lvgl_port_lock(-1);
    ui_app_init();
    lvgl_port_unlock();

    Serial.println("System ready!");
}

/* ═══════════════════════════════════════════════════
 *  loop()
 * ═══════════════════════════════════════════════════ */
void loop()
{
    unsigned long now = millis();

    /* ── 数据任务: 1秒 ── */
    if (now - last_data_ms >= 1000) {
        last_data_ms = now;
        app_data_simulate();
        app_data_control_logic();
        app_alarm_check();
        app_data_record();
    }

    /* ── WiFi任务: 5秒 ── */
    if (now - last_wifi_ms >= 5000) {
        last_wifi_ms = now;
        app_wifi_manage();
    }

    /* ── UI任务: 200ms ── */
    if (now - last_ui_ms >= 200) {
        last_ui_ms = now;
        lvgl_port_lock(-1);
        ui_app_update();
        lvgl_port_unlock();
    }

    /* ── 自动息屏 + 锁屏 ── */
    if (g_app.screen_timeout > 0 && g_app.screen_on && !g_app.lock_screen_active) {
        if (millis() - last_user_activity_ms > (unsigned long)g_app.screen_timeout * 60000UL) {
            Serial.println("[SYS] Screen off (auto timeout)");
            ui_backlight_off();
        }
    }
    /* 触摸唤醒：检测到触摸 → 开背光 + 显示锁屏 */
    if (!g_app.screen_on) {
        lv_indev_t *indev = lv_indev_get_act();
        if (indev) {
            Serial.println("[SYS] Screen on (touch detected)");
            ui_backlight_on();
            lvgl_port_lock(-1);
            ui_lock_screen_show();
            lvgl_port_unlock();
        }
    }
    /* 锁屏状态下触摸 → 显示传感器信息 */
    if (g_app.screen_on && g_app.lock_screen_active && !lock_info_shown) {
        lv_indev_t *indev = lv_indev_get_act();
        if (indev) {
            lvgl_port_lock(-1);
            ui_lock_show_info();
            ui_lock_update();
            lvgl_port_unlock();
        }
    }

    /* 自动锁定 (解锁后超过 lock_timeout 分钟) */
    lvgl_port_lock(-1);
    ui_check_relock();
    lvgl_port_unlock();

    /* ── 密码锁定检查 ── */
    if (g_app.locked) {
        unsigned long now_sec = millis() / 1000;
        if (now_sec >= g_app.lock_until) {
            g_app.locked = false;
            g_app.fail_count = 0;
            Serial.println("Lock expired");
        }
    }

    delay(10);
}
