// Life Puck pin map (docs/FIRMWARE-DESIGN.md, docs/firmware-re-notes.md Q1).
#pragma once

#define BOARD_PIN_POWER_HOLD   7    // output, high = stay powered (latch)
#define BOARD_PIN_BUTTON       10   // input, no pulls, 1 = pressed

#define BOARD_LCD_H_RES        240
#define BOARD_LCD_V_RES        240
#define BOARD_PIN_LCD_MOSI     3
#define BOARD_PIN_LCD_SCLK     5
#define BOARD_PIN_LCD_DC       6
#define BOARD_PIN_LCD_CS       (-1) // none
#define BOARD_PIN_LCD_RST      (-1) // none (software reset)
#define BOARD_LCD_PCLK_HZ      (80 * 1000 * 1000)
#define BOARD_LCD_DRAW_LINES   40   // 2 x 240x40-line DMA buffers (2 x 19,200 B; Phase 3.1, A13: half the strips)

#define BOARD_PIN_BACKLIGHT    2    // LEDC low-speed ch 0, timer 0, 5 kHz, 10-bit
#define BOARD_BL_FREQ_HZ       5000

#define BOARD_PIN_TOUCH_SDA    1
#define BOARD_PIN_TOUCH_SCL    0
#define BOARD_TOUCH_I2C_HZ     100000
#define BOARD_PIN_TOUCH_INT    9    // input, polled, no ISR (also the BOOT strap)

#define BOARD_BATT_ADC_GPIO    4    // ADC1 channel 4, 2.5 dB
#define BOARD_PIN_CHARGING     20   // input, low = charging (probable)
