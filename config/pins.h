#pragma once

#include "driver/gpio.h"

namespace spark::pins {

// Spark V1.1 power-management pins. They do not overlap the frozen V1 GPIO4-21
// peripheral map. Runtime use is gated by board_config.h until the new PCB is
// physically identified and PGOOD_N continuity is confirmed.
inline constexpr gpio_num_t kBatteryAdc = GPIO_NUM_2;
inline constexpr gpio_num_t kLedFull = GPIO_NUM_38;
inline constexpr gpio_num_t kChargeStatus = GPIO_NUM_39;
inline constexpr gpio_num_t kExternalPowerGood = GPIO_NUM_40;
inline constexpr gpio_num_t kRunLed = GPIO_NUM_1;

// ================================================================
// LCD
// Waveshare 2inch ST7789
// BENCH TESTED
// ================================================================

inline constexpr gpio_num_t kLcdMosi = GPIO_NUM_11;
inline constexpr gpio_num_t kLcdClk  = GPIO_NUM_12;
inline constexpr gpio_num_t kLcdCs   = GPIO_NUM_10;
inline constexpr gpio_num_t kLcdDc   = GPIO_NUM_9;
inline constexpr gpio_num_t kLcdRst  = GPIO_NUM_13;
inline constexpr gpio_num_t kLcdBl   = GPIO_NUM_14;


// ================================================================
// EC11 Rotary Encoder
// Electrical assignment status: BENCH TESTED.
//
// 实物针脚：
// VCC | GND | B | A | C
//
// VCC -> 3V3
// GND -> GND
// A   -> GPIO4
// B   -> GPIO5
// C   -> GPIO6
//
// C = EC11 按压开关
// ================================================================

inline constexpr gpio_num_t kEc11A =
    GPIO_NUM_4;

inline constexpr gpio_num_t kEc11B =
    GPIO_NUM_5;

inline constexpr gpio_num_t kEc11Button =
    GPIO_NUM_6;


// ================================================================
// YwRobot dual-button module
// Electrical assignment status: BENCH TESTED.
//
// GREEN / SW2 -> GPIO7
// RED   / SW1 -> GPIO8
// Module VCC   -> 3V3
// Module GND   -> GND
// ================================================================

inline constexpr gpio_num_t kGreenButton = GPIO_NUM_7;
inline constexpr gpio_num_t kRedButton = GPIO_NUM_8;


// ================================================================
// Shared I2S audio clocks
// GPIO15 / GPIO16 are shared by MAX98357A TX and INMP441 RX. The two
// diagnostics are separate firmware modes and never claim I2S0 together.
// ================================================================

inline constexpr gpio_num_t kAudioBclk = GPIO_NUM_15;
inline constexpr gpio_num_t kAudioWs = GPIO_NUM_16;


// ================================================================
// MAX98357A I2S amplifier
// Electrical assignment status: BENCH TESTED (playback and loopback).
//
// BCLK -> GPIO15
// LRC  -> GPIO16
// DIN  -> GPIO17
// SD   -> GPIO18
// VIN  -> 3V3 (current bench wiring)
// GND  -> GND
// GAIN -> unconnected
// ================================================================

inline constexpr gpio_num_t kAmpBclk = kAudioBclk;
inline constexpr gpio_num_t kAmpLrc = kAudioWs;
inline constexpr gpio_num_t kAmpDin = GPIO_NUM_17;
inline constexpr gpio_num_t kAmpSd = GPIO_NUM_18;


// ================================================================
// INMP441 I2S microphone
// Electrical assignment status: BENCH TESTED (RX and loopback).
//
// SCK  -> shared GPIO15 BCLK
// WS   -> shared GPIO16 WS/LRCLK
// SD   -> GPIO21
// L/R  -> GND, therefore the microphone drives the LEFT slot.
// VDD  -> 3V3
// GND  -> GND
// ================================================================

inline constexpr gpio_num_t kMicBclk = kAudioBclk;
inline constexpr gpio_num_t kMicWs = kAudioWs;
inline constexpr gpio_num_t kMicData = GPIO_NUM_21;

}  // namespace spark::pins
