/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_BOARD_BK7258_AI_KIT_PINS_H
#define BK_OPEN_FRAMEWORK_BOARD_BK7258_AI_KIT_PINS_H

/*
 * Verified pin definitions for BK7258-AI-Kit
 * Source: AIDK_AI玩具开发板_原理图.pdf (BK7258 AI Demo REV V1.0, 2025-03-17)
 */

/* UART0 (CH340E USB-UART / Console / Download) */
#define BK7258_AI_KIT_UART0_RX_GPIO          10
#define BK7258_AI_KIT_UART0_TX_GPIO          11

/* UART1 (MFRC522 NFC / CN1 Expansion) */
#define BK7258_AI_KIT_UART1_TX_GPIO          0
#define BK7258_AI_KIT_UART1_RX_GPIO          1

/* I2C1 (SC7A20HTR G-Sensor) */
#define BK7258_AI_KIT_I2C1_SCL_GPIO          20
#define BK7258_AI_KIT_I2C1_SDA_GPIO          21
#define BK7258_AI_KIT_GSENSOR_INT1_GPIO      48

/* I2C2 (DVP Camera SCCB & Capacitive Touch CN5) */
#define BK7258_AI_KIT_I2C2_SCL_GPIO          42
#define BK7258_AI_KIT_I2C2_SDA_GPIO          43
#define BK7258_AI_KIT_TP_INT_GPIO            46
#define BK7258_AI_KIT_TP_CS_GPIO             47

/* Dual QSPI 160x160 LCD */
#define BK7258_AI_KIT_LCD1_CLK_GPIO          2
#define BK7258_AI_KIT_LCD1_CS_GPIO           3
#define BK7258_AI_KIT_LCD1_D0_GPIO           4
#define BK7258_AI_KIT_LCD1_D1_GPIO           5
#define BK7258_AI_KIT_LCD1_D2_GPIO           6
#define BK7258_AI_KIT_LCD1_D3_GPIO           7
#define BK7258_AI_KIT_LCD2_CLK_GPIO          22
#define BK7258_AI_KIT_LCD2_CS_GPIO           23
#define BK7258_AI_KIT_LCD2_D0_GPIO           24
#define BK7258_AI_KIT_LCD_BL_PWM_GPIO        25
#define BK7258_AI_KIT_LCD_TE_GPIO            44
#define BK7258_AI_KIT_LCD_RST_GPIO           45

/* DVP Camera (24-pin H1) */
#define BK7258_AI_KIT_DVP_MCLK_GPIO          27
#define BK7258_AI_KIT_DVP_RST_GPIO           28
#define BK7258_AI_KIT_DVP_PCLK_GPIO          29
#define BK7258_AI_KIT_DVP_HSYNC_GPIO         30
#define BK7258_AI_KIT_DVP_VSYNC_GPIO         31
#define BK7258_AI_KIT_DVP_D0_GPIO            32
#define BK7258_AI_KIT_DVP_D1_GPIO            33
#define BK7258_AI_KIT_DVP_D2_GPIO            34
#define BK7258_AI_KIT_DVP_D3_GPIO            35
#define BK7258_AI_KIT_DVP_D4_GPIO            36
#define BK7258_AI_KIT_DVP_D5_GPIO            37
#define BK7258_AI_KIT_DVP_D6_GPIO            38
#define BK7258_AI_KIT_DVP_D7_GPIO            39
#define BK7258_AI_KIT_DVP_PWR_CTL_GPIO       49

/* SD NAND (1GB, 4-bit SDIO) */
#define BK7258_AI_KIT_SD_CLK_GPIO            14
#define BK7258_AI_KIT_SD_CMD_GPIO            15
#define BK7258_AI_KIT_SD_D0_GPIO             16
#define BK7258_AI_KIT_SD_D1_GPIO             17
#define BK7258_AI_KIT_SD_D2_GPIO             18
#define BK7258_AI_KIT_SD_D3_GPIO             19

/* Audio PA (HT6873) */
#define BK7258_AI_KIT_PA_MUTE_GPIO           50

/* NFC (MFRC522) */
#define BK7258_AI_KIT_NFC_IRQ_GPIO           53
#define BK7258_AI_KIT_NFC_MX_GPIO            54
#define BK7258_AI_KIT_NFC_DTRQ_GPIO          55

/* User Keys, LEDs & Vibration Motor */
#define BK7258_AI_KIT_KEY1_GPIO              12
#define BK7258_AI_KIT_KEY2_GPIO              13
#define BK7258_AI_KIT_KEY3_GPIO              8
#define BK7258_AI_KIT_LED1_RED_GPIO          40
#define BK7258_AI_KIT_LED2_GREEN_GPIO        41
#define BK7258_AI_KIT_MOTOR_GPIO             9

/* Power & Charging (ETA4322 / LDO33) */
#define BK7258_AI_KIT_CHG_FULL_DET_GPIO      26
#define BK7258_AI_KIT_USB_5V_DET_GPIO        51
#define BK7258_AI_KIT_LDO33_EN_GPIO          52

/* Generic Board Abstraction Aliases (for board-agnostic examples) */
#define BOARD_LED1_GPIO                      BK7258_AI_KIT_LED1_RED_GPIO
#define BOARD_LED2_GPIO                      BK7258_AI_KIT_LED2_GREEN_GPIO
#define BOARD_KEY1_GPIO                      BK7258_AI_KIT_KEY1_GPIO

#endif /* BK_OPEN_FRAMEWORK_BOARD_BK7258_AI_KIT_PINS_H */
