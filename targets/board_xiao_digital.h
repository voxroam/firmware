/*
 * Board: Seeed XIAO ESP32-S3 · digital mic (INMP441 + MAX98357A) · QT Py ESP32 Pico consumer.
 * Same firmware logic as devkitc-digital — only the pin numbers and LED type differ.
 * Pins mirror hardware/schematics/xiao-digital/wiring.md.
 */
#ifndef OMI_BOARD_XIAO_DIGITAL_H
#define OMI_BOARD_XIAO_DIGITAL_H

#define OMI_BOARD_NAME              "xiao-digital"
#define OMI_AUDIO_FRONTEND_DIGITAL  1   /* INMP441 + MAX98357A, passive I2S — no codec init */
#define OMI_LED_SINGLE              1   /* onboard LED is single-color (GPIO21); no color-coded states */

/* Stage A — I2S0 full-duplex (mic in + amp out share BCLK/WS) */
#define OMI_PIN_I2S_BCLK   GPIO_NUM_7    /* D8 */
#define OMI_PIN_I2S_WS     GPIO_NUM_8    /* D9 */
#define OMI_PIN_I2S_DIN    GPIO_NUM_9    /* D10, from INMP441 SD */
#define OMI_PIN_I2S_DOUT   GPIO_NUM_44   /* D7, to MAX98357A DIN */
#define OMI_PIN_AMP_SD     GPIO_NUM_43   /* D6, MAX98357A SD_MODE: high = on + Left */

/* Stage A — controls */
#define OMI_PIN_PTT        GPIO_NUM_1    /* D0 */
#define OMI_PIN_LED        GPIO_NUM_21   /* onboard single-color */

/* Stage B — consumer-link (QT Py) → S3 I2S1 bridge + priority (not yet consumed by firmware) */
#define OMI_PIN_BRIDGE_BCLK  GPIO_NUM_2  /* D1 */
#define OMI_PIN_BRIDGE_WS    GPIO_NUM_4  /* D3 */
#define OMI_PIN_BRIDGE_DIN   GPIO_NUM_5  /* D4 */
#define OMI_PIN_PRIO_IN      GPIO_NUM_6  /* D5 */

#endif /* OMI_BOARD_XIAO_DIGITAL_H */
