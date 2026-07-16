/*
 * Board: ESP32-S3-DevKitC-1 (WROOM-1U) · digital mic (INMP441 + MAX98357A).
 * Reference build. Pins mirror hardware/schematics/devkitc-digital/wiring.md.
 *
 * Firmware consumes the Stage A audio pins today; the control/bridge pins document the full
 * map (matching the wiring diagram) for when those subsystems land.
 */
#ifndef OMI_BOARD_DEVKITC_DIGITAL_H
#define OMI_BOARD_DEVKITC_DIGITAL_H

#define OMI_BOARD_NAME              "devkitc-digital"
#define OMI_AUDIO_FRONTEND_DIGITAL  1   /* INMP441 + MAX98357A, passive I2S — no codec init */
#define OMI_LED_RGB                 1   /* addressable RGB on GPIO48 */

/* Stage A — I2S0 full-duplex (mic in + amp out share BCLK/WS) */
#define OMI_PIN_I2S_BCLK   GPIO_NUM_42
#define OMI_PIN_I2S_WS     GPIO_NUM_41
#define OMI_PIN_I2S_DIN    GPIO_NUM_21   /* from INMP441 SD */
#define OMI_PIN_I2S_DOUT   GPIO_NUM_14   /* to MAX98357A DIN */
#define OMI_PIN_AMP_SD     GPIO_NUM_11   /* MAX98357A SD_MODE: high = on + Left */

/* Stage A — controls */
#define OMI_PIN_PTT        GPIO_NUM_6
#define OMI_PIN_LED        GPIO_NUM_48   /* onboard RGB */

/* Stage B — consumer-link (WROOM) → S3 I2S1 bridge + priority (not yet consumed by firmware) */
#define OMI_PIN_BRIDGE_BCLK  GPIO_NUM_2
#define OMI_PIN_BRIDGE_WS    GPIO_NUM_4
#define OMI_PIN_BRIDGE_DIN   GPIO_NUM_5
#define OMI_PIN_PRIO_IN      GPIO_NUM_10

#endif /* OMI_BOARD_DEVKITC_DIGITAL_H */
