#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "board.h"
#include "touch.h"

static const char *TAG = "touch";

#define FT6336_ADDR       0x38
#define FT6336_TD_STATUS  0x02  // low nibble: number of touch points

#define AW9523_OUTPUT_P0  0x02
#define AW9523_CONFIG_P0  0x04  // 1 = input
#define AW9523_TOUCH_RST  0x01  // P0.0, active low

esp_err_t touch_init(void)
{
    // The reset line is an expander pin; make sure it is driven high (as
    // the BSP does), and give the controller time to boot if it was not.
    uint8_t out, conf;
    ESP_RETURN_ON_ERROR(board_i2c_read(BOARD_AW9523_ADDR, AW9523_OUTPUT_P0, &out), TAG,
                        "expander read failed");
    ESP_RETURN_ON_ERROR(board_i2c_read(BOARD_AW9523_ADDR, AW9523_CONFIG_P0, &conf), TAG,
                        "expander read failed");
    if (!(out & AW9523_TOUCH_RST) || (conf & AW9523_TOUCH_RST)) {
        ESP_RETURN_ON_ERROR(board_i2c_write(BOARD_AW9523_ADDR, AW9523_OUTPUT_P0,
                                            out | AW9523_TOUCH_RST), TAG, "expander write failed");
        ESP_RETURN_ON_ERROR(board_i2c_write(BOARD_AW9523_ADDR, AW9523_CONFIG_P0,
                                            conf & ~AW9523_TOUCH_RST), TAG, "expander write failed");
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    bool down;
    ESP_RETURN_ON_ERROR(touch_is_down(&down), TAG, "touch controller does not respond");
    return ESP_OK;
}

esp_err_t touch_is_down(bool *down)
{
    uint8_t status;
    ESP_RETURN_ON_ERROR(board_i2c_read(FT6336_ADDR, FT6336_TD_STATUS, &status), TAG, "read failed");
    int points = status & 0x0F;
    *down = points >= 1 && points <= 2;  // the controller reports up to 2; others are invalid
    return ESP_OK;
}
