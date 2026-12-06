// -----------------------------------------------------------------------------------
// Copyright 2024, Gilles Zunino
// -----------------------------------------------------------------------------------

#include <esp_check.h>

#include "button_gpio.h"

#include "button/button_init.h"


static const char* ButtonTag = "button";


static button_handle_t s_pairing_btn = NULL;


esp_err_t configure_momentary_button(gpio_num_t buttonGpio, button_cb_t fn, void *usrData) {
    ESP_RETURN_ON_FALSE((buttonGpio >= GPIO_NUM_0) && (buttonGpio < GPIO_NUM_MAX), ESP_ERR_INVALID_ARG, ButtonTag, "Invalid button GPIO '%" PRId32 "'", (int32_t) buttonGpio);
    ESP_RETURN_ON_FALSE(fn != NULL, ESP_ERR_INVALID_ARG, ButtonTag, "NULL button handler 'fn'");

    const button_config_t pairing_btn_cfg = {
        .long_press_time = BUTTON_LONG_PRESS_TIME_MS,
        .short_press_time = BUTTON_SHORT_PRESS_TIME_MS
    };
    const button_gpio_config_t pairing_btn_gpio_cfg = {
        .gpio_num = buttonGpio,
        .active_level = 0,
        .disable_pull = false,
        .enable_power_save = false
    };

    // Create a GPIO button on the given GPIO pin
    esp_err_t ret = ESP_OK;
    button_handle_t staging_btn_handle = NULL;
    ESP_GOTO_ON_ERROR(iot_button_new_gpio_device(&pairing_btn_cfg, &pairing_btn_gpio_cfg, &staging_btn_handle), cleanup, ButtonTag, "iot_button_new_gpio_device() failed");
    ESP_GOTO_ON_FALSE(staging_btn_handle != NULL, ESP_FAIL, cleanup, ButtonTag, "iot_button_new_gpio_device() failed");

    //
    // Register various styles of button interaction
    // - Long Press for x seconds   -> Pairing mode
    // - n Clicks                   -> Factory Reset
    //
    button_event_args_t pairing_btn_long_press = {
        .long_press.press_time = 5 * 1000
    };
    ESP_GOTO_ON_ERROR(iot_button_register_cb(staging_btn_handle, BUTTON_LONG_PRESS_UP, &pairing_btn_long_press, fn, usrData), cleanup, ButtonTag, "iot_button_register_cb(BUTTON_LONG_PRESS_UP) failed");
    
    button_event_args_t pairing_btn_multiple_clicks = {
        .multiple_clicks.clicks = 5
    };
    ESP_GOTO_ON_ERROR(iot_button_register_cb(staging_btn_handle, BUTTON_MULTIPLE_CLICK, &pairing_btn_multiple_clicks, fn, usrData), cleanup, ButtonTag, "iot_button_register_cb(BUTTON_MULTIPLE_CLICK) failed");
    
    // Capture button handle on success
    s_pairing_btn = staging_btn_handle;

    return ESP_OK;

cleanup:
    esp_err_t cleanup_err = iot_button_delete(staging_btn_handle);
    ESP_LOGE(ButtonTag, "Failed to iot_button_delete() -> (%" PRId32 ")", (int32_t) cleanup_err);
    return ret;
}