/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_BOARD_BK7259_ROBOT_PINS_H
#define BK_OPEN_FRAMEWORK_BOARD_BK7259_ROBOT_PINS_H

/*
 * BK7259 Robot Reference Board pin abstraction.
 * Note: GPIO 40/41 are assigned to UART_NIC_SLAVE_READY / UART_NIC_MASTER_READY
 * in beken_robot, and user keys use ADC resistor ladders (GPIO 13 / GPIO 28).
 */
#define BOARD_LED1_GPIO                      (-1)
#define BOARD_LED2_GPIO                      (-1)
#define BOARD_KEY1_GPIO                      (-1)

/* 4G UART Modem (from beken_robot_128B defconfig) */
#define BOARD_MODEM_UART_ID                  1
#define BOARD_MODEM_UART_TX_GPIO             43
#define BOARD_MODEM_UART_RX_GPIO             42
#define BOARD_MODEM_POWER_ON_GPIO            38
#define BOARD_MODEM_MASTER_READY_GPIO        41
#define BOARD_MODEM_SLAVE_READY_GPIO         40

/* Power, USB Mux & SD-NAND */
#define BOARD_PIN_PERIPH_3V3                 53
#define BOARD_SD_NAND_PWR_GPIO               53
#define BOARD_PIN_USB_SW                     54
#define BOARD_USB_SW_LEVEL_USB               1

/* MIPI Display (JD9855 320x385) & Touch (CST9217) */
#define BOARD_LCD_PIN_RESET                  5
#define BOARD_LCD_PIN_BACKLIGHT              32
#define BOARD_LCD_BACKLIGHT_ACTIVE_LOW       1
#define BOARD_TP_RST_PIN                     29
#define BOARD_TP_INT_PIN                     30
#define BOARD_TP_I2C_SCL_PIN                 60
#define BOARD_TP_I2C_SDA_PIN                 64

/* Audio (PA + DMIC0) */
#define BOARD_AUDIO_PA_GPIO                  20
#define BOARD_AUDIO_PA_ACTIVE_HIGH           1
#define BOARD_AUDIO_DMIC_CLK_GPIO            50
#define BOARD_AUDIO_DMIC_DAT_GPIO            49
#define BOARD_AUDIO_DMIC_MODE                0
#define BOARD_AUDIO_CH_BITMAP                0x1U

/* Camera (MIPI CSI) */
#define BOARD_CAM_I2C_ID                     0
#define BOARD_CAM_I2C_SCL_GPIO               60
#define BOARD_CAM_I2C_SDA_GPIO               64
#define BOARD_CAM_RST_GPIO                   31
#define BOARD_CAM_XCLK_GPIO                  59
#define BOARD_CAM_PWDN_GPIO                  (-1)

/* ADC Keys, Battery, Servo & NFC */
#define BOARD_ADC_KEY1_GPIO                  13
#define BOARD_ADC_KEY2_GPIO                  28
#define BOARD_BAT_5V_DET_GPIO                55
#define BOARD_BAT_FULL_DET_GPIO              39
#define BOARD_BAT_ADC_CHAN                   12
#define BOARD_NFC_UART_ID                    2
#define BOARD_NFC_UART_RX_GPIO               35
#define BOARD_NFC_UART_TX_GPIO               36
#define BOARD_NFC_INT_GPIO                   37
#define BOARD_SERVO_PAN_PWM                  0
#define BOARD_SERVO_PAN_GPIO                 23
#define BOARD_SERVO_TILT_PWM                 1
#define BOARD_SERVO_TILT_GPIO                22

#endif /* BK_OPEN_FRAMEWORK_BOARD_BK7259_ROBOT_PINS_H */
