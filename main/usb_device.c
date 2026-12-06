#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "esp_system.h"
#include "soc/rtc_cntl_reg.h"
#include "tusb.h"
#include "usb_device.h"

static const char *TAG = "usb";

static usb_phy_handle_t s_phy;

static void tusb_task(void *arg)
{
    for (;;) {
        tud_task();
    }
}

void tud_mount_cb(void)
{
    ESP_LOGI(TAG, "mounted");
}

void tud_umount_cb(void)
{
    ESP_LOGI(TAG, "unmounted");
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    ESP_LOGI(TAG, "suspended");
}

void tud_resume_cb(void)
{
    ESP_LOGI(TAG, "resumed");
}

// Vendor request (host to device, recipient device) that reboots the chip
// into ROM download mode. Uses EP0 only, so it costs no FIFO.
#define REQ_ENTER_DOWNLOAD 0xDF

static void download_reboot_task(void *arg)
{
    // Let the status stage of the control transfer reach the host first.
    vTaskDelay(pdMS_TO_TICKS(50));
    tud_disconnect();
    vTaskDelay(pdMS_TO_TICKS(50));
    // Both registers live in the RTC domain and survive esp_restart():
    // give the PHY back to USB-Serial/JTAG (the ROM's download port) and
    // ask the ROM to boot into download mode regardless of the straps.
    REG_CLR_BIT(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL);
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request)
{
    if (request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_DEVICE ||
        request->bmRequestType_bit.direction != TUSB_DIR_OUT ||
        request->bRequest != REQ_ENTER_DOWNLOAD || request->wLength != 0) {
        return false; // stall
    }
    if (stage == CONTROL_STAGE_SETUP) {
        return tud_control_status(rhport, request);
    }
    if (stage == CONTROL_STAGE_ACK) {
        xTaskCreate(download_reboot_task, "dlreboot", 2048, NULL, 10, NULL);
    }
    return true;
}

esp_err_t usb_device_start(void)
{
    // From here on the USB port belongs to the OTG controller: the
    // USB-Serial/JTAG console disappears until the next reset.
    usb_phy_config_t phy_conf = {
        .controller = USB_PHY_CTRL_OTG,
        .otg_mode = USB_OTG_MODE_DEVICE,
        .target = USB_PHY_TARGET_INT,
    };
    ESP_RETURN_ON_ERROR(usb_new_phy(&phy_conf, &s_phy), TAG, "USB PHY init failed");
    ESP_RETURN_ON_FALSE(tusb_init(), ESP_FAIL, TAG, "TinyUSB init failed");
    BaseType_t ok = xTaskCreatePinnedToCore(tusb_task, "tinyusb", 4096, NULL, 6, NULL, 0);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "TinyUSB task creation failed");
    return ESP_OK;
}
