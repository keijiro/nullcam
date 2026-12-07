#include "driver/i2c_master.h"
#include "esp_check.h"
#include "board.h"

static const char *TAG = "board";

#define PIN_I2C_SDA  GPIO_NUM_12
#define PIN_I2C_SCL  GPIO_NUM_11

static bool s_spi_ready;
static i2c_master_bus_handle_t s_i2c;
static struct {
    uint8_t addr;
    i2c_master_dev_handle_t dev;
} s_i2c_devs[3];  // AXP2101, AW9523, FT6336

esp_err_t board_spi_init(void)
{
    if (s_spi_ready) {
        return ESP_OK;
    }
    // Keep both devices deselected until their drivers take over the pins,
    // so neither reacts to the other's traffic.
    gpio_config_t cs_conf = {
        .pin_bit_mask = (1ULL << BOARD_PIN_LCD_CS) | (1ULL << BOARD_PIN_SD_CS),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cs_conf), TAG, "CS setup failed");
    gpio_set_level(BOARD_PIN_LCD_CS, 1);
    gpio_set_level(BOARD_PIN_SD_CS, 1);

    spi_bus_config_t bus_conf = {
        .sclk_io_num = BOARD_PIN_SPI_SCK,
        .mosi_io_num = BOARD_PIN_SPI_MOSI,
        .miso_io_num = BOARD_PIN_SPI_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(BOARD_SPI_HOST, &bus_conf, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus init failed");
    s_spi_ready = true;
    return ESP_OK;
}

static esp_err_t i2c_device(uint8_t addr, i2c_master_dev_handle_t *dev)
{
    if (!s_i2c) {
        i2c_master_bus_config_t bus_conf = {
            .i2c_port = -1,
            .sda_io_num = PIN_I2C_SDA,
            .scl_io_num = PIN_I2C_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_conf, &s_i2c), TAG, "I2C bus init failed");
    }
    for (size_t i = 0; i < sizeof(s_i2c_devs) / sizeof(s_i2c_devs[0]); i++) {
        if (s_i2c_devs[i].dev && s_i2c_devs[i].addr == addr) {
            *dev = s_i2c_devs[i].dev;
            return ESP_OK;
        }
        if (!s_i2c_devs[i].dev) {
            i2c_device_config_t dev_conf = {
                .dev_addr_length = I2C_ADDR_BIT_LEN_7,
                .device_address = addr,
                .scl_speed_hz = 400000,
            };
            ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_i2c, &dev_conf, &s_i2c_devs[i].dev),
                                TAG, "I2C device 0x%02x add failed", addr);
            s_i2c_devs[i].addr = addr;
            *dev = s_i2c_devs[i].dev;
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

esp_err_t board_i2c_read(uint8_t addr, uint8_t reg, uint8_t *value)
{
    i2c_master_dev_handle_t dev;
    ESP_RETURN_ON_ERROR(i2c_device(addr, &dev), TAG, "no I2C device");
    return i2c_master_transmit_receive(dev, &reg, 1, value, 1, 100);
}

esp_err_t board_i2c_write(uint8_t addr, uint8_t reg, uint8_t value)
{
    i2c_master_dev_handle_t dev;
    ESP_RETURN_ON_ERROR(i2c_device(addr, &dev), TAG, "no I2C device");
    return i2c_master_transmit(dev, (uint8_t[]){ reg, value }, 2, 100);
}

esp_err_t board_i2c_update(uint8_t addr, uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(board_i2c_read(addr, reg, &v), TAG, "read 0x%02x:0x%02x failed", addr, reg);
    return board_i2c_write(addr, reg, (v & ~mask) | value);
}
