// microSD on the M5Stack CoreS3 (SE).
//
// The card slot hangs off the SPI bus it shares with the LCD (see board.h)
// and is powered by ALDO4 of the AXP2101 PMU. Pins and power rail follow
// Espressif's m5stack_core_s3 BSP.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/sdspi_host.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "board.h"
#include "diag.h"
#include "sdcard.h"

static const char *TAG = "sdcard";

#define AXP2101_LDO_EN    0x90  // LDO on/off control
#define AXP2101_ALDO4_V   0x95  // ALDO4 voltage: 0.5 V + 0.1 V per step
#define AXP2101_ALDO4_EN  0x08

static bool s_powered;
static sdmmc_card_t *s_card;

static esp_err_t power_on(void)
{
    uint8_t en = 0;
    esp_err_t err = board_i2c_read(BOARD_AXP2101_ADDR, AXP2101_LDO_EN, &en);
    g_diag_sd.ldo_en = err == ESP_OK ? en : 0xFFFF;
    // A chip reset leaves the card powered and possibly stuck mid-command
    // (it then fails to initialize), so cycle the rail: off, 3.3 V, on.
    // The other LDOs are left as they are.
    if (err == ESP_OK && (en & AXP2101_ALDO4_EN)) {
        err = board_i2c_write(BOARD_AXP2101_ADDR, AXP2101_LDO_EN, en & ~AXP2101_ALDO4_EN);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (err == ESP_OK) {
        err = board_i2c_write(BOARD_AXP2101_ADDR, AXP2101_ALDO4_V, (3300 - 500) / 100);
    }
    if (err == ESP_OK) {
        err = board_i2c_write(BOARD_AXP2101_ADDR, AXP2101_LDO_EN, en | AXP2101_ALDO4_EN);
        vTaskDelay(pdMS_TO_TICKS(50));  // let the card power up
    }
    ESP_RETURN_ON_ERROR(err, TAG, "PMU access failed");
    return ESP_OK;
}

esp_err_t sdcard_mount(uint32_t freq_khz)
{
    if (!s_powered) {
        ESP_RETURN_ON_ERROR(power_on(), TAG, "card power failed");
        s_powered = true;
    }
    ESP_RETURN_ON_ERROR(board_spi_init(), TAG, "bus init failed");

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.max_freq_khz = freq_khz;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = BOARD_SPI_HOST;
    slot.gpio_cs = BOARD_PIN_SD_CS;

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
