// SPDX-License-Identifier: MIT
#include "driver/gpio.h"
#include "eh_agent.h"
#include "esp_rom_sys.h"
#include "nvs_flash.h"
#include "remote_app.hpp"

extern "C" void app_main(void) {
#ifndef BOOT_KEY_GPIO
    {
        gpio_config_t input = {};
        input.pin_bit_mask = 1ULL << GPIO_NUM_41;
        input.mode = GPIO_MODE_INPUT;
        input.pull_up_en = GPIO_PULLUP_ENABLE;
        input.pull_down_en = GPIO_PULLDOWN_DISABLE;
        input.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&input) == ESP_OK) {
            esp_rom_delay_us(30);
            bool held = (gpio_get_level(GPIO_NUM_41) == 0);
            for (unsigned i = 0; held && i < 5; ++i) {
                esp_rom_delay_us(10000);
                held = (gpio_get_level(GPIO_NUM_41) == 0);
            }
            gpio_reset_pin(GPIO_NUM_41);
            if (held && nvs_flash_init() == ESP_OK) {
                eh_enter_bootloader();
            }
        }
    }
#endif
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    stackchan_remote_start();
}
