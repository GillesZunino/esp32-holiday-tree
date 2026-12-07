// -----------------------------------------------------------------------------------
// Copyright 2024, Gilles Zunino
// -----------------------------------------------------------------------------------

#include <esp_check.h>

#include "button_gpio.h"

#include "button/button_init.h"


static const char* ButtonTag = "button";


// Press the button for 5s or longer to trigger pairing mode
static uint16_t PairingLongPressTimeMs = 5 * 1000;


static button_handle_t s_pairing_btn = NULL;


esp_err_t configure_momentary_button(gpio_num_t buttonGpio, button_cb_t fn, void *usrData) {
    ESP_RETURN_ON_FALSE((buttonGpio >= GPIO_NUM_0) && (buttonGpio < GPIO_NUM_MAX), ESP_ERR_INVALID_ARG, ButtonTag, "Invalid button GPIO '%" PRId32 "'", (int32_t) buttonGpio);
    ESP_RETURN_ON_FALSE(fn != NULL, ESP_ERR_INVALID_ARG, ButtonTag, "NULL button handler 'fn'");

    const button_config_t pairing_btn_cfg = {
        .long_press_time = 0,
        .short_press_time = 350
    };
    const button_gpio_config_t pairing_btn_gpio_cfg = {
        .gpio_num = buttonGpio,
        .active_level = 0,
        .disable_pull = false,
        .enable_power_save = false
    };

    // Create a GPIO button on the given GPIO pin - It needs to support pull up / pull down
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
        .long_press.press_time = PairingLongPressTimeMs
    };
    ESP_GOTO_ON_ERROR(iot_button_register_cb(staging_btn_handle, BUTTON_LONG_PRESS_START,  &pairing_btn_long_press, fn, usrData), cleanup, ButtonTag, "iot_button_register_cb(BUTTON_LONG_PRESS_START) failed");
    ESP_GOTO_ON_ERROR(iot_button_register_cb(staging_btn_handle, BUTTON_PRESS_UP, NULL, fn, usrData), cleanup, ButtonTag, "iot_button_register_cb(BUTTON_PRESS_UP) failed");
    
    // Capture button handle on success
    s_pairing_btn = staging_btn_handle;

    return ESP_OK;

cleanup:
    esp_err_t cleanup_err = iot_button_delete(staging_btn_handle);
    ESP_LOGE(ButtonTag, "Failed to iot_button_delete() -> (%" PRId32 ")", (int32_t) cleanup_err);
    return ret;
}