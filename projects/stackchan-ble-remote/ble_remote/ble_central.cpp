#include "ble_central.hpp"

#include <cstring>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

namespace remote {

static const char *TAG = "BLE_CENTRAL";

namespace {

static SemaphoreHandle_t s_mtx = nullptr;
static volatile BleState s_state = BleState::INIT;
static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_svc_start = 0;
static uint16_t s_svc_end = 0;
static uint16_t s_ctrl_val_handle = 0;
static uint16_t s_status_val_handle = 0;
static volatile int8_t s_rssi = 0;

static grok_ble::StatusPacket s_status = {};
static bool s_has_status = false;

static ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(
    0x10, 0x8d, 0x0f, 0xc2, 0x74, 0x5b, 0x1e, 0x9a,
    0x92, 0x4f, 0x3b, 0x7c, 0x01, 0x00, 0xe5, 0xa8);
static ble_uuid128_t s_ctrl_uuid = BLE_UUID128_INIT(
    0x10, 0x8d, 0x0f, 0xc2, 0x74, 0x5b, 0x1e, 0x9a,
    0x92, 0x4f, 0x3b, 0x7c, 0x02, 0x00, 0xe5, 0xa8);
static ble_uuid128_t s_status_uuid = BLE_UUID128_INIT(
    0x10, 0x8d, 0x0f, 0xc2, 0x74, 0x5b, 0x1e, 0x9a,
    0x92, 0x4f, 0x3b, 0x7c, 0x03, 0x00, 0xe5, 0xa8);

static void start_scan();

static int on_dsc_disc(uint16_t conn_handle, const struct ble_gatt_error *error,
                       uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc, void *arg) {
    (void)chr_val_handle;
    (void)arg;
    if (error->status == 0 && dsc != nullptr) {
        if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) {
            uint8_t val[2] = {0x01, 0x00};  // Enable Notifications
            ble_gattc_write_flat(conn_handle, dsc->handle, val, sizeof(val), nullptr, nullptr);
            ESP_LOGI(TAG, "Subscribed to StackChan status notifications (cccd=%u)", dsc->handle);
        }
    }
    if (error->status == BLE_HS_EDONE || error->status != 0) {
        if (s_ctrl_val_handle != 0) {
            s_state = BleState::READY;
            ESP_LOGI(TAG, "StackChan BLE ready (ctrl=%u, status=%u)", s_ctrl_val_handle, s_status_val_handle);
        }
    }
    return 0;
}

static int on_chr_disc(uint16_t conn_handle, const struct ble_gatt_error *error,
                       const struct ble_gatt_chr *chr, void *arg) {
    (void)arg;
    if (error->status == 0 && chr != nullptr) {
        if (ble_uuid_cmp(&chr->uuid.u, &s_ctrl_uuid.u) == 0) {
            s_ctrl_val_handle = chr->val_handle;
        } else if (ble_uuid_cmp(&chr->uuid.u, &s_status_uuid.u) == 0) {
            s_status_val_handle = chr->val_handle;
        }
        return 0;
    }
    if (error->status == BLE_HS_EDONE) {
        if (s_ctrl_val_handle == 0) {
            ESP_LOGW(TAG, "Control characteristic not found; disconnecting");
            ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            return 0;
        }
        if (s_status_val_handle != 0 && s_status_val_handle < s_svc_end) {
            int rc = ble_gattc_disc_all_dscs(conn_handle, s_status_val_handle, s_svc_end, on_dsc_disc, nullptr);
            if (rc == 0) return 0;
        }
        s_state = BleState::READY;
        ESP_LOGI(TAG, "StackChan BLE ready (ctrl=%u)", s_ctrl_val_handle);
    }
    return 0;
}

static int on_svc_disc(uint16_t conn_handle, const struct ble_gatt_error *error,
                       const struct ble_gatt_svc *service, void *arg) {
    (void)arg;
    if (error->status == 0 && service != nullptr) {
        s_svc_start = service->start_handle;
        s_svc_end = service->end_handle;
        return 0;
    }
    if (error->status == BLE_HS_EDONE) {
        if (s_svc_start == 0) {
            ESP_LOGW(TAG, "Grok service not found on peer; disconnecting");
            ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            return 0;
        }
        int rc = ble_gattc_disc_all_chrs(conn_handle, s_svc_start, s_svc_end, on_chr_disc, nullptr);
        if (rc != 0) {
            ESP_LOGW(TAG, "disc_all_chrs rc=%d", rc);
            ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
    }
    return 0;
}

static bool adv_matches_stackchan(const struct ble_gap_disc_desc *disc) {
    struct ble_hs_adv_fields fields = {};
    if (ble_hs_adv_parse_fields(&fields, disc->data, disc->length_data) != 0) {
        return false;
    }
    if (fields.name != nullptr && fields.name_len == strlen(grok_ble::kDeviceName) &&
        memcmp(fields.name, grok_ble::kDeviceName, fields.name_len) == 0) {
        return true;
    }
    for (int i = 0; i < fields.num_uuids128; ++i) {
        if (ble_uuid_cmp(&fields.uuids128[i].u, &s_svc_uuid.u) == 0) {
            return true;
        }
    }
    return false;
}

static int gap_event_cb(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_DISC: {
            if (s_state != BleState::SCANNING) return 0;
            if (!adv_matches_stackchan(&event->disc)) return 0;
            s_rssi = event->disc.rssi;
            ESP_LOGI(TAG, "Found '%s' (RSSI=%d), connecting...", grok_ble::kDeviceName, s_rssi);
            ble_gap_disc_cancel();
            s_state = BleState::CONNECTING;
            struct ble_gap_conn_params cparams = {};
            cparams.scan_itvl = 0x0010;
            cparams.scan_window = 0x0010;
            cparams.itvl_min = 12;  // 15ms
            cparams.itvl_max = 24;  // 30ms
            cparams.latency = 0;
            cparams.supervision_timeout = 300;
            cparams.min_ce_len = 0;
            cparams.max_ce_len = 0;
            int rc = ble_gap_connect(s_own_addr_type, &event->disc.addr, 8000, &cparams, gap_event_cb, nullptr);
            if (rc != 0) {
                ESP_LOGW(TAG, "ble_gap_connect rc=%d", rc);
                start_scan();
            }
            return 0;
        }

        case BLE_GAP_EVENT_DISC_COMPLETE:
            if (s_state == BleState::SCANNING) {
                start_scan();
            }
            return 0;

        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                s_conn_handle = event->connect.conn_handle;
                s_svc_start = s_svc_end = 0;
                s_ctrl_val_handle = s_status_val_handle = 0;
                s_state = BleState::DISCOVERING;
                ESP_LOGI(TAG, "Connected to StackChan (handle=%u), discovering GATT...", s_conn_handle);
                int rc = ble_gattc_disc_svc_by_uuid(s_conn_handle, &s_svc_uuid.u, on_svc_disc, nullptr);
                if (rc != 0) {
                    ESP_LOGW(TAG, "disc_svc rc=%d", rc);
                    ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
                }
            } else {
                ESP_LOGW(TAG, "Connect failed status=%d; rescanning", event->connect.status);
                start_scan();
            }
            return 0;

        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGI(TAG, "Disconnected from StackChan (reason=%d); rescanning", event->disconnect.reason);
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_ctrl_val_handle = s_status_val_handle = 0;
            start_scan();
            return 0;

        case BLE_GAP_EVENT_NOTIFY_RX: {
            grok_ble::StatusPacket st = {};
            uint16_t copied = 0;
            if (ble_hs_mbuf_to_flat(event->notify_rx.om, &st, sizeof(st), &copied) == 0 &&
                copied == sizeof(st) && grok_ble::validate_status(st)) {
                if (s_mtx && xSemaphoreTake(s_mtx, pdMS_TO_TICKS(5)) == pdTRUE) {
                    s_status = st;
                    s_has_status = true;
                    xSemaphoreGive(s_mtx);
                }
            }
            return 0;
        }

        default:
            return 0;
    }
}

static void start_scan() {
    s_state = BleState::SCANNING;
    struct ble_gap_disc_params dparams = {};
    dparams.filter_duplicates = 0;
    dparams.passive = 0;  // Active scan to receive scan-response 128-bit UUID
    dparams.itvl = 80;    // 50ms
    dparams.window = 40;  // 25ms (leaves plenty of airtime for Wi-Fi!)
    int rc = ble_gap_disc(s_own_addr_type, 10000, &dparams, gap_event_cb, nullptr);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "ble_gap_disc rc=%d", rc);
    }
}

static void on_reset(int reason) {
    ESP_LOGW(TAG, "NimBLE reset reason=%d", reason);
}

static void on_sync() {
    if (ble_hs_util_ensure_addr(0) != 0) return;
    if (ble_hs_id_infer_auto(0, &s_own_addr_type) != 0) return;
    start_scan();
}

static void nimble_host_task(void *param) {
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

}  // namespace

void BleCentralClient::init() {
    s_mtx = xSemaphoreCreateMutex();
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gap_device_name_set("AtomJoy-StackChan");
    nimble_port_freertos_init(nimble_host_task);
}

BleState BleCentralClient::state() const {
    return s_state;
}

int8_t BleCentralClient::last_rssi() const {
    return s_rssi;
}

bool BleCentralClient::send_ctrl(const grok_ble::CtrlPacket &pkt) {
    if (s_state != BleState::READY || s_conn_handle == BLE_HS_CONN_HANDLE_NONE || s_ctrl_val_handle == 0) {
        return false;
    }
    grok_ble::CtrlPacket copy = pkt;
    grok_ble::finalize_ctrl(copy);
    int rc = ble_gattc_write_no_rsp_flat(s_conn_handle, s_ctrl_val_handle, &copy, sizeof(copy));
    return rc == 0;
}

bool BleCentralClient::get_status(grok_ble::StatusPacket &out) const {
    if (!s_mtx || xSemaphoreTake(s_mtx, pdMS_TO_TICKS(3)) != pdTRUE) return false;
    bool ok = s_has_status;
    if (ok) out = s_status;
    xSemaphoreGive(s_mtx);
    return ok;
}

}  // namespace remote
