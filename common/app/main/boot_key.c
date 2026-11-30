// SPDX-License-Identifier: MIT
#include <stdbool.h>
#include "driver/gpio.h"
#include "esp_rom_sys.h"

static bool boot_key_held(void)
{
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << BOOT_KEY_GPIO,
        .mode = GPIO_MODE_INPUT,
        // ESP32 input-only pins use the external button pull-up.
        .pull_up_en = GPIO_IS_VALID_OUTPUT_GPIO(BOOT_KEY_GPIO) ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
    };
    if (gpio_config(&input) != ESP_OK) return false;
    esp_rom_delay_us(30);  // Let the input settle before sampling.
    bool held = gpio_get_level(BOOT_KEY_GPIO) == 0;
    for (unsigned i = 0; held && i < 5; ++i) {
        esp_rom_delay_us(10000);
        held = gpio_get_level(BOOT_KEY_GPIO) == 0;
    }
    gpio_reset_pin(BOOT_KEY_GPIO);
    return held;
}

#include "eh_agent.h"
#include "esp_log.h"
#include "nvs_flash.h"

void __real_app_main(void);

// Run before the application starts its network, display, or peripheral drivers.
void __wrap_app_main(void)
{
    if (boot_key_held()) {
        esp_err_t err = nvs_flash_init();
        if (err == ESP_OK) err = eh_enter_bootloader();
        if (err != ESP_OK) ESP_LOGE("boot_key", "Recovery failed: %s", esp_err_to_name(err));
    }
    __real_app_main();
}
