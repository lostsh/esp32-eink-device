#pragma once
// LilyGo T5 E-Paper S3 Pro H752-01, d'après docs/pinmap.md du constructeur.
// Les broches de l'écran sont définies dans lib/epdiy (epd_board_v7.c).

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
#define PIN_EXPANDER_INT 38  // bas dès qu'une entrée de l'expandeur change, jusqu'à sa lecture
#define PIN_BOOT 0
#define PIN_GPS_TX 43
#define PIN_GPS_RX 44

#define I2C_ADDR_PCA9535 0x20
#define I2C_ADDR_RTC 0x51
#define I2C_ADDR_GAUGE 0x55
#define I2C_ADDR_CHARGER 0x6B
#define I2C_ADDR_TPS65185 0x68

// Tension VCOM de la dalle en mV (valeur par défaut du firmware d'usine).
#define EPD_VCOM_MV 1560
