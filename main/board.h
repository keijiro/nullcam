#pragma once

// Resources of the M5Stack CoreS3 (SE) shared between drivers. Pins and
// addresses follow Espressif's m5stack_core_s3 BSP (the BSP itself is not
// used).
//
// - I2C (SDA 12, SCL 11): AXP2101 PMU, AW9523 IO expander, FT6336 touch.
// - SPI3 (SCK 36, MOSI 37, MISO 35): the microSD card (CS 4) and the LCD
//   (CS 3). The LCD has no MISO; its D/C input sits on the MISO line, so
//   the LCD driver drives that pin only while it holds the bus.

#include <stdint.h>
#include "driver/gpio.h"
#include "driver/spi_common.h"
#include "esp_err.h"

#define BOARD_SPI_HOST      SPI3_HOST
#define BOARD_PIN_SPI_SCK   GPIO_NUM_36
#define BOARD_PIN_SPI_MOSI  GPIO_NUM_37
#define BOARD_PIN_SPI_MISO  GPIO_NUM_35  // also the LCD's D/C
#define BOARD_PIN_SD_CS     GPIO_NUM_4
#define BOARD_PIN_LCD_CS    GPIO_NUM_3

#define BOARD_AXP2101_ADDR  0x34
#define BOARD_AW9523_ADDR   0x58

// Sets up the shared SPI bus, with both chip selects inactive. Safe to call
// more than once.
esp_err_t board_spi_init(void);

// Register access to the I2C devices above (the bus is set up on first use).
esp_err_t board_i2c_read(uint8_t addr, uint8_t reg, uint8_t *value);
esp_err_t board_i2c_write(uint8_t addr, uint8_t reg, uint8_t value);
// Read-modify-write: clears the bits in mask, then sets those in value.
esp_err_t board_i2c_update(uint8_t addr, uint8_t reg, uint8_t mask, uint8_t value);
