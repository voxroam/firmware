/*
 * Board: ESP32-S3-DevKitC-1 (WROOM-1U) · analog mic (ES8388 codec + electret boom).
 * Pins mirror hardware/schematics/wiring-devkitc-analog.md.
 *
 * NOTE: this front-end needs an ES8388 codec backend (I2C register init + MCLK) that is NOT
 * yet implemented — platform/esp32s3/audio_i2s.c is the passive-I2S (digital) backend and
 * #errors if built for this board. Selecting it is a documented build error, not a silent
 * fall-through onto digital-mic pins.
 */
#ifndef OMI_BOARD_DEVKITC_ANALOG_H
#define OMI_BOARD_DEVKITC_ANALOG_H

#define OMI_BOARD_NAME             "devkitc-analog"
#define OMI_AUDIO_FRONTEND_ANALOG  1   /* ES8388 codec — needs I2C init + MCLK (audio_es8388.c, TODO) */
#define OMI_LED_RGB                1

/* Stage A — I2S0 to/from ES8388 (S3 is I2S master + MCLK source) */
#define OMI_PIN_I2S_MCLK   GPIO_NUM_13   /* ES8388 MCLK, 256 x fs */
#define OMI_PIN_I2S_BCLK   GPIO_NUM_42   /* SCLK */
#define OMI_PIN_I2S_WS     GPIO_NUM_41   /* LRCK */
#define OMI_PIN_I2S_DIN    GPIO_NUM_21   /* from ES8388 ASDOUT (ADC) */
#define OMI_PIN_I2S_DOUT   GPIO_NUM_14   /* to ES8388 DSDIN (DAC) */
#define OMI_PIN_AMP_SD     GPIO_NUM_11   /* output-amp mute (Opt B/C) */

/* Stage A — codec control (I2C) */
#define OMI_PIN_I2C_SCL    GPIO_NUM_9    /* ES8388 CCLK */
#define OMI_PIN_I2C_SDA    GPIO_NUM_8    /* ES8388 CDATA */

/* Stage A — controls */
#define OMI_PIN_PTT        GPIO_NUM_6
#define OMI_PIN_LED        GPIO_NUM_48

/* Stage B — consumer-link (WROOM) → S3 I2S1 bridge + priority (not yet consumed by firmware) */
#define OMI_PIN_BRIDGE_BCLK  GPIO_NUM_2
#define OMI_PIN_BRIDGE_WS    GPIO_NUM_4
#define OMI_PIN_BRIDGE_DIN   GPIO_NUM_5
#define OMI_PIN_PRIO_IN      GPIO_NUM_10

#endif /* OMI_BOARD_DEVKITC_ANALOG_H */
