// SPDX-License-Identifier: MIT
#include "led_board.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "led_strip.h"

static const char *TAG = "led_board";

static led_strip_handle_t s_strip;

void led_board_init(void)
{
    // GPIO 39 is input only and has no internal pull-up; the board pulls it up.
    const gpio_config_t button = {
        .pin_bit_mask = 1ULL << BOARD_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&button));

    // The SPI backend sends the 25 pixels by DMA. The ESP32's RMT has no DMA and refills
    // its buffer from an interrupt, which Wi-Fi can delay enough to garble the colors.
    const led_strip_config_t strip_config = {
        .strip_gpio_num = BOARD_LED_GPIO,
        .max_leds = LED_MATRIX_COUNT,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_WS2812,
    };
    const led_strip_spi_config_t spi_config = {
        .clk_src = SPI_CLK_SRC_DEFAULT,
        .spi_bus = SPI2_HOST,
        .flags.with_dma = true,
    };
    esp_err_t err = led_strip_new_spi_device(&strip_config, &spi_config, &s_strip);
    if (err != ESP_OK) {
        // Keep the web page and EspHub control working without the matrix.
        ESP_LOGE(TAG, "LED matrix driver failed: %s", esp_err_to_name(err));
        s_strip = NULL;
        return;
    }
    led_strip_clear(s_strip);
}

bool led_board_button_pressed(void)
{
    return gpio_get_level(BOARD_BUTTON_GPIO) == 0;
}

void led_board_write(const led_rgb_t frame[LED_MATRIX_COUNT])
{
    if (!s_strip) return;
    for (int i = 0; i < LED_MATRIX_COUNT; ++i) {
        led_strip_set_pixel(s_strip, i, frame[i].r, frame[i].g, frame[i].b);
    }
    led_strip_refresh(s_strip);
}
