// SPDX-License-Identifier: MIT
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Turns the matrix off and configures the button. Call it first in app_main().
void led_web_hardware_init(void);
// Loads the saved settings, starts the LED task, the web server on port 80 and the led
// command. Call it after eh_agent_start().
esp_err_t led_web_start(void);

#ifdef __cplusplus
}
#endif
