// LCD of the M5Stack CoreS3 (SE): ILI9342C, 320x240, RGB565 over SPI.
//
// The panel sits on the SPI bus shared with the microSD card, and its D/C
// input is wired to the bus's MISO line (GPIO 35). The card reads through
// that line, so the pin is driven as D/C only while this driver holds the
// bus (spi_device_acquire_bus), and handed back as an input afterwards.
//
// Reset comes from pin P1.1 of the AW9523 IO expander, the backlight from
// DLDO1 of the AXP2101 PMU (as in Espressif's m5stack_core_s3 BSP).

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "board.h"
#include "display.h"
#include "font.h"

static const char *TAG = "display";

#define LCD_WIDTH    320
#define LCD_HEIGHT   240
#define LCD_FREQ_HZ  (40 * 1000 * 1000)
#define LCD_PIN_DC   BOARD_PIN_SPI_MISO
#define BAND_ROWS    6  // rows per pixel transfer: 3840 B, within the bus's 4096 B

#define AXP2101_LDO_EN    0x90
#define AXP2101_DLDO1_V   0x99  // 0.5 V + 0.1 V per step; sets the brightness
#define AXP2101_DLDO1_EN  0x80
#define BACKLIGHT_MV      3000

#define AW9523_OUTPUT_P1  0x03
#define AW9523_CONFIG_P1  0x05  // 1 = input
#define AW9523_LCD_RST    0x02  // P1.1

#define ILI_SWRESET  0x01
#define ILI_SLPOUT   0x11
#define ILI_INVON    0x21
#define ILI_DISPON   0x29
#define ILI_CASET    0x2A
#define ILI_RASET    0x2B
#define ILI_RAMWR    0x2C
#define ILI_MADCTL   0x36
#define ILI_COLMOD   0x3A
#define MADCTL_BGR   0x08

static const char CAPTION[] = "Now playing";

static spi_device_handle_t s_lcd;

// Takes the bus and turns the MISO pin into the D/C output.
static esp_err_t bus_take(void)
{
    ESP_RETURN_ON_ERROR(spi_device_acquire_bus(s_lcd, portMAX_DELAY), TAG, "bus busy");
    gpio_set_level(LCD_PIN_DC, 0);
    gpio_set_direction(LCD_PIN_DC, GPIO_MODE_INPUT_OUTPUT);
    return ESP_OK;
}

// Hands the pin back to the card as MISO and frees the bus.
static void bus_give(void)
{
    gpio_set_direction(LCD_PIN_DC, GPIO_MODE_INPUT);
    spi_device_release_bus(s_lcd);
}

// A command with up to 4 parameter bytes.
static esp_err_t command(uint8_t cmd, const uint8_t *params, size_t count)
{
    ESP_RETURN_ON_ERROR(bus_take(), TAG, "no bus");
    spi_transaction_t t = { .flags = SPI_TRANS_USE_TXDATA, .length = 8, .tx_data = { cmd } };
    esp_err_t err = spi_device_polling_transmit(s_lcd, &t);
    if (err == ESP_OK && count) {
        gpio_set_level(LCD_PIN_DC, 1);
        t.length = 8 * count;
        memcpy(t.tx_data, params, count);
        err = spi_device_polling_transmit(s_lcd, &t);
    }
    bus_give();
    return err;
}

static esp_err_t lcd_init(void)
{
    spi_device_interface_config_t dev_conf = {
        .mode = 0,
        .clock_speed_hz = LCD_FREQ_HZ,
        .spics_io_num = BOARD_PIN_LCD_CS,
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX,  // write only
    };
    ESP_RETURN_ON_ERROR(board_spi_init(), TAG, "SPI bus init failed");
    ESP_RETURN_ON_ERROR(spi_bus_add_device(BOARD_SPI_HOST, &dev_conf, &s_lcd), TAG,
                        "LCD add failed");

    // Hardware reset. If the expander does not answer, the software reset
    // below still has a chance.
    esp_err_t err = board_i2c_update(BOARD_AW9523_ADDR, AW9523_OUTPUT_P1, AW9523_LCD_RST, 0);
    if (err == ESP_OK) {
        err = board_i2c_update(BOARD_AW9523_ADDR, AW9523_CONFIG_P1, AW9523_LCD_RST, 0);
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(20));
        err = board_i2c_update(BOARD_AW9523_ADDR, AW9523_OUTPUT_P1, AW9523_LCD_RST, AW9523_LCD_RST);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "LCD reset through the AW9523 failed (%s)", esp_err_to_name(err));
    }
    vTaskDelay(pdMS_TO_TICKS(120));

    ESP_RETURN_ON_ERROR(command(ILI_SWRESET, NULL, 0), TAG, "LCD does not respond");
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(command(ILI_SLPOUT, NULL, 0), TAG, "sleep out failed");
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(command(ILI_COLMOD, (uint8_t[]){ 0x55 }, 1), TAG, "LCD setup failed");
    ESP_RETURN_ON_ERROR(command(ILI_MADCTL, (uint8_t[]){ MADCTL_BGR }, 1), TAG, "LCD setup failed");
    ESP_RETURN_ON_ERROR(command(ILI_INVON, NULL, 0), TAG, "LCD setup failed");
    return ESP_OK;
}

static esp_err_t backlight_on(void)
{
    ESP_RETURN_ON_ERROR(board_i2c_write(BOARD_AXP2101_ADDR, AXP2101_DLDO1_V,
                                        (BACKLIGHT_MV - 500) / 100), TAG, "PMU write failed");
    return board_i2c_update(BOARD_AXP2101_ADDR, AXP2101_LDO_EN, AXP2101_DLDO1_EN, AXP2101_DLDO1_EN);
}

// Where things go on the screen
typedef struct {
    const clip_t *clip;
    int thumb_x, thumb_y;  // thumbnail, at the bottom
    int text_x, text_y;    // caption, centered in the band above it
} layout_t;

static int text_width(const char *s)
{
    int w = 0;
    for (; *s; s++) {
        if (*s >= FONT_FIRST && *s <= FONT_LAST) {
            w += font_glyphs[*s - FONT_FIRST].width;
        }
    }
    return w;
}

static layout_t make_layout(const clip_t *clip)
{
    int tw = clip->thumbnail ? clip->thumbnail_width : 0;
    int th = clip->thumbnail ? clip->thumbnail_height : 0;
    int band = LCD_HEIGHT - th;
    return (layout_t) {
        .clip = clip,
        .thumb_x = (LCD_WIDTH - tw) / 2,
        .thumb_y = band,
        .text_x = (LCD_WIDTH - text_width(CAPTION)) / 2,
        .text_y = band > FONT_HEIGHT ? (band - FONT_HEIGHT) / 2 : 0,
    };
}

static inline void put_pixel(uint8_t *row, int x, uint16_t rgb565)
{
    row[2 * x] = rgb565 >> 8;  // the panel takes the high byte first
    row[2 * x + 1] = rgb565 & 0xFF;
}

// Fills one screen row (big-endian RGB565).
static void compose_row(uint8_t *row, int y, const layout_t *l)
{
    memset(row, 0, 2 * LCD_WIDTH);

    const clip_t *clip = l->clip;
    if (clip->thumbnail && y >= l->thumb_y && y < l->thumb_y + clip->thumbnail_height) {
        const uint8_t *src = clip->thumbnail + 2 * (y - l->thumb_y) * clip->thumbnail_width;
        for (int i = 0; i < clip->thumbnail_width; i++) {
            put_pixel(row, l->thumb_x + i, src[2 * i] | src[2 * i + 1] << 8);
        }
    }

    int r = y - l->text_y;
    if (r < 0 || r >= FONT_HEIGHT) {
        return;
    }
    int x = l->text_x;
    for (const char *s = CAPTION; *s; s++) {
        if (*s < FONT_FIRST || *s > FONT_LAST) {
            continue;
        }
        int w = font_glyphs[*s - FONT_FIRST].width;
        const uint8_t *bits = font_bitmap + font_glyphs[*s - FONT_FIRST].offset + r * ((w + 1) / 2);
        for (int i = 0; i < w; i++) {
            unsigned a = i & 1 ? bits[i / 2] & 0xF : bits[i / 2] >> 4;
            if (a && x + i >= 0 && x + i < LCD_WIDTH) {
                unsigned g = a * 17;  // white text on black
                put_pixel(row, x + i, (g >> 3) << 11 | (g >> 2) << 5 | g >> 3);
            }
        }
        x += w;
    }
}

static esp_err_t draw(const clip_t *clip)
{
    const size_t band_size = 2 * LCD_WIDTH * BAND_ROWS;
    uint8_t *bufs[2] = {
        heap_caps_malloc(band_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
        heap_caps_malloc(band_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
    };
    esp_err_t err = bufs[0] && bufs[1] ? ESP_OK : ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        err = command(ILI_CASET, (uint8_t[]){ 0, 0, (LCD_WIDTH - 1) >> 8, (LCD_WIDTH - 1) & 0xFF }, 4);
    }
    if (err == ESP_OK) {
        err = command(ILI_RASET, (uint8_t[]){ 0, 0, (LCD_HEIGHT - 1) >> 8, (LCD_HEIGHT - 1) & 0xFF }, 4);
    }
    // RAMWR, then the pixels in bands: one band is composed while the
    // previous one is on the wire.
    if (err == ESP_OK && (err = bus_take()) == ESP_OK) {
        spi_transaction_t cmd = { .flags = SPI_TRANS_USE_TXDATA, .length = 8, .tx_data = { ILI_RAMWR } };
        err = spi_device_polling_transmit(s_lcd, &cmd);
        gpio_set_level(LCD_PIN_DC, 1);

        layout_t layout = make_layout(clip);
        spi_transaction_t trans[2];
        bool in_flight = false;
        for (int band = 0; err == ESP_OK && band < LCD_HEIGHT / BAND_ROWS; band++) {
            uint8_t *buf = bufs[band & 1];
            for (int i = 0; i < BAND_ROWS; i++) {
                compose_row(buf + 2 * LCD_WIDTH * i, band * BAND_ROWS + i, &layout);
            }
            spi_transaction_t *done;
            if (in_flight) {
                err = spi_device_get_trans_result(s_lcd, &done, portMAX_DELAY);
                in_flight = false;
            }
            if (err == ESP_OK) {
                trans[band & 1] = (spi_transaction_t) { .length = 8 * band_size, .tx_buffer = buf };
                err = spi_device_queue_trans(s_lcd, &trans[band & 1], portMAX_DELAY);
                in_flight = err == ESP_OK;
            }
        }
        if (in_flight) {
            spi_transaction_t *done;
            esp_err_t e = spi_device_get_trans_result(s_lcd, &done, portMAX_DELAY);
            err = err == ESP_OK ? e : err;
        }
        bus_give();
    }
    free(bufs[0]);
    free(bufs[1]);
    return err;
}

esp_err_t display_show(const clip_t *clip)
{
    ESP_RETURN_ON_ERROR(lcd_init(), TAG, "LCD init failed");
    ESP_RETURN_ON_ERROR(draw(clip), TAG, "drawing failed");
    // Light up only once there is a picture: the panel RAM starts as noise.
    ESP_RETURN_ON_ERROR(command(ILI_DISPON, NULL, 0), TAG, "display on failed");
    ESP_RETURN_ON_ERROR(backlight_on(), TAG, "backlight failed");
    return ESP_OK;
}
