# ESP32 智能储运箱控制系统

基于 Waveshare ESP32-S3-Touch-LCD-5B 的工业级智能储运箱控制系统，采用 LVGL 8.4.0 构建完整的触屏交互界面。

## 硬件平台

- **主控**：ESP32-S3 (Waveshare ESP32-S3-Touch-LCD-5B)
- **屏幕**：5寸 1024×600 触摸 IPS LCD
- **传感器**：温度、湿度、压力、加速度 (模拟)
- **执行器**：双电磁阀 (充压/泄压)、半导体空调、LED

## 功能特性

### 主页
- 4 个大号传感器卡片 (64px 数值显示)
- 解锁按钮 (三态：锁定→解锁中→已解锁)
- 设备状态栏：空调模式、双电磁阀状态、LED 开关

### 锁屏
- 三阶段交互：息屏 → 触摸显示传感器信息 → 点击密码框弹出键盘
- 密码验证解锁

### 设置系统
- 基本参数：温度/压力设定值、上下限报警
- 显示设置：亮度、息屏时间
- 安全设置：密码修改、自动锁定时间
- 数字键盘弹窗：双击数值直接输入

### 控制逻辑
- **压力控制**：设定值 ±100Pa 迟滞，双电磁阀独立控制
- **温度控制**：设定值 ±2°C 迟滞，半导体空调三模式 (制冷/制热/待机)
- **箱体状态**：LOCKED → LOCKING → UNLOCKED → UNLOCKING 状态机

## 项目结构

```
10_Monitor_App/
├── 10_Monitor_App.ino      # Arduino 主程序 (传感器模拟、控制逻辑)
├── ui_app.cpp               # UI 界面 (LVGL 页面、交互逻辑)
├── ui_app.h                 # UI 头文件
├── lvgl_v8_port.cpp/h       # LVGL 显示/触摸驱动移植
├── monitor_app.h             # 应用数据结构定义
├── waveshare_sd_card.cpp/h   # SD 卡驱动
├── chinese_font_*.c/h        # 中文字体 (16/28/48/64px)
└── esp_panel_board_custom_conf.h  # 硬件引脚配置
```

## 编译环境

- Arduino IDE 2.x
- ESP32 Board SDK 3.3.8
- LVGL 8.4.0
- ESP32_Display_Panel 1.0.0

## 编译命令

```
Board: esp32:esp32:waveshare_esp32_s3_touch_lcd_5B
PSRAM: OPI PSRAM
Flash: QIO 80MHz
```

## 开发日志

- 2026-04-27：完成主页重设计、锁屏三阶段交互、压力控制修复
- 2026-04-26：完成数字键盘弹窗、亮度控制、屏幕超时
- 2026-04-25：完成中文字体生成、基础 UI 框架
