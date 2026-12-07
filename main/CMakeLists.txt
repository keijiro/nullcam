idf_component_register(
    SRCS "main.c" "clip.c" "clip_stream.c" "video.c" "audio.c" "usb_device.c" "usb_descriptors.c" "diag.c" "sdcard.c" "board.c" "display.c" "touch.c"
    INCLUDE_DIRS "." "usb"
    PRIV_REQUIRES esp_partition esp_timer esp_hw_support esp_psram fatfs esp_driver_sdspi esp_driver_i2c esp_driver_gpio esp_driver_spi nvs_flash)

# TinyUSB is built with this project's tusb_config.h. The UAC component's
# headers (tusb_uac/) are shared too: its descriptor macros and class
# settings are used by our composite descriptor.
idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
idf_component_get_property(uac_dir espressif__usb_device_uac COMPONENT_DIR)
target_include_directories(${tusb_lib} PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/usb" "${uac_dir}/tusb_uac")

# diag.c counts dropped isochronous packets by wrapping TinyUSB's DCD
# event entry point.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=dcd_event_handler")

# usb_descriptors.c puts the clip's largest frame size into the video
# probe/commit replies by wrapping TinyUSB's control transfer entry point.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=tud_control_xfer")

# `idf.py flash` also writes the default clip into the "clip" partition: a
# still "No microSD card inserted" screen, played when there is no SD clip.
esptool_py_flash_to_partition(flash "clip" "${PROJECT_DIR}/assets/nocard.dcv")
