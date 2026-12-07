// LCD of the M5Stack CoreS3 (SE): ILI9342C, 320x240, RGB565 over SPI.
//
// The panel sits on the SPI bus shared with the microSD card, and its D/C
// input is wired to the bus's MISO line (GPIO 35). The card reads through
// that line, so the pin is driven as D/C only while this driver holds the
// bus (spi_device_acquire_bus), and handed back as an input afterwards.
//
// Reset comes from pin P1.1 of the AW9523 IO expander, the backlight from
// DLDO1 of the AXP2101 PMU (as in Espressif's m5stack_core_s3 BSP).
//
// The screen shows the clip's thumbnail at half size, the clip's
// properties and the backlight level. Tapping the panel steps the level;
// the level is kept in NVS.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "board.h"
#include "display.h"
#include "font.h"
#include "touch.h"

static const char *TAG = "display";

#define LCD_WIDTH    320
#define LCD_HEIGHT   240
#define LCD_FREQ_HZ  (40 * 1000 * 1000)
#define LCD_PIN_DC   BOARD_PIN_SPI_MISO
#define BAND_ROWS    6  // rows per pixel transfer: 3840 B, within the bus's 4096 B

#define AXP2101_LDO_EN    0x90
#define AXP2101_DLDO1_V   0x99  // 0.5 V + 0.1 V per step; sets the brightness
#define AXP2101_DLDO1_EN  0x80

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

// Backlight levels (DLDO1 millivolts; the regulator steps by 100 mV). The
// backlight is barely lit below 2.5 V.
static const uint16_t LEVEL_MV[] = { 2500, 2600, 2700, 2800, 3000 };
#define LEVEL_COUNT    (int)(sizeof(LEVEL_MV) / sizeof(LEVEL_MV[0]))
#define LEVEL_DEFAULT  0

#define NVS_NAMESPACE  "nullcam"
#define NVS_KEY_LEVEL  "brightness"
#define SAVE_DELAY_US  (2 * 1000 * 1000)  // after the last tap
#define TOUCH_POLL_MS  30

// Colors (RGB565)
#define COLOR_VALUE   0xFFFF  // white
#define COLOR_LABEL   0x9CF3  // light gray
#define COLOR_HINT    0x6B4D  // gray
#define COLOR_RULE    0x31A6  // dark gray
#define COLOR_OFF     0x39E7  // unlit level segment

// Layout. The thumbnail (at most 320x200 from pack_clip.py) is shown at
// half size, centered at the top; the property table follows it, and the
// brightness row sits at the bottom.
#define MARGIN        10
#define THUMB_MAX_H   100
#define ROW_PITCH     21
#define LABEL_X       20
#define VALUE_X       90
#define RULE_Y        207
#define LEVEL_Y       214  // text row; also the top of the redrawn band
#define LEVEL_BOX_X   108
#define LEVEL_BOX_W   12
#define LEVEL_BOX_H   12
#define LEVEL_BOX_GAP 3
#define REDRAW_Y0     (LEVEL_Y - 2)
#define REDRAW_Y1     (LEVEL_Y + FONT_HEIGHT + 2)

typedef struct {
    int16_t x, y;
    uint16_t color;
    char text[40];
} text_t;

static struct {
    // Valid only during the first draw: the thumbnail is freed afterwards.
    const uint8_t *thumb;
    int thumb_src_w;
    int thumb_x, thumb_y, thumb_w, thumb_h;
    text_t texts[12];
    int text_count;
} s_screen;

static spi_device_handle_t s_lcd;
static int s_level = LEVEL_DEFAULT;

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

static esp_err_t backlight_set(int level)
{
    ESP_RETURN_ON_ERROR(board_i2c_write(BOARD_AXP2101_ADDR, AXP2101_DLDO1_V,
                                        (LEVEL_MV[level] - 500) / 100), TAG, "PMU write failed");
    return board_i2c_update(BOARD_AXP2101_ADDR, AXP2101_LDO_EN, AXP2101_DLDO1_EN, AXP2101_DLDO1_EN);
}

// --- Saved level -----------------------------------------------------------

static esp_err_t settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "erasing the NVS partition (%s)", esp_err_to_name(err));
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS erase failed");
        err = nvs_flash_init();
    }
    return err;
}

static int level_load(void)
{
    nvs_handle_t nvs;
    uint8_t level = LEVEL_DEFAULT;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u8(nvs, NVS_KEY_LEVEL, &level);
        nvs_close(nvs);
    }
    return level < LEVEL_COUNT ? level : LEVEL_DEFAULT;
}

// Writing the flash stalls both cores' caches for a few milliseconds, so
// this is done once the taps have settled, not on every tap.
static void level_save(int level)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, NVS_KEY_LEVEL, level);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "saving the brightness failed (%s)", esp_err_to_name(err));
    }
}

// --- Screen contents -------------------------------------------------------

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

static void add_text(int x, int y, uint16_t color, const char *text)
{
    if (s_screen.text_count < (int)(sizeof(s_screen.texts) / sizeof(s_screen.texts[0]))) {
        text_t *t = &s_screen.texts[s_screen.text_count++];
        *t = (text_t){ .x = x, .y = y, .color = color };
        strlcpy(t->text, text, sizeof(t->text));
    }
}

static void add_row(int y, const char *label, const char *value)
{
    add_text(LABEL_X, y, COLOR_LABEL, label);
    add_text(VALUE_X, y, COLOR_VALUE, value);
}

static void make_screen(const clip_t *clip, bool from_sd)
{
    int y = MARGIN;
    if (clip->thumbnail && clip->thumbnail_width >= 2 && clip->thumbnail_height >= 2) {
        s_screen.thumb = clip->thumbnail;
        s_screen.thumb_src_w = clip->thumbnail_width;
        s_screen.thumb_w = clip->thumbnail_width / 2;
        s_screen.thumb_h = clip->thumbnail_height / 2;
        if (s_screen.thumb_h > THUMB_MAX_H) {
            s_screen.thumb_h = THUMB_MAX_H;
        }
        s_screen.thumb_x = (LCD_WIDTH - s_screen.thumb_w) / 2;
        s_screen.thumb_y = y;
        y += s_screen.thumb_h + MARGIN;
    }

    char buf[64];
    snprintf(buf, sizeof(buf), "%ux%u, %u fps, MJPEG", clip->width, clip->height, clip->fps);
    add_row(y, "Video", buf);
    y += ROW_PITCH;

    unsigned tenths = clip->fps ? (unsigned)((clip->frame_count * 10ULL + clip->fps / 2) / clip->fps) : 0;
    snprintf(buf, sizeof(buf), "%u:%02u.%u (%lu frames)", tenths / 600, tenths / 10 % 60,
             tenths % 10, (unsigned long)clip->frame_count);
    add_row(y, "Length", buf);
    y += ROW_PITCH;

    if (clip->audio_channels) {
        char rate[12];
        unsigned long hz = clip->audio_rate;
        if (hz % 1000) {
            snprintf(rate, sizeof(rate), "%lu.%lu", hz / 1000, hz % 1000 / 100);
        } else {
            snprintf(rate, sizeof(rate), "%lu", hz / 1000);
        }
        const char *layout = clip->audio_channels == 1 ? "mono"
                           : clip->audio_channels == 2 ? "stereo" : NULL;
        if (layout) {
            snprintf(buf, sizeof(buf), "%s kHz, %s, 16-bit", rate, layout);
        } else {
            snprintf(buf, sizeof(buf), "%s kHz, %u ch, 16-bit", rate, clip->audio_channels);
        }
        add_row(y, "Audio", buf);
    } else {
        add_row(y, "Audio", "None");
    }
    y += ROW_PITCH;

    add_row(y, "Source", from_sd ? "microSD card" : "Built-in flash");

    add_text(LABEL_X, LEVEL_Y, COLOR_LABEL, "Brightness");
    static const char HINT[] = "Tap to change";
    add_text(LCD_WIDTH - LABEL_X - text_width(HINT), LEVEL_Y, COLOR_HINT, HINT);
}

static inline void put_pixel(uint8_t *row, int x, uint16_t rgb565)
{
    row[2 * x] = rgb565 >> 8;  // the panel takes the high byte first
    row[2 * x + 1] = rgb565 & 0xFF;
}

// The given color dimmed to alpha/15 (text is drawn on black).
static uint16_t dim(uint16_t c, unsigned alpha)
{
    unsigned r = (c >> 11) * alpha / 15;
    unsigned g = (c >> 5 & 0x3F) * alpha / 15;
    unsigned b = (c & 0x1F) * alpha / 15;
    return r << 11 | g << 5 | b;
}

static void compose_text(uint8_t *row, int y, const text_t *t)
{
    int r = y - t->y;
    if (r < 0 || r >= FONT_HEIGHT) {
        return;
    }
    int x = t->x;
    for (const char *s = t->text; *s; s++) {
        if (*s < FONT_FIRST || *s > FONT_LAST) {
            continue;
        }
        int w = font_glyphs[*s - FONT_FIRST].width;
        const uint8_t *bits = font_bitmap + font_glyphs[*s - FONT_FIRST].offset + r * ((w + 1) / 2);
        for (int i = 0; i < w; i++) {
            unsigned a = i & 1 ? bits[i / 2] & 0xF : bits[i / 2] >> 4;
            if (a && x + i >= 0 && x + i < LCD_WIDTH) {
                put_pixel(row, x + i, dim(t->color, a));
            }
        }
        x += w;
    }
}

// One row of the half-size thumbnail: each pixel averages a 2x2 block of
// the source (little-endian RGB565).
static void compose_thumbnail(uint8_t *row, int y)
{
    int r = y - s_screen.thumb_y;
    if (!s_screen.thumb || r < 0 || r >= s_screen.thumb_h) {
        return;
    }
    const uint8_t *src0 = s_screen.thumb + 2 * (2 * r) * s_screen.thumb_src_w;
    const uint8_t *src1 = src0 + 2 * s_screen.thumb_src_w;
    for (int i = 0; i < s_screen.thumb_w; i++) {
        unsigned rs = 0, gs = 0, bs = 0;
        const uint8_t *p[4] = { src0 + 4 * i, src0 + 4 * i + 2, src1 + 4 * i, src1 + 4 * i + 2 };
        for (int k = 0; k < 4; k++) {
            unsigned c = p[k][0] | p[k][1] << 8;
            rs += c >> 11;
            gs += c >> 5 & 0x3F;
            bs += c & 0x1F;
        }
        put_pixel(row, s_screen.thumb_x + i, (rs / 4) << 11 | (gs / 4) << 5 | bs / 4);
    }
}

static void compose_level(uint8_t *row, int y)
{
    int top = LEVEL_Y + (FONT_HEIGHT - LEVEL_BOX_H) / 2;
    if (y < top || y >= top + LEVEL_BOX_H) {
        return;
    }
    for (int k = 0; k < LEVEL_COUNT; k++) {
        uint16_t color = k <= s_level ? COLOR_VALUE : COLOR_OFF;
        int x0 = LEVEL_BOX_X + k * (LEVEL_BOX_W + LEVEL_BOX_GAP);
        for (int x = x0; x < x0 + LEVEL_BOX_W; x++) {
            put_pixel(row, x, color);
        }
    }
}

// Fills one screen row (big-endian RGB565).
static void compose_row(uint8_t *row, int y)
{
    memset(row, 0, 2 * LCD_WIDTH);
    compose_thumbnail(row, y);
    if (y == RULE_Y) {
        for (int x = MARGIN; x < LCD_WIDTH - MARGIN; x++) {
            put_pixel(row, x, COLOR_RULE);
        }
    }
    for (int i = 0; i < s_screen.text_count; i++) {
        compose_text(row, y, &s_screen.texts[i]);
    }
    compose_level(row, y);
}

// Redraws screen rows [y0, y1).
static esp_err_t draw_rows(int y0, int y1)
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
        err = command(ILI_RASET, (uint8_t[]){ y0 >> 8, y0 & 0xFF, (y1 - 1) >> 8, (y1 - 1) & 0xFF }, 4);
    }
    // RAMWR, then the pixels in bands: one band is composed while the
    // previous one is on the wire.
    if (err == ESP_OK && (err = bus_take()) == ESP_OK) {
        spi_transaction_t cmd = { .flags = SPI_TRANS_USE_TXDATA, .length = 8, .tx_data = { ILI_RAMWR } };
        err = spi_device_polling_transmit(s_lcd, &cmd);
        gpio_set_level(LCD_PIN_DC, 1);

        spi_transaction_t trans[2];
        bool in_flight = false;
        for (int y = y0, band = 0; err == ESP_OK && y < y1; y += BAND_ROWS, band++) {
            int rows = y1 - y < BAND_ROWS ? y1 - y : BAND_ROWS;
            uint8_t *buf = bufs[band & 1];
            for (int i = 0; i < rows; i++) {
                compose_row(buf + 2 * LCD_WIDTH * i, y + i);
            }
            spi_transaction_t *done;
            if (in_flight) {
                err = spi_device_get_trans_result(s_lcd, &done, portMAX_DELAY);
                in_flight = false;
            }
            if (err == ESP_OK) {
                trans[band & 1] = (spi_transaction_t) { .length = 8 * 2 * LCD_WIDTH * rows, .tx_buffer = buf };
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

// --- Touch -----------------------------------------------------------------

// Steps the brightness on each tap (touch down) and saves it once the
// taps have settled.
static void touch_task(void *arg)
{
    esp_err_t err = touch_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no touch panel (%s): brightness stays fixed", esp_err_to_name(err));
        vTaskDelete(NULL);
    }
    bool was_down = false;
    bool dirty = false;
    int64_t changed_at = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TOUCH_POLL_MS));
        bool down;
        if (touch_is_down(&down) != ESP_OK) {
            continue;
        }
        if (down && !was_down) {
            s_level = (s_level + 1) % LEVEL_COUNT;
            backlight_set(s_level);
            draw_rows(REDRAW_Y0, REDRAW_Y1);
            dirty = true;
            changed_at = esp_timer_get_time();
        }
        was_down = down;
        if (dirty && esp_timer_get_time() - changed_at >= SAVE_DELAY_US) {
            level_save(s_level);
            dirty = false;
        }
    }
}

esp_err_t display_start(const clip_t *clip, bool from_sd)
{
    esp_err_t err = settings_init();
    if (err == ESP_OK) {
        s_level = level_load();
    } else {
        ESP_LOGW(TAG, "no NVS (%s): brightness is not saved", esp_err_to_name(err));
    }

    make_screen(clip, from_sd);
    ESP_RETURN_ON_ERROR(lcd_init(), TAG, "LCD init failed");
    err = draw_rows(0, LCD_HEIGHT);
    s_screen.thumb = NULL;  // the caller frees it next
    ESP_RETURN_ON_ERROR(err, TAG, "drawing failed");
    // Light up only once there is a picture: the panel RAM starts as noise.
    ESP_RETURN_ON_ERROR(command(ILI_DISPON, NULL, 0), TAG, "display on failed");
    ESP_RETURN_ON_ERROR(backlight_set(s_level), TAG, "backlight failed");

    if (xTaskCreate(touch_task, "touch", 4096, NULL, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "touch task creation failed");
    }
    return ESP_OK;
}
