// microSD on the M5Stack CoreS3 (SE).
//
// The card slot hangs off the SPI bus it shares with the LCD (SCK 36,
// MOSI 37, MISO 35 = LCD D/C, card CS 4, LCD CS 3) and is powered by ALDO4
// of the AXP2101 PMU (I2C SDA 12, SCL 11, address 0x34). Pins and power
// rail follow Espressif's m5stack_core_s3 BSP.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "diag.h"
#include "sdcard.h"

static const char *TAG = "sdcard";

#define PIN_I2C_SDA   GPIO_NUM_12
#define PIN_I2C_SCL   GPIO_NUM_11
#define PIN_SPI_SCK   GPIO_NUM_36
#define PIN_SPI_MOSI  GPIO_NUM_37
#define PIN_SPI_MISO  GPIO_NUM_35
#define PIN_SD_CS     GPIO_NUM_4
#define PIN_LCD_CS    GPIO_NUM_3
#define SPI_HOST_ID   SPI3_HOST

#define AXP2101_ADDR      0x34
#define AXP2101_LDO_EN    0x90  // LDO on/off control
#define AXP2101_ALDO4_V   0x95  // ALDO4 voltage: 0.5 V + 0.1 V per step
#define AXP2101_ALDO4_EN  0x08

static bool s_bus_ready;
static sdmmc_card_t *s_card;

static esp_err_t power_on(void)
{
    i2c_master_bus_config_t bus_conf = {
        .i2c_port = -1,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_conf, &bus), TAG, "I2C bus init failed");

    i2c_device_config_t dev_conf = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AXP2101_ADDR,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t pmu = NULL;
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_conf, &pmu);

    uint8_t en = 0;
    if (err == ESP_OK) {
        err = i2c_master_transmit_receive(pmu, (uint8_t[]){ AXP2101_LDO_EN }, 1, &en, 1, 100);
    }
    g_diag_sd.ldo_en = err == ESP_OK ? en : 0xFFFF;
    // A chip reset leaves the card powered and possibly stuck mid-command
    // (it then fails to initialize), so cycle the rail: off, 3.3 V, on.
    // The other LDOs are left as they are.
    if (err == ESP_OK && (en & AXP2101_ALDO4_EN)) {
        err = i2c_master_transmit(pmu, (uint8_t[]){ AXP2101_LDO_EN, en & ~AXP2101_ALDO4_EN }, 2, 100);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (err == ESP_OK) {
        err = i2c_master_transmit(pmu, (uint8_t[]){ AXP2101_ALDO4_V, (3300 - 500) / 100 }, 2, 100);
    }
    if (err == ESP_OK) {
        err = i2c_master_transmit(pmu, (uint8_t[]){ AXP2101_LDO_EN, en | AXP2101_ALDO4_EN }, 2, 100);
        vTaskDelay(pdMS_TO_TICKS(50));  // let the card power up
    }

    // The PMU is not touched again: free the bus for a later user.
    if (pmu) {
        i2c_master_bus_rm_device(pmu);
    }
    i2c_del_master_bus(bus);
    ESP_RETURN_ON_ERROR(err, TAG, "PMU access failed");
    return ESP_OK;
}

static esp_err_t bus_init(void)
{
    // Keep the LCD deselected so it ignores the card traffic.
    gpio_config_t cs_conf = {
        .pin_bit_mask = 1ULL << PIN_LCD_CS,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cs_conf), TAG, "LCD CS setup failed");
    gpio_set_level(PIN_LCD_CS, 1);

    spi_bus_config_t bus_conf = {
        .sclk_io_num = PIN_SPI_SCK,
        .mosi_io_num = PIN_SPI_MOSI,
        .miso_io_num = PIN_SPI_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI_HOST_ID, &bus_conf, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus init failed");
    return ESP_OK;
}

esp_err_t sdcard_mount(uint32_t freq_khz)
{
    if (!s_bus_ready) {
        ESP_RETURN_ON_ERROR(power_on(), TAG, "card power failed");
        ESP_RETURN_ON_ERROR(bus_init(), TAG, "bus init failed");
        s_bus_ready = true;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.max_freq_khz = freq_khz;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI_HOST_ID;
    slot.gpio_cs = PIN_SD_CS;

    esp_vfs_fat_sdmmc_mount_config_t mount_conf = {
        .format_if_mount_failed = false,
        .max_files = 3,
    };
    ESP_RETURN_ON_ERROR(esp_vfs_fat_sdspi_mount(SDCARD_MOUNT_POINT, &host, &slot, &mount_conf, &s_card),
                        TAG, "mount failed");
    ESP_LOGI(TAG, "mounted %s, %llu MB, %lu kHz", s_card->cid.name,
             (uint64_t)s_card->csd.capacity * s_card->csd.sector_size >> 20, freq_khz);
    return ESP_OK;
}
