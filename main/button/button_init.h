// -----------------------------------------------------------------------------------
// Copyright 2024, Gilles Zunino
// -----------------------------------------------------------------------------------

#pragma once

#include <esp_err.h>
#include <driver/gpio.h>

#include "iot_button.h"


esp_err_t configure_momentary_button(gpio_num_t buttonGpio, button_cb_t fn, void *usrData);