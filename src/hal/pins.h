// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// LilyGo T5 E-Paper S3 Pro H752-01, from the vendor's docs/pinmap.md.
// The display pins are defined in lib/epdiy (epd_board_v7.c).

#define PIN_I2C_SDA 39
#define PIN_I2C_SCL 40

#define PIN_SPI_MISO 21
#define PIN_SPI_MOSI 13
#define PIN_SPI_SCLK 14
#define PIN_SD_CS 12
#define PIN_LORA_CS 46
#define PIN_LORA_IRQ 10
#define PIN_LORA_RST 1
#define PIN_LORA_BUSY 47

#define PIN_TOUCH_INT 3
#define PIN_TOUCH_RST 9
#define PIN_BACKLIGHT 11
#define PIN_EXPANDER_INT 38  // low as soon as an expander input changes, until it is read
#define PIN_BOOT 0
#define PIN_GPS_TX 43
#define PIN_GPS_RX 44

#define I2C_ADDR_PCA9535 0x20
#define I2C_ADDR_RTC 0x51
#define I2C_ADDR_GAUGE 0x55
#define I2C_ADDR_CHARGER 0x6B

// Panel VCOM voltage in mV (default value of the factory firmware).
#define EPD_VCOM_MV 1560
