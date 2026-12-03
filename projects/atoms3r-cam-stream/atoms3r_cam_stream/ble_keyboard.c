// SPDX-License-Identifier: MIT
#include "ble_keyboard.h"
#include "ble_hid_keymap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "eh_agent.h"
#include "esp_bt.h"
#include "esp_check.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_kb";

/* Keep <= 15 chars so Flags + Appearance + TX Power + HID UUID16 + Complete Name fit in 31-byte adv PDU. */
#define BLE_KB_DEVICE_NAME   "cam3r-KB"
#define BLE_KB_NVS_NAMESPACE "cam_kb"
#define BLE_KB_NVS_KEY_PWD   "pwd"
#define BLE_KB_NVS_KEY_WAKE  "wake_ms"
#define BLE_KB_NVS_KEY_KEYMS "key_ms"
#define BLE_KB_NVS_KEY_CLEAR "clr_pre"

#define REPORT_ID_KEYBOARD   1
#define KEYBOARD_REPORT_LEN  8

/* Standard 6-key USB HID keyboard report descriptor with 1-byte LED output report. */
static const uint8_t s_report_map[] = {
    0x05, 0x01,        /* Usage Page (Generic Desktop)       */
    0x09, 0x06,        /* Usage (Keyboard)                   */
    0xA1, 0x01,        /* Collection (Application)           */
    0x85, REPORT_ID_KEYBOARD,
    /* Modifier byte */
    0x05, 0x07,        /*   Usage Page (Keyboard/Keypad)     */
    0x19, 0xE0,        /*   Usage Min (Left Ctrl)            */
    0x29, 0xE7,        /*   Usage Max (Right GUI)            */
    0x15, 0x00,        /*   Logical Min (0)                  */
    0x25, 0x01,        /*   Logical Max (1)                  */
    0x75, 0x01,        /*   Report Size (1)                  */
    0x95, 0x08,        /*   Report Count (8)                 */
    0x81, 0x02,        /*   Input (Data,Var,Abs)             */
    /* Reserved byte */
    0x95, 0x01,        /*   Report Count (1)                 */
    0x75, 0x08,        /*   Report Size (8)                  */
    0x81, 0x01,        /*   Input (Const)                    */
    /* LED output report (Num, Caps, Scroll, Compose, Kana + 3 pad bits) */
    0x95, 0x05,        /*   Report Count (5)                 */
    0x75, 0x01,        /*   Report Size (1)                  */
    0x05, 0x08,        /*   Usage Page (LEDs)                */
    0x19, 0x01,        /*   Usage Min (Num Lock)             */
    0x29, 0x05,        /*   Usage Max (Kana)                 */
    0x91, 0x02,        /*   Output (Data,Var,Abs)            */
    0x95, 0x01,        /*   Report Count (1)                 */
    0x75, 0x03,        /*   Report Size (3)                  */
    0x91, 0x01,        /*   Output (Const)                   */
    /* 6-key rollover array */
    0x95, 0x06,        /*   Report Count (6)                 */
    0x75, 0x08,        /*   Report Size (8)                  */
    0x15, 0x00,        /*   Logical Min (0)                  */
    0x25, 0x65,        /*   Logical Max (101)                */
    0x05, 0x07,        /*   Usage Page (Keyboard/Keypad)     */
    0x19, 0x00,        /*   Usage Min (0)                    */
    0x29, 0x65,        /*   Usage Max (101)                  */
    0x81, 0x00,        /*   Input (Data,Array)               */
    0xC0,              /* End Collection                     */
};

static esp_hid_raw_report_map_t s_report_maps[] = {
    { .data = s_report_map, .len = sizeof(s_report_map) },
};

static const esp_hid_device_config_t s_hid_config = {
    .vendor_id = 0x303A,
    .product_id = 0x4004,
    .version = 0x0100,
    .device_name = BLE_KB_DEVICE_NAME,
    .manufacturer_name = "M5Stack",
    .serial_number = "ATOMS3R-KB",
    .report_maps = s_report_maps,
    .report_maps_len = 1,
};

/* Provided by NimBLE's store/config module (no public header in IDF). */
void ble_store_config_init(void);

static SemaphoreHandle_t s_mutex = NULL;
static esp_hidd_dev_t *s_hid_dev = NULL;
static struct ble_hs_adv_fields s_adv_fields;
static struct ble_hs_adv_fields s_rsp_fields;

static bool s_ready = false;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static bool s_connected = false;
static bool s_encrypted = false;
static uint8_t s_led_state = 0;
static bool s_pending_clear_bonds = false;

static char s_password[BLE_KB_PASSWORD_MAX_LEN + 1] = {0};
static size_t s_password_len = 0;
static uint16_t s_wake_delay_ms = BLE_KB_WAKE_MS_DEFAULT;
static uint16_t s_key_delay_ms = BLE_KB_KEY_MS_DEFAULT;
static bool s_clear_before_type = true;

static bool s_busy = false;
static uint32_t s_unlock_count = 0;
static char s_last_result[64] = "idle";

static void start_advertising(bool fast);

static void set_last_result(const char *msg)
{
    if (!s_mutex) {
        return;
    }
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        snprintf(s_last_result, sizeof(s_last_result), "%s", msg ? msg : "");
        xSemaphoreGive(s_mutex);
    }
}

static void load_nvs_settings(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(BLE_KB_NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return;
    }

    size_t len = sizeof(s_password);
    char tmp[BLE_KB_PASSWORD_MAX_LEN + 1] = {0};
    if (nvs_get_str(h, BLE_KB_NVS_KEY_PWD, tmp, &len) == ESP_OK && len > 1) {
        if (ble_hid_validate_password(tmp, BLE_KB_PASSWORD_MAX_LEN)) {
            memcpy(s_password, tmp, len);
            s_password[BLE_KB_PASSWORD_MAX_LEN] = '\0';
            s_password_len = strlen(s_password);
            ESP_LOGI(TAG, "Loaded saved unlock password (len=%zu)", s_password_len);
        }
    }
    memset(tmp, 0, sizeof(tmp));

    uint16_t wake_ms = BLE_KB_WAKE_MS_DEFAULT;
    if (nvs_get_u16(h, BLE_KB_NVS_KEY_WAKE, &wake_ms) == ESP_OK &&
        wake_ms >= BLE_KB_WAKE_MS_MIN && wake_ms <= BLE_KB_WAKE_MS_MAX) {
        s_wake_delay_ms = wake_ms;
    }

    uint16_t key_ms = BLE_KB_KEY_MS_DEFAULT;
    if (nvs_get_u16(h, BLE_KB_NVS_KEY_KEYMS, &key_ms) == ESP_OK &&
        key_ms >= BLE_KB_KEY_MS_MIN && key_ms <= BLE_KB_KEY_MS_MAX) {
        s_key_delay_ms = key_ms;
    }

    uint8_t clr = 1;
    if (nvs_get_u8(h, BLE_KB_NVS_KEY_CLEAR, &clr) == ESP_OK) {
        s_clear_before_type = (clr != 0);
    }

    nvs_close(h);
}

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "BLE connect failed (status=%d), restarting adv", event->connect.status);
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_connected = false;
            s_encrypted = false;
            start_advertising(true);
            break;
        }
        s_conn_handle = event->connect.conn_handle;
        s_connected = true;
        s_encrypted = false;
        s_led_state = 0;
        ESP_LOGI(TAG, "BLE host connected (handle=%u)", s_conn_handle);
        {
            struct ble_gap_conn_desc desc;
            if (ble_gap_conn_find(s_conn_handle, &desc) == 0) {
                if (desc.sec_state.encrypted) {
                    s_encrypted = true;
                } else {
                    /* Ask macOS to encrypt and persist the HID bond immediately. */
                    int sec_rc = ble_gap_security_initiate(s_conn_handle);
                    if (sec_rc != 0) {
                        ESP_LOGW(TAG, "ble_gap_security_initiate rc=%d", sec_rc);
                    }
                }
            }
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "BLE host disconnected (reason=%d)", event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_connected = false;
        s_encrypted = false;
        s_led_state = 0;
        if (s_pending_clear_bonds) {
            s_pending_clear_bonds = false;
            int rc = ble_store_clear();
            ESP_LOGI(TAG, "Cleared BLE bonds after disconnect (rc=%d)", rc);
            set_last_result(rc == 0 ? "bonds_cleared" : "clear_bonds_failed");
        }
        start_advertising(true);
        break;

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (event->enc_change.status == 0) {
            s_encrypted = true;
            ESP_LOGI(TAG, "BLE link encrypted");
            if (s_hid_dev) {
                esp_hidd_dev_battery_set(s_hid_dev, 100);
            }
        } else {
            s_encrypted = false;
            ESP_LOGW(TAG, "BLE encryption failed (status=%d)", event->enc_change.status);
        }
        break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
            start_advertising(true);
        }
        break;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    default:
        break;
    }
    return 0;
}

static void start_advertising(bool fast)
{
    (void)fast;
    if (ble_gap_adv_active() || s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        return;
    }

    int rc = ble_gap_adv_set_fields(&s_adv_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed: %d", rc);
        return;
    }

    rc = ble_gap_adv_rsp_set_fields(&s_rsp_fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_adv_rsp_set_fields failed: %d", rc);
    }

    /* USB-powered board with Wi-Fi coexistence: stay at Apple-recommended 30..50 ms
     * continuously so macOS Bluetooth Settings discovers cam3r-KB immediately. */
    struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
        .itvl_min = BLE_GAP_ADV_ITVL_MS(30),
        .itvl_max = BLE_GAP_ADV_ITVL_MS(50),
    };

    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &params, gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: %d", rc);
        return;
    }
    ESP_LOGI(TAG, "BLE advertising started as '%s' (30-50ms)", BLE_KB_DEVICE_NAME);
}

static void hidd_event_cb(void *args, esp_event_base_t base, int32_t id, void *data)
{
    (void)args;
    (void)base;
    esp_hidd_event_data_t *param = (esp_hidd_event_data_t *)data;

    switch ((esp_hidd_event_t)id) {
    case ESP_HIDD_START_EVENT:
        ESP_LOGI(TAG, "HID device started");
        if (s_hid_dev) {
            esp_hidd_dev_battery_set(s_hid_dev, 100);
        }
        start_advertising(true);
        break;

    case ESP_HIDD_CONNECT_EVENT:
        s_connected = true;
        ESP_LOGI(TAG, "HID connected");
        break;

    case ESP_HIDD_DISCONNECT_EVENT:
        s_connected = false;
        s_encrypted = false;
        s_led_state = 0;
        ESP_LOGI(TAG, "HID disconnected");
        if (!s_pending_clear_bonds) {
            start_advertising(true);
        }
        break;

    case ESP_HIDD_OUTPUT_EVENT:
        if (param && param->output.data && param->output.length >= 1) {
            s_led_state = param->output.data[0];
            ESP_LOGI(TAG, "HID LED report: 0x%02x (caps_lock=%d)",
                     s_led_state, (s_led_state & 0x02) ? 1 : 0);
        }
        break;

    default:
        break;
    }
}

static bool hid_ready_to_send(void)
{
    return s_hid_dev != NULL && s_connected && esp_hidd_dev_connected(s_hid_dev);
}

static esp_err_t send_key_report(uint8_t modifier, uint8_t keycode, uint16_t hold_ms, uint16_t gap_ms)
{
    if (!hid_ready_to_send()) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t report[KEYBOARD_REPORT_LEN] = { modifier, 0, keycode, 0, 0, 0, 0, 0 };
    esp_err_t err = esp_hidd_dev_input_set(s_hid_dev, 0, REPORT_ID_KEYBOARD, report, sizeof(report));
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(hold_ms));

    memset(report, 0, sizeof(report));
    err = esp_hidd_dev_input_set(s_hid_dev, 0, REPORT_ID_KEYBOARD, report, sizeof(report));
    if (err != ESP_OK) {
        return err;
    }
    if (gap_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(gap_ms));
    }
    return ESP_OK;
}

typedef enum {
    KB_ACTION_WAKE = 0,
    KB_ACTION_UNLOCK = 1,
} kb_action_t;

static void kb_worker_task(void *arg)
{
    kb_action_t action = (kb_action_t)(uintptr_t)arg;

    char pwd_copy[BLE_KB_PASSWORD_MAX_LEN + 1] = {0};
    size_t pwd_len = 0;
    uint16_t wake_ms = BLE_KB_WAKE_MS_DEFAULT;
    uint16_t key_ms = BLE_KB_KEY_MS_DEFAULT;
    bool clear_pre = true;

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        pwd_len = s_password_len;
        if (pwd_len > 0 && pwd_len <= BLE_KB_PASSWORD_MAX_LEN) {
            memcpy(pwd_copy, s_password, pwd_len);
            pwd_copy[pwd_len] = '\0';
        }
        wake_ms = s_wake_delay_ms;
        key_ms = s_key_delay_ms;
        clear_pre = s_clear_before_type;
        xSemaphoreGive(s_mutex);
    }

    esp_err_t err = ESP_OK;

    /* Step 1: Wake display / lock screen safely without inserting text or sleeping screen.
     * Left Shift wakes display; Backspace is a real non-modifier keycode that wakes sleep/screensaver
     * and never types a character, switches users, or turns off the screen. */
    ESP_LOGI(TAG, "Sending BLE wake pulse (action=%s)", action == KB_ACTION_UNLOCK ? "unlock" : "wake");
    err = send_key_report(BLE_HID_MOD_LSHIFT, BLE_HID_KEY_NONE, 30, 60);
    if (err == ESP_OK) {
        err = send_key_report(BLE_HID_MOD_NONE, BLE_HID_KEY_BACKSPACE, 30, 0);
    }

    if (err == ESP_OK && action == KB_ACTION_UNLOCK) {
        /* Step 2: Wait for macOS display and lock-screen password field to wake and focus. */
        uint32_t waited = 0;
        while (waited < wake_ms) {
            uint32_t step = (wake_ms - waited > 100) ? 100 : (wake_ms - waited);
            vTaskDelay(pdMS_TO_TICKS(step));
            waited += step;
            if (!hid_ready_to_send()) {
                err = ESP_ERR_INVALID_STATE;
                break;
            }
        }

        /* Step 3: Clear any stray characters in the password field (Cmd+A, Backspace). */
        if (err == ESP_OK && clear_pre) {
            err = send_key_report(BLE_HID_MOD_LGUI, BLE_HID_KEY_A, 30, 50);
            if (err == ESP_OK) {
                err = send_key_report(BLE_HID_MOD_NONE, BLE_HID_KEY_BACKSPACE, 30, 140);
            }
        }

        /* Step 4: Type saved password character by character. */
        uint16_t hold_ms = key_ms;
        uint16_t gap_ms = (uint16_t)(key_ms + 10);
        for (size_t i = 0; err == ESP_OK && i < pwd_len; i++) {
            ble_hid_key_t k = {0};
            if (!ble_hid_ascii_to_key((uint8_t)pwd_copy[i], &k)) {
                err = ESP_ERR_INVALID_ARG;
                break;
            }
            err = send_key_report(k.modifier, k.keycode, hold_ms, gap_ms);
        }

        /* Step 5: Press Enter to submit password and unlock. */
        if (err == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(100));
            err = send_key_report(BLE_HID_MOD_NONE, BLE_HID_KEY_ENTER, 35, 0);
        }
    }

    /* Wipe stack password copy immediately. */
    memset(pwd_copy, 0, sizeof(pwd_copy));

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        s_busy = false;
        if (err == ESP_OK) {
            if (action == KB_ACTION_UNLOCK) {
                s_unlock_count++;
                snprintf(s_last_result, sizeof(s_last_result), "unlock_sent");
            } else {
                snprintf(s_last_result, sizeof(s_last_result), "wake_sent");
            }
        } else {
            snprintf(s_last_result, sizeof(s_last_result), "failed:%s", esp_err_to_name(err));
        }
        xSemaphoreGive(s_mutex);
    }

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "BLE %s sequence completed", action == KB_ACTION_UNLOCK ? "unlock" : "wake");
        if (eh_connected()) {
            eh_event(action == KB_ACTION_UNLOCK ? "ble_unlock" : "ble_wake", "{\"ok\":true}");
        }
    } else {
        ESP_LOGW(TAG, "BLE %s sequence failed: %s",
                 action == KB_ACTION_UNLOCK ? "unlock" : "wake", esp_err_to_name(err));
        if (eh_connected()) {
            eh_event(action == KB_ACTION_UNLOCK ? "ble_unlock" : "ble_wake", "{\"ok\":false}");
        }
    }

    vTaskDelete(NULL);
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void init_adv_fields(void)
{
    static const ble_uuid16_t hid_uuid = BLE_UUID16_INIT(0x1812);

    memset(&s_adv_fields, 0, sizeof(s_adv_fields));
    s_adv_fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    s_adv_fields.appearance = ESP_HID_APPEARANCE_KEYBOARD;
    s_adv_fields.appearance_is_present = 1;
    s_adv_fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    s_adv_fields.tx_pwr_lvl_is_present = 1;
    s_adv_fields.name = (const uint8_t *)BLE_KB_DEVICE_NAME;
    s_adv_fields.name_len = strlen(BLE_KB_DEVICE_NAME);
    s_adv_fields.name_is_complete = 1;
    s_adv_fields.uuids16 = &hid_uuid;
    s_adv_fields.num_uuids16 = 1;
    s_adv_fields.uuids16_is_complete = 1;

    memset(&s_rsp_fields, 0, sizeof(s_rsp_fields));
    s_rsp_fields.name = (const uint8_t *)BLE_KB_DEVICE_NAME;
    s_rsp_fields.name_len = strlen(BLE_KB_DEVICE_NAME);
    s_rsp_fields.name_is_complete = 1;
}

esp_err_t ble_keyboard_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
        if (!s_mutex) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* Load saved password and timing parameters from NVS (never erase shared NVS). */
    load_nvs_settings();

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_bt_controller_init(&bt_cfg), TAG, "bt controller init failed");
    ESP_RETURN_ON_ERROR(esp_bt_controller_enable(ESP_BT_MODE_BLE), TAG, "bt controller enable failed");
    esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, ESP_PWR_LVL_P9);
    esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, ESP_PWR_LVL_P9);
    ESP_RETURN_ON_ERROR(esp_nimble_init(), TAG, "esp_nimble_init failed");

    init_adv_fields();

    /* Just Works + LE Secure Connections + NVS bonding (required by macOS for BLE HID). */
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ESP_RETURN_ON_ERROR(
        esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE, hidd_event_cb, &s_hid_dev),
        TAG, "esp_hidd_dev_init failed");

    ble_svc_gap_device_name_set(BLE_KB_DEVICE_NAME);
    ble_svc_gap_device_appearance_set(ESP_HID_APPEARANCE_KEYBOARD);

    ble_store_config_init();
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    ESP_RETURN_ON_ERROR(esp_nimble_enable(nimble_host_task), TAG, "esp_nimble_enable failed");

    s_ready = true;
    set_last_result("ready");
    ESP_LOGI(TAG, "BLE HID Keyboard initialized as '%s'", BLE_KB_DEVICE_NAME);
    return ESP_OK;
}

void ble_keyboard_get_status(ble_keyboard_status_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    snprintf(out->device_name, sizeof(out->device_name), "%s", BLE_KB_DEVICE_NAME);

    int bonds = 0;
    if (s_ready) {
        int our_bonds = 0;
        int peer_bonds = 0;
        ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &our_bonds);
        ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &peer_bonds);
        bonds = (our_bonds > peer_bonds) ? our_bonds : peer_bonds;
    }

    if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        out->ready = s_ready;
        out->connected = hid_ready_to_send();
        out->encrypted = out->connected && s_encrypted;
        out->advertising = s_ready && (ble_gap_adv_active() != 0);
        out->caps_lock = out->connected && ((s_led_state & 0x02) != 0);
        out->password_set = (s_password_len > 0);
        out->password_len = s_password_len;
        out->wake_delay_ms = s_wake_delay_ms;
        out->key_delay_ms = s_key_delay_ms;
        out->clear_before_type = s_clear_before_type;
        out->busy = s_busy;
        out->bond_count = bonds;
        out->unlock_count = s_unlock_count;
        snprintf(out->last_result, sizeof(out->last_result), "%s", s_last_result);
        xSemaphoreGive(s_mutex);
    }
}

esp_err_t ble_keyboard_set_password(const char *password)
{
    if (!ble_hid_validate_password(password, BLE_KB_PASSWORD_MAX_LEN)) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(BLE_KB_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, BLE_KB_NVS_KEY_PWD, password);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return err;
    }

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        memset(s_password, 0, sizeof(s_password));
        size_t len = strlen(password);
        memcpy(s_password, password, len);
        s_password_len = len;
        snprintf(s_last_result, sizeof(s_last_result), "password_saved");
        xSemaphoreGive(s_mutex);
    }
    ESP_LOGI(TAG, "Saved unlock password to NVS (len=%zu)", strlen(password));
    return ESP_OK;
}

esp_err_t ble_keyboard_clear_password(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(BLE_KB_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        esp_err_t erase_err = nvs_erase_key(h, BLE_KB_NVS_KEY_PWD);
        if (erase_err == ESP_OK || erase_err == ESP_ERR_NVS_NOT_FOUND) {
            err = nvs_commit(h);
        } else {
            err = erase_err;
        }
        nvs_close(h);
    }

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        memset(s_password, 0, sizeof(s_password));
        s_password_len = 0;
        snprintf(s_last_result, sizeof(s_last_result), "password_cleared");
        xSemaphoreGive(s_mutex);
    }
    ESP_LOGI(TAG, "Cleared saved unlock password");
    return err;
}

esp_err_t ble_keyboard_set_config(uint16_t wake_delay_ms, uint16_t key_delay_ms, bool clear_before_type)
{
    if (wake_delay_ms < BLE_KB_WAKE_MS_MIN || wake_delay_ms > BLE_KB_WAKE_MS_MAX ||
        key_delay_ms < BLE_KB_KEY_MS_MIN || key_delay_ms > BLE_KB_KEY_MS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(BLE_KB_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u16(h, BLE_KB_NVS_KEY_WAKE, wake_delay_ms);
    if (err == ESP_OK) {
        err = nvs_set_u16(h, BLE_KB_NVS_KEY_KEYMS, key_delay_ms);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(h, BLE_KB_NVS_KEY_CLEAR, clear_before_type ? 1 : 0);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return err;
    }

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
        s_wake_delay_ms = wake_delay_ms;
        s_key_delay_ms = key_delay_ms;
        s_clear_before_type = clear_before_type;
        snprintf(s_last_result, sizeof(s_last_result), "config_saved");
        xSemaphoreGive(s_mutex);
    }
    ESP_LOGI(TAG, "Saved BLE keyboard config: wake=%u ms, key=%u ms, clear_pre=%d",
             wake_delay_ms, key_delay_ms, clear_before_type ? 1 : 0);
    return ESP_OK;
}

static esp_err_t start_action(kb_action_t action)
{
    if (!s_ready || !hid_ready_to_send()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_busy) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_TIMEOUT;
    }
    if (action == KB_ACTION_UNLOCK && s_password_len == 0) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    s_busy = true;
    snprintf(s_last_result, sizeof(s_last_result),
             action == KB_ACTION_UNLOCK ? "unlocking" : "waking");
    xSemaphoreGive(s_mutex);

    if (xTaskCreate(kb_worker_task, "ble_kb_work", 4096, (void *)(uintptr_t)action, 5, NULL) != pdPASS) {
        if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE) {
            s_busy = false;
            snprintf(s_last_result, sizeof(s_last_result), "failed:no_mem");
            xSemaphoreGive(s_mutex);
        }
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t ble_keyboard_trigger_unlock(void)
{
    return start_action(KB_ACTION_UNLOCK);
}

esp_err_t ble_keyboard_trigger_wake(void)
{
    return start_action(KB_ACTION_WAKE);
}

esp_err_t ble_keyboard_clear_bonds(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        s_pending_clear_bonds = true;
        int rc = ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        if (rc != 0) {
            s_pending_clear_bonds = false;
            ESP_LOGW(TAG, "ble_gap_terminate failed: %d", rc);
            return ESP_FAIL;
        }
        set_last_result("clearing_bonds");
        return ESP_OK;
    }

    if (ble_gap_adv_active()) {
        ble_gap_adv_stop();
    }
    int rc = ble_store_clear();
    ESP_LOGI(TAG, "Cleared BLE bonds (rc=%d)", rc);
    set_last_result("bonds_cleared");
    start_advertising(true);
    return (rc == 0) ? ESP_OK : ESP_FAIL;
}
