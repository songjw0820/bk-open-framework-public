/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_BOARD_BK7259_QFN128B_EVB_V1_PINS_H
#define BK_OPEN_FRAMEWORK_BOARD_BK7259_QFN128B_EVB_V1_PINS_H

/*
 * BK7259 QFN128B EVB v1.0 pin abstraction.
 * Verified against SCH-BK7259_QFN128B_12.3X12.3_EVB_V1.0.pdf (Sheets 1, 3, 4, 5).
 */
#define BOARD_LED1_GPIO                      (-1)
#define BOARD_LED2_GPIO                      (-1)
#define BOARD_KEY1_GPIO                      (-1)

/* USB-A Host VBUS enable (Sheet 1 Pin 26 P32/DVP_D0 -> UVC_ON, Sheet 4 USB-A) */
#define BOARD_USB_VBUS_GPIO                  (32)

/* MIPI DSI LCD FPC1 (Sheet 1 Pin 82 P55 -> R116 0R -> DSI_RST -> FPC1 Pin 4 RESX) */
#define BOARD_LCD_PIN_RESET                  (55)
/* MIPI/RGB Backlight PWM (Sheet 1 Pin 128 P7 -> R82 0R -> P7/BL -> R75 0R -> FPC1 Pin 37 LEDPWM) */
#define BOARD_LCD_PIN_BACKLIGHT              (7)
#define BOARD_LCD_BACKLIGHT_ACTIVE_LOW       (0)

/* Touch GT911: same pinout as SDK lvgl/widgets_v9 on this EVB
 * SCL=GPIO0, SDA=GPIO1, RST=GPIO5, INT=GPIO6 */
#define BOARD_TP_I2C_SCL_GPIO                (0)
#define BOARD_TP_I2C_SDA_GPIO                (1)
#define BOARD_TP_RST_GPIO                    (5)
#define BOARD_TP_INT_GPIO                    (6)

#endif /* BK_OPEN_FRAMEWORK_BOARD_BK7259_QFN128B_EVB_V1_PINS_H */
