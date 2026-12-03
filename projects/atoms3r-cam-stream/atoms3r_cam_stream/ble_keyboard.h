// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_KB_PASSWORD_MAX_LEN 127
#define BLE_KB_WAKE_MS_MIN      200
#define BLE_KB_WAKE_MS_MAX      10000
#define BLE_KB_WAKE_MS_DEFAULT  1500
#define BLE_KB_KEY_MS_MIN       10
#define BLE_KB_KEY_MS_MAX       200
#define BLE_KB_KEY_MS_DEFAULT   30

typedef struct {
    bool ready;
    bool connected;
    bool encrypted;
    bool advertising;
    bool caps_lock;
    bool password_set;
    size_t password_len;
    uint16_t wake_delay_ms;
    uint16_t key_delay_ms;
    bool clear_before_type;
    bool busy;
    int bond_count;
    uint32_t unlock_count;
    char device_name[32];
    char last_result[64];
} ble_keyboard_status_t;

esp_err_t ble_keyboard_init(void);
void ble_keyboard_get_status(ble_keyboard_status_t *out);

esp_err_t ble_keyboard_set_password(const char *password);
esp_err_t ble_keyboard_clear_password(void);

esp_err_t ble_keyboard_set_config(uint16_t wake_delay_ms, uint16_t key_delay_ms, bool clear_before_type);

/* Starts an asynchronous BLE HID task:
 *  - ble_keyboard_trigger_unlock(): wake Mac -> wait wake_delay_ms -> optional Cmd+A+Backspace -> type password -> Enter
 *  - ble_keyboard_trigger_wake():   send Shift + Backspace wake pulse only
 * Returns ESP_OK if started, ESP_ERR_INVALID_STATE if disconnected/missing password,
 * ESP_ERR_TIMEOUT if an operation is already in progress. */
esp_err_t ble_keyboard_trigger_unlock(void);
esp_err_t ble_keyboard_trigger_wake(void);

/* Disconnects active host (if any), clears all stored BLE bonds in NVS, and restarts fast advertising. */
esp_err_t ble_keyboard_clear_bonds(void);

#ifdef __cplusplus
}
#endif
